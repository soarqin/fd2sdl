"""用第 22、27 关原档回放自由光标的按键分派和单位资料入口。"""
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
from struct import pack, unpack
import sys

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EBP, UC_X86_REG_EIP, UC_X86_REG_ESP
from verify_fdps_stage17_victory import ACTORS, RETURN, ROOT, STACK, decode_save, machine, read_model, relocate


def verify(executable, references):
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())["installation"]["FDPS.EXE"]
    assert sha256(executable.read_bytes()).hexdigest() == identity["sha256"]
    _, objects, _, raw, fixups = read_model(executable.read_bytes())
    image = relocate(raw, fixups, {obj.index: obj.relbase for obj in objects})
    outcomes = Counter()
    special = set()
    for stage, recording, name, identity_key in (
        (22, "stage21-handoff", "stage21-handoff/stage22.SAV", "saved"),
        (27, "field-unit-inspect", "event44-cross-disc-turn3/round3.SAV", "fixture"),
    ):
        report = json.loads((references / recording / "report.json").read_bytes())
        fixture = references / name
        assert report["passed"] and sha256(fixture.read_bytes()).hexdigest() == report[identity_key]["sha256"]
        saved = decode_save(fixture)
        assert saved[0x30c5] == stage
        count = saved[0x30c4]
        actors = saved[0x12a3:0x12a3 + count*80]
        cpu = machine(image, actors, stage, count)
        bp = STACK + 0xfd00
        def word(address, value):
            cpu.mem_write(address, pack("<I", value))
        def read(address):
            return unpack("<I", cpu.mem_read(address, 4))[0]
        # 从 sub_30C50 返回后的真实扫描逻辑开始。停在资料开框、单位命令、空地菜单或回到战场时。
        endpoints = {0x16ae2: "status", 0x15470: "command", 0x14ab0: "menu", 0x2bdfc: "field"}
        for pc in endpoints:
            cpu.hook_add(UC_HOOK_CODE, lambda uc, *_: uc.emu_stop(), begin=pc, end=pc)
        cells = [(actors[80*i], actors[80*i+1], i) for i in range(count)]
        assert len({(x, y) for x, y, _ in cells}) == count and all((x, y) != (0, 0) for x, y, _ in cells)
        for x, y, index in [*cells, (0, 0, -1)]:
            unit = actors[80*index:80*(index+1)] if index >= 0 else b""
            present = bool(unit) and not unit[5] & 1
            suppressed = present and 36 <= unit[7] <= 39
            if suppressed:
                special.add(unit[7])
            word(0x69cd4, 24*x)
            word(0x69ccc, 24*y)
            for key in (28, 57, 60, 71):
                # F2/Home 在首读不执行，后续第 1 至 5 次重复轮询可以触发，第 6 次再次跳过。
                for repeat in ((-1,) if key in (28, 57) else (-1, 0, 4, 5)):
                    cpu.reg_write(UC_X86_REG_EBP, bp)
                    cpu.reg_write(UC_X86_REG_ESP, bp - 0x60)
                    word(bp-0x38, bp+0x30)
                    word(bp+0x30, key)
                    word(bp-0x30, 255 if repeat == -1 else key)
                    word(bp-0x2c, max(0, repeat))
                    cpu.emu_start(0x2bb42, RETURN, count=50000)
                    pc = cpu.reg_read(UC_X86_REG_EIP)
                    actual = endpoints[pc]
                    if key in (28, 57):
                        if not present:
                            expected = "menu"
                        elif unit[6] == 2 and not (unit[5] & 128 or unit[38]):
                            expected = "command"
                        else:
                            expected = "field" if suppressed else "status"
                    else:
                        expected = "status" if repeat in (0, 4) and present and not suppressed else "field"
                    assert actual == expected, (stage, index, key, repeat, actual, expected)
                    if actual == "status":
                        assert read(cpu.reg_read(UC_X86_REG_EBP) + 0x14) == index
                    if actual == "command":
                        assert read(cpu.reg_read(UC_X86_REG_ESP) + 4) == index
                    outcomes[actual] += 1
        assert cpu.mem_read(ACTORS, len(actors)) == actors
    assert special == {36, 37, 38, 39}
    print(f"FDPS.EXE field unit inspection: {sum(outcomes.values())} key checks {dict(outcomes)}, icon IDs 36-39 verified.")


if __name__ == "__main__":
    verify(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
