"""用 FDPS.EXE 的酒馆调用栈、发物和选词指令核对日期转盘。"""
from hashlib import sha256
import json
from pathlib import Path
from struct import pack, unpack
import sys

from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EBP, UC_X86_REG_EDI, UC_X86_REG_ESP
from verify_fdps_stage17_victory import ACTORS, RETURN, ROOT, STACK, STRIDE, decode_save, machine, read_model, relocate, run_to


def verify(executable, directory):
    program = executable.read_bytes()
    identities = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    assert sha256(program).hexdigest() == identities["installation"]["FDPS.EXE"]["sha256"]
    sums = {name:digest for digest,name in (line.split("  ", 1) for line in (directory / "SHA256SUMS").read_text().splitlines())}
    report = (directory / "report.json").read_bytes()
    assert sha256(report).hexdigest() == sums["report.json"]
    receipt = json.loads(report)
    assert receipt["passed"] and receipt["guest_date"] == "1998-01-28"
    source = directory / "BONUS.SAV"
    assert sha256(source.read_bytes()).hexdigest() == receipt["fixture"]["sha256"] == sums["BONUS.SAV"]
    # 槽 2 提供五名原版角色。只改背包空位标志，比较完整的 2,560 字节名册。
    at = 0x312b + 2600
    slot = decode_save(source)[at:at+2600]
    assert slot[2561] >= 5
    _, objects, _, raw, fixups = read_model(program)
    image = relocate(raw, fixups, {o.index:o.relbase for o in objects})
    cpu = machine(image, slot[:2560], 1, 5)
    cpu.mem_write(0x64114, pack("<I", 5))
    funds = pack("<I", receipt["bonus"]["funds"])
    cpu.mem_write(0x643a4, funds)
    for stage in (1, 22, 23, 29):
        cpu.mem_write(0x69cf4, pack("<I", stage))
        for mask in range(256):
            initial = bytearray(slot[:2560])
            expected = bytearray(initial)
            for member in range(5):
                gap = None
                for i in range(8):
                    pos = STRIDE * member + 10 + 2 * i
                    empty = bool(mask & (1 << ((i + member) % 8)))
                    initial[pos] = expected[pos] = (initial[pos] & 0x7f) | (0x80 if empty else 0)
                    if empty and gap is None:
                        gap = pos
                if gap is not None and (stage < 23 or member != 3):
                    expected[gap:gap+2] = bytes((0, 180))
            cpu.mem_write(ACTORS, bytes(initial))
            top = STACK + 0xff00 - 16 * mask
            cpu.mem_write(top, pack("<I", RETURN))
            cpu.reg_write(UC_X86_REG_ESP, top)
            # 重放真实调用序言与返回，跳过绘图本身。奖励选择所读的栈值由前一次调用写入。
            run_to(cpu, 0x35cc0, 0x35cdf)
            command_table_end = cpu.reg_read(UC_X86_REG_EDI)
            run_to(cpu, 0x35d39, 0x31786)
            run_to(cpu, 0x3190a, 0x3647e)
            bp = cpu.reg_read(UC_X86_REG_EBP)
            assert unpack("<I", cpu.mem_read(bp-12, 4))[0] == command_table_end
            run_to(cpu, 0x3691a, 0x369ce)
            assert cpu.mem_read(ACTORS, 2560) == expected and cpu.mem_read(0x643a4, 4) == funds
    # 最后一次发物已完成，十个显示结果从同一份界面表和真实指令取出。
    offsets = json.loads((ROOT / "data/static/fdps/tables/fdps_interface.json").read_bytes())["bonus_message_offsets"]
    assert len(offsets) == 10
    for frame, offset in enumerate(offsets):
        cpu.mem_write(bp-0x48, pack("<I", frame))
        run_to(cpu, 0x369f4, 0x36a08)
        run_to(cpu, 0x36a2a, 0x36a40)
        assert cpu.reg_read(UC_X86_REG_EAX) == 549 + offset
    print("FDPS.EXE: 1024 roster and funds comparisons, 10/10 stop-frame texts match.")


if __name__ == "__main__":
    verify(*(Path(s).resolve(strict=True) for s in sys.argv[1:]))
