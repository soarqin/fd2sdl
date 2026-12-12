"""重放 sub_357A0 的按键，核对每个关号的隐藏入口、错误键和前缀重启。"""
from hashlib import sha256
import json
from pathlib import Path
from struct import pack, unpack
import sys

from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_ESP
from verify_fdps_stage17_victory import RETURN, ROOT, STACK, machine, read_model, relocate, run_to


def verify(executable):
    program = executable.read_bytes()
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    assert sha256(program).hexdigest() == identity["installation"]["FDPS.EXE"]["sha256"]
    _, objects, _, raw, fixups = read_model(program)
    cpu = machine(relocate(raw, fixups, {o.index:o.relbase for o in objects}), bytes(80), 1, 1)
    stack = STACK + 0xff00
    cases = 0
    accepted = set()
    for stage in range(1, 25):
        cpu.mem_write(0x69cf4, pack("<I", stage))
        start = 0x310c0 + 8 * (stage-1)
        code = bytes(raw[start:start+8]).rstrip(b"\0")
        for prefix in range(len(code)+1):
            for scan in range(1, 0x7f):
                cpu.mem_write(0x601c0, pack("<I", prefix))
                cpu.mem_write(stack, pack("<II", RETURN, scan))
                cpu.reg_write(UC_X86_REG_ESP, stack)
                run_to(cpu, 0x357a0, RETURN)
                matched = prefix+1 if prefix < len(code) and code[prefix] == scan else int(code[:1] == bytes((scan,)))
                opened = bool(code) and matched == len(code)
                assert cpu.reg_read(UC_X86_REG_EAX) == opened, (stage,prefix,scan)
                assert unpack("<I", cpu.mem_read(0x601c0,4))[0] == matched, (stage,prefix,scan)
                if opened:
                    accepted.add(stage)
                cases += 1
    assert accepted == set(range(1,25)) - {16,17,21,22}
    print(f"FDPS.EXE sub_357A0: {cases} scan-code transitions match across 24 rows; {len(accepted)} village entrances.")


if __name__ == "__main__":
    verify(Path(sys.argv[1]).resolve(strict=True))
