"""第 15 关胜利分支 sub_23A0A @0x23a0a，验证成员 18 的三个条件。

原版运行隐藏槽查询和分支指令。双方用实测第 15 关活动档的内存副本，
省略演出并记录调用顺序，SDL 另走正式名册同步与追加。完整酒店交接另验。
"""
import argparse
from itertools import product
import json
from pathlib import Path
import struct
import subprocess

from audit_fd2_checkpoints import ROOT, sha
from fd2_original_cpu import checked_image, with_stack_check_stub
from fd2_save_checks import decode_save
from fd2_stage_settlement import paired_result
from original_reference import load_json
from run_original_end_turn import META, STRIDE, UNITS
from verify_fd2_event_cells import STACK, STOP


def original(image, state, hidden, turn, hp):
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    start, = struct.unpack_from("<I", image, 0x51de9+15*4)
    if start != 0x23a0a:
        raise ValueError("wrong victory dispatch")
    cpu = with_stack_check_stub(image)
    units = bytearray(state[UNITS:UNITS+76*STRIDE])
    for i in range(66, 66+hidden):
        units[i*STRIDE+5] |= 1
        struct.pack_into("<H", units, i*STRIDE+64, 0)
    struct.pack_into("<HH", units, 64, 318, hp)
    cpu.mem_write(0x90000, bytes(units))
    cpu.mem_write(0x53a45, struct.pack("<I", 0x90000))
    cpu.mem_write(0x53bef, struct.pack("<I", turn))
    cpu.mem_write(0x53c03, struct.pack("<I", 15))
    cpu.mem_write(STACK, struct.pack("<I", STOP))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    calls, lookups = [], []
    leaves = {0x233c6: ("setup", 0), 0x11506: ("roster_sync", 0), 0x15f84: ("text", 2),
              0x1366a: ("move", 1), 0x112a5: ("roster_append", 1)}

    def record(c, address, size, data):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, arg1, arg2 = struct.unpack("<III", c.mem_read(sp, 12))
        if address == 0x34894:
            lookups.append(arg1)
            return
        name, position = leaves[address]
        calls.append((name, (0, arg1, arg2)[position]))
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for addr in (*leaves, 0x34894):
        cpu.hook_add(UC_HOOK_CODE, record, begin=addr, end=addr)
    cpu.emu_start(start, STOP, count=3000)
    stage, = struct.unpack("<I", cpu.mem_read(0x53c03, 4))
    if (cpu.reg_read(UC_X86_REG_EIP) != STOP or lookups != list(range(66, 74)) or stage != 16 or
            calls[:2] != [("setup", 0), ("roster_sync", 0)]):
        raise AssertionError(f"unexpected original route: {lookups}, {calls}, {stage}")
    return calls[1:]+[("next_stage", stage)]


def compare(probe, path, args, expected):
    cmd = [str(probe), str(path), "--recruit-15", ",".join(map(str, args))]
    output = subprocess.check_output(cmd, cwd=ROOT, timeout=30).decode("ascii").splitlines()
    actual = [(name, int(value)) for _, name, value in
              (line.split() for line in output if line.startswith("STEP "))]
    member, = [int(line.split()[1]) for line in output if line.startswith("MEMBER ")]
    recruit = (args == (4, 18, 320))
    if (actual != expected or member != (18 if recruit else -1) or
            (("roster_append", 18) in expected) != recruit):
        raise AssertionError(f"recruitment {args}: {expected} vs {actual}, member {member}")
    return dict(hidden=args[0], turn=args[1], hp_max=args[2], calls=actual, appended=member)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "entry", "probe"):
        parser.add_argument("--"+name, type=Path, required=True)
    args = parser.parse_args()
    image, count = checked_image(ROOT/"original_game/FD2.EXE", args.image)
    probe = args.probe.resolve(strict=True)
    pair = args.entry.resolve(strict=True)/"pair.json"
    result = paired_result(pair)
    if (result["case"] != "stage14-entry" or result["phase"] != "entry" or result["stage"] != 15 or
            result["roster"] != 17 or result["details"]["unresolved"]):
        raise ValueError("expected verified 17-member entry")
    path = Path(load_json(pair)["original"]["directory"])/result["file"]
    state = decode_save(path)
    if (sha(path) != result["output"] or state[META:META+3] != bytes((1, 76, 15)) or
            18 in state[0x8a3+8:0x8a3+17*STRIDE:STRIDE] or
            any(state[UNITS+i*STRIDE+5:UNITS+i*STRIDE+8] != bytes((0, 1, 68)) for i in range(66, 74))):
        raise ValueError("unexpected protection group or roster")
    cases = [compare(probe, path, values, original(image, state, *values))
             for values in product((4, 5), (18, 19), (319, 320))]
    if sha(path) != result["output"]:
        raise AssertionError("input changed")
    print(json.dumps(dict(source=result["output"], comparison=result["comparison"], fixups=count,
                          probe=sha(probe), image=sha(args.image), cases=cases), indent=2))


if __name__ == "__main__":
    main()
