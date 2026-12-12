"""用九名原版队员重放教堂列出候选人和选择转职槽的指令。"""
from hashlib import sha256
from itertools import permutations
import json
from pathlib import Path
from struct import pack, unpack
import sys

from unicorn.x86_const import UC_X86_REG_EBP
from verify_fdps_stage17_victory import ACTORS, ROOT, STRIDE, decode_save, machine, read_model, relocate, run_to


def verify(executable, recording):
    program = executable.read_bytes()
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    assert sha256(program).hexdigest() == identity["installation"]["FDPS.EXE"]["sha256"]
    sums = {name:digest for digest,name in (line.split("  ", 1) for line in
            (recording / "SHA256SUMS").read_text().splitlines())}
    fixture = recording / "GROWTH.SAV"
    report = (recording / "report.json").read_bytes()
    assert sha256(report).hexdigest() == sums["report.json"]
    receipt = json.loads(report)
    assert receipt["passed"] and receipt["case"] == "village-church-growth"
    assert sha256(fixture.read_bytes()).hexdigest() == sums[fixture.name] == receipt["fixture"]["sha256"]
    slot = decode_save(fixture)[0x312b+2600:0x312b+5200]
    members = [slot[i*STRIDE:(i+1)*STRIDE] for i in range(slot[2561])]
    party = b"".join(unit for unit in members if unit[8] < 9)
    assert sorted(party[8::STRIDE]) == list(range(9))
    _, objects, _, raw, fixups = read_model(program)
    cpu = machine(relocate(raw, fixups, {o.index:o.relbase for o in objects}), party, 1, 9)
    cpu.mem_write(0x64114, pack("<I", 9))
    # 保留真实函数序言和扫描器，只跳过两次开关面板。到名单分派处读取两个原版栈数组。
    run_to(cpu, 0x345a0, 0x345b3)
    bp = cpu.reg_read(UC_X86_REG_EBP)
    cases, selected = 0, set()
    for order in permutations((219,224,225)):
        ids = (2,115,*order,180,225,219)
        for occupied in range(256):
            inspected = ids[:occupied.bit_count()]
            for mixed in (False,True):
                actors, expected = bytearray(party), []
                for i in range(9):
                    start = i * STRIDE
                    character = actors[start+8]
                    icon = 9 if mixed and i % 3 == 0 else character
                    level = 19 if mixed and i % 3 == 1 else 20
                    actors[start+7], actors[start+33] = icon, level
                    for j,item in enumerate(ids):
                        pos = start + 10 + 2*j
                        actors[pos:pos+2] = bytes((0 if occupied & (1<<j) else 128, item))
                    if level >= 20 and icon < 9:
                        rank = next((slot for item,slot in ((219,3),(224,1),(225,2))
                                     if item in inspected and (item != 219 or icon == 0)), 0)
                        expected.append((i,rank))
                        selected.add((character,rank))
                cpu.mem_write(ACTORS, bytes(actors))
                run_to(cpu, 0x345de, 0x346ef)
                count, = unpack("<I", cpu.mem_read(bp-0x20,4))
                assert count == len(expected), (order, occupied, mixed, count)
                def array(offset):
                    return unpack(f"<{count}I", cpu.mem_read(bp-offset,4*count))
                assert list(zip(array(0x70),array(0x48))) == expected, (order, occupied, mixed)
                assert cpu.mem_read(ACTORS,len(party)) == actors
                cases += 1
    assert len(selected) == 28
    print(f"FDPS.EXE sub_345A0: {cases} rosters, {9*cases} member checks, {len(selected)} character/rank choices match.")


if __name__ == "__main__":
    verify(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
