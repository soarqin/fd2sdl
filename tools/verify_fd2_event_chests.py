"""第 25 关 field_event_cell_reward_complete_first_five @0x35854。

从有介质依据的第 25 关输入档派生内存副本，比较确认选择后的五个奖励和满包分支。
画面、键盘和栈检查用替身。原版保留读格、数背包、追加、写完成位和地图更新指令。
"""
import argparse
import json
from pathlib import Path
import struct
import subprocess

from audit_fd2_checkpoints import ROOT, recording, sha
from fd2_original_cpu import checked_image, with_stack_check_stub
from fd2_save_checks import decode_save
from original_reference import REFERENCE, load_json
from run_original_comparison import archive_entry
from run_original_end_turn import META, STRIDE, UNITS
from verify_fd2_event_cells import load_map, STACK, STOP
from verify_fd2_event_checkpoints import snapshot


def callback(image, grid, meta, attrs, initial, index, full):
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    cpu = with_stack_check_stub(image)
    width, _ = load_map(cpu, grid, meta, attrs)
    # 活动档加载在 10010@10276 先清格状态。用原指令形成回调输入，逐格保留整个 DWORD。
    cpu.mem_write(STACK, struct.pack("<II", STOP, 0x90000))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    cpu.emu_start(0x4df4c, STOP, count=100000)
    if cpu.reg_read(UC_X86_REG_EIP) != STOP:
        raise AssertionError("map initialization did not return")
    grid = bytes(cpu.mem_read(0x90000, len(grid)))
    start, = struct.unpack_from("<I", image, 0x51b91+58*4)
    x, y = ((14, 3), (16, 3), (15, 4), (14, 5), (16, 5))[index]
    cell, = struct.unpack_from("<I", grid, 4+4*(y*width+x))
    if (start != 0x35854 or (cell >> 16) & 255 != index or attrs[4*(cell & 1023)] & 0x60 != 0x20 or
            struct.unpack_from("<BH", meta, 83+index*3) != (2, 58)):
        raise AssertionError("wrong chest or action")
    actor, flags = 0x9d000, 0x9e000
    state = bytearray(initial)
    state[UNITS:UNITS+2] = bytes((x, y))
    if full:
        for offset in range(UNITS+10, UNITS+26, 2):
            if state[offset] & 128:
                state[offset] = 0
    before = snapshot(state)
    cpu.mem_write(actor, bytes(state[UNITS:UNITS+STRIDE]))
    cpu.mem_write(flags, bytes(state[0x30a3:META]))
    cpu.mem_write(0x53a45, struct.pack("<I", actor))
    cpu.mem_write(0x53ad5, struct.pack("<I", flags))
    cpu.mem_write(0x53ab1, struct.pack("<II", x, y))
    cpu.mem_write(0x53ad9, bytes(4))
    trace = []
    # 35917..35945 的文本首参用 EDI。片段号位于栈上第二个参数。
    leaves = {0x4e381: ("clear_keys", 0), 0x1956b: ("notice_actor", 1), 0x15f84: ("message", 2),
              0x16559: ("portrait_frame", 1), 0x16c57: ("wait_key", 1), 0x196cb: ("close_box", 0)}

    def presentation(c, address, size, data):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, = struct.unpack("<I", c.mem_read(sp, 4))
        name, arg = leaves[address]
        value = int.from_bytes(c.mem_read(sp+4*arg, 4), "little") if arg else 0
        if name == "notice_actor":
            if value != state[UNITS+7]:
                raise AssertionError("wrong notice actor")
            value = -1  # 图的 -1 表示调用者。
        trace.append([name, value])
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for address in leaves:
        cpu.hook_add(UC_HOOK_CODE, presentation, begin=address, end=address)
    cpu.mem_write(STACK, struct.pack("<II", STOP, 0))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    cpu.emu_start(start, STOP, count=1000000)
    if cpu.reg_read(UC_X86_REG_EIP) != STOP:
        raise AssertionError("original callback did not return")
    state[UNITS:UNITS+STRIDE] = cpu.mem_read(actor, STRIDE)
    state[0x30a3:META] = cpu.mem_read(flags, META-0x30a3)
    after = snapshot(state)
    message, = struct.unpack("<I", cpu.mem_read(0x53ad9, 4))
    cells = bytes(cpu.mem_read(0x90004, len(grid)-4))
    changed = [i for i, (a, b) in enumerate(zip(struct.iter_unpack("<I", grid[4:]),
                                               struct.iter_unpack("<I", cells))) if a != b]
    item = None if full else image[0x5274e+index]
    if (full and (before != after or message or changed) or
            not full and (message != 181+item or len(changed) != 5 or after["events"][:5] != [1]*5)):
        raise AssertionError("unexpected original linked chest response")
    return before, after, trace, cells, dict(index=index, x=x, y=y, full=full, item=item,
                                             message=message, changed=changed)


def compare(probe, path, number, expected):
    before, after, trace, cells, result = expected
    output = subprocess.check_output([str(probe), str(path), "--chest58", str(number)], cwd=ROOT, timeout=30)
    lines = output.decode("ascii").splitlines()
    event, = [json.loads(r[6:]) for r in lines if r.startswith("EVENT ")]
    response, = [list(map(int, r.split()[1:])) for r in lines if r.startswith("CHEST ")]
    actual, = [r[6:] for r in lines if r.startswith("TILES ")]
    if (event["binding"] != "stage.025.action.058" or event["before"] != before or event["after"] != after or
            event["leaves"] != trace or event["draws"] or event["appended"] or
            response != [result["x"], result["y"], result["message"]] or
            actual != "".join(f"{cell:08x}" for cell, in struct.iter_unpack("<I", cells))):
        raise AssertionError(f"chest {number}: state, leaves or tiles differ, response {response}, {trace}")
    return dict(result, trace=trace, inventory=after["inventory"][0], events=after["events"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "probe", "references"):
        parser.add_argument("--"+name, type=Path, required=True)
    args = parser.parse_args()
    original = ROOT/"original_game"
    image, fixups = checked_image(original/"FD2.EXE", args.image)
    probe = args.probe.resolve(strict=True)
    source = args.references/"opcode57-chapter26"
    manifest = recording(source, load_json(REFERENCE))
    path = source/"fixture.sav"
    digest = sha(path)
    state = decode_save(path)
    if (manifest["issues"] or manifest["stage"] != 25 or state[META+2] != 25 or
            manifest["fixture_sha256"] != digest or any(state[0x30a3:0x30a8])):
        raise ValueError("unexpected input")
    field = (original/"FDFIELD.DAT").read_bytes()
    grid, meta = (archive_entry(field, i) for i in (75, 76))
    attrs = archive_entry((original/"FDSHAP.DAT").read_bytes(), 2*meta[0]+1)
    if state[83:98] != meta[83:98]:
        raise ValueError("changed chest descriptors")
    cases = [compare(probe, path, n, callback(image, grid, meta, attrs, state, n % 5, n == 5)) for n in range(6)]
    if sha(path) != digest:
        raise AssertionError("fixture changed")
    print(json.dumps(dict(image=sha(args.image), probe=sha(probe), fixups=fixups, source=digest,
                          manifest=manifest["manifest_sha256"], cases=cases,
                          scope="Only action 58 after confirmation. No input, cancellation or pixels."), indent=2))


if __name__ == "__main__":
    main()
