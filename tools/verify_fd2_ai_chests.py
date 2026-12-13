"""第 10 关 field_ai_unit_execute @0x13a9f 的行为 5 宝箱分支。

取经过配对的入场档。两端限制移动，原指令保留寻箱、掉落、背包、完成位、
音效参数和地图更新。跳过攻击、镜头、路径、恢复和实际发声，不比较公共尾部。
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

from audit_fd2_checkpoints import ROOT, sha
from fd2_original_cpu import checked_image, with_stack_check_stub
from fd2_save_checks import decode_save
from fd2_stage_settlement import route_source
from run_original_comparison import archive_entry
from run_original_end_turn import META, STRIDE, UNITS
from verify_fd2_event_cells import load_map, STACK, STOP


def original(image, grid, meta, attrs, initial, raw, mode):
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP
    cpu = with_stack_check_stub(image)
    width, _ = load_map(cpu, grid, meta, attrs)
    actor, flags = 0x9d000, 0x9e000
    start = UNITS+raw*STRIDE
    record = bytearray(initial[start:start+STRIDE])
    record[0x3b] = 0
    slot = record[61]
    if record[5:7] != bytes(2) or record[52] != 5 or slot >= 8:
        raise ValueError("not a stage 10 chest seeker")
    pos, = [i for i, (cell,) in enumerate(struct.iter_unpack("<I", grid[4:]))
            if (cell >> 16) & 31 == slot and attrs[4*(cell & 1023)] & 0x60 == 0x20]
    x, y = pos % width, pos // width
    if mode != 3:
        record[:2] = bytes((x, y))
    if mode == 1:
        for i in range(10, 26, 2):
            if record[i] & 128:
                record[i:i+2] = bytes(2)
    cpu.mem_write(actor+raw*STRIDE, bytes(record))
    cpu.mem_write(flags, initial[0x30a3:META])
    cpu.mem_write(0x53a45, struct.pack("<I", actor))
    cpu.mem_write(0x53ad5, struct.pack("<I", flags))

    def call(begin, end, *args):
        cpu.mem_write(STACK, struct.pack("<I", STOP)+b"".join(struct.pack("<I", a) for a in args))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        cpu.emu_start(begin, end, count=1500000)
        if cpu.reg_read(UC_X86_REG_EIP) != end:
            raise AssertionError("unexpected branch in original AI")

    call(0x4df4c, STOP, 0x90000)
    if mode == 2:
        cpu.mem_write(flags+slot, b"\x01")
        call(0x12263, STOP)
    grid_before = bytes(cpu.mem_read(0x90004+4*pos, 4))
    trace = []

    def leaf(c, address, size, data):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, a, b, d = struct.unpack("<4I", c.mem_read(sp, 16))
        if address == 0x14b78 and (a, b, d) != (x, y, raw):
            raise AssertionError("wrong target")
        if address == 0x25b45:
            if ((ret, b, d) != (0x13d18, 12, 1) or c.mem_read(flags+slot, 1) != b"\x01" or
                    c.mem_read(0x90004+4*pos, 4) != grid_before or c.mem_read(actor+raw*STRIDE+52, 1) != b"\x05"):
                raise AssertionError("wrong cue or commit order")
        trace.append(address)
        c.reg_write(UC_X86_REG_EAX, 0)
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for va in (0x14ef0, 0x12d7b, 0x14b78, 0x13fd4, 0x25b45):
        cpu.hook_add(UC_HOOK_CODE, leaf, begin=va, end=va)
    call(0x13a9f, 0x13b05 if mode == 2 else 0x13e5a, raw, 0)
    expected = [0x14ef0, 0x12d7b]
    if mode != 2:
        expected.extend((0x14b78, 0x13fd4))
    if mode in (0, 1):
        expected.append(0x25b45)
    if trace != expected:
        raise AssertionError(f"unexpected original calls {trace}")
    after = cpu.mem_read(actor+raw*STRIDE, STRIDE)
    cells = bytes(cpu.mem_read(0x90004, len(grid)-4))
    return dict(raw=raw, mode=mode, slot=slot, target=[x, y], action=struct.unpack_from("<BH", meta, 83+3*slot),
                cue=trace.count(0x25b45), position=list(after[:2]), reward=(after[10:26]+after[49:53]).hex(),
                flags=cpu.mem_read(flags, META-0x30a3).hex(), tiles=sha256(cells).hexdigest())


def replay(probe, path, raw, mode, target):
    arg = ",".join(map(str, (raw, *target, mode)))
    data = subprocess.check_output([str(probe), str(path), "--ai5", arg], cwd=ROOT, timeout=30)
    lines = data.decode("ascii").splitlines()
    reply, = [line.split()[1:] for line in lines if line.startswith("AI ")]
    cue, x, y, acted, reward, flags = reply
    encoded, = [line[6:] for line in lines if line.startswith("TILES ")]
    cells = b"".join(struct.pack("<I", int(encoded[i:i+8], 16)) for i in range(0, len(encoded), 8))
    if int(acted) != int(mode < 4):
        raise AssertionError("unexpected common tail")
    return dict(cue=int(cue), position=[int(x), int(y)], reward=reward, flags=flags,
                tiles=sha256(cells).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "probe", "entry"):
        parser.add_argument("--"+name, type=Path, required=True)
    args = parser.parse_args()
    root = ROOT/"original_game"
    image, fixups = checked_image(root/"FD2.EXE", args.image)
    path, manifest = route_source(args.entry.resolve(strict=True), "stage10-entry")
    probe = args.probe.resolve(strict=True)
    digest = sha(path)
    initial = decode_save(path)
    field = (root/"FDFIELD.DAT").read_bytes()
    grid, meta = (archive_entry(field, i) for i in (30, 31))
    attrs = archive_entry((root/"FDSHAP.DAT").read_bytes(), 2*meta[0]+1)
    if (initial[META:META+3] != bytes((1, 39, 10)) or initial[83:107] != meta[83:107] or
            any(initial[0x30a3:META])):
        raise ValueError("unexpected stage 10 input")
    cases, seen = [], set()
    for raw in range(13, 38):
        slot = initial[UNITS+raw*STRIDE+61]
        modes = [0]
        if slot not in seen:
            modes.extend((2, 3))
            if not meta[83+3*slot]:
                modes.append(1)
            seen.add(slot)
        for mode in modes:
            expected = original(image, grid, meta, attrs, initial, raw, mode)
            actual = replay(probe, path, raw, mode, expected["target"])
            diff = {k: [expected[k], v] for k, v in actual.items() if expected[k] != v}
            if diff:
                raise AssertionError(f"raw {raw} mode {mode}: {diff}")
            cases.append(expected)
    if seen != set(range(8)) or sha(path) != digest:
        raise AssertionError("missing target or changed input")
    # 退出和播放失败只属于宿主。保留已经提交的奖励和完成位，不执行其后的换图与行为切换。
    first = {case["mode"]: case for case in cases if case["raw"] == 13}
    opened, untouched = first[0], first[3]
    for mode in (4, 5):
        actual = replay(probe, path, 13, mode, opened["target"])
        if actual != dict(cue=1, position=opened["target"], flags=opened["flags"],
                          reward=opened["reward"][:-2]+"05", tiles=untouched["tiles"]):
            raise AssertionError(f"host interruption {mode}: {actual}")
    print(json.dumps(dict(image=sha(args.image), probe=sha(probe), fixups=fixups, source=digest,
                          manifest=manifest, cases=cases, host_exit=True, host_failure=True,
                          scope="AI chest branch only, with no movement, playback or attack."), indent=2))


if __name__ == "__main__":
    main()
