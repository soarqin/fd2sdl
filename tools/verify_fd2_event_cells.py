"""独立核对 30 关的地图查询和特殊格索引，不执行特殊格奖励或对话。

原版 map_cell_info_at @0x12e38 和 field_cell_event_lookup @0x13a44 对每格分别查询
经过与停留。保留上一次命中的标记，未命中时不能清除或覆盖它。
"""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

from audit_fd2_checkpoints import ROOT, sha
from fd2_original_cpu import checked_image, with_stack_check_stub
from run_original_comparison import archive_entry

PENDING = 0x51a8f
SENTINEL = 0x12345678
STACK, STOP = 0x88000, 0x81000


def load_map(cpu, grid, meta, attrs):
    width, height = struct.unpack_from("<HH", grid)
    # 第 0 关在有效模板后还存有一个槽。整块载入，查询只读模板之前的表。
    if (len(grid) != 4+4*width*height or len(grid) > 0xb000 or
            len(meta) < 131+26*meta[2] or (len(meta)-131) % 26 or
            len(meta) > 0x1000 or len(attrs) > 0x1000 or len(attrs) % 4):
        raise ValueError("inconsistent resource dimensions")
    for ptr, base, data in ((0x53a51, 0x90000, grid), (0x53a55, 0x9b000, meta), (0x53a69, 0x9c000, attrs)):
        cpu.mem_write(ptr, struct.pack("<I", base))
        cpu.mem_write(base, data)
    cpu.mem_write(0x53ac1, struct.pack("<II", width, height))
    return width, height


def lookup(cpu, x, y, kind):
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    cpu.mem_write(PENDING, struct.pack("<I", SENTINEL))
    cpu.mem_write(STACK, struct.pack("<4I", STOP, x, y, kind))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    cpu.emu_start(0x13a44, STOP, count=200)
    result, = struct.unpack("<I", cpu.mem_read(PENDING, 4))
    if cpu.reg_read(UC_X86_REG_EIP) != STOP or (result != SENTINEL and result >= 255):
        raise AssertionError("unknown original return or pending value")
    return 255 if result == SENTINEL else result


def descriptor(cell, meta, attrs):
    tile, index = cell & 1023, (cell >> 16) & 31
    flags = attrs[tile*4] & 0x60
    if (flags and index >= 16) or index > 16:
        raise ValueError("cell index out of bounds")
    expected, mode, value = [255, 255], 255, 0
    if flags:
        mode, value = struct.unpack_from("<BH", meta, 83+3*index)
    elif index:
        code, match = struct.unpack_from("BB", meta, 51+2*(index-1))
        if match < 2:
            expected[match] = code
    return tile, index, flags, *expected, mode, value


def check(image, field, shapes, lines):
    cpu = with_stack_check_stub(image)
    stages = []
    totals = Counter()
    records = iter(lines)
    for stage in range(30):
        grid = archive_entry(field, 3*stage)
        meta = archive_entry(field, 3*stage+1)
        attrs = archive_entry(shapes, 2*meta[0]+1)
        w, h = load_map(cpu, grid, meta, attrs)
        if next(records, "") != f"MAP {stage} {w} {h}":
            raise AssertionError(f"map {stage} missing or wrong size")
        summary = Counter(cells=w*h, queries=2*w*h)
        checks = []
        for i, (cell,) in enumerate(struct.iter_unpack("<I", grid[4:])):
            x, y = i % w, i // w
            row = descriptor(cell, meta, attrs)
            if tuple(lookup(cpu, x, y, kind) for kind in (0, 1)) != row[3:5]:
                raise AssertionError(f"original lookup differs at {stage}/{x},{y}")
            if not (row[1] or row[2]):
                continue
            actual = next(records, "").split()
            if not actual or actual[0] != "CELL" or tuple(map(int, actual[1:])) != (x, y, *row):
                raise AssertionError(f"SDL lookup differs at {stage}/{x},{y}: {actual} vs {row}")
            checks.append((x, y, *row))
            if row[2]:
                summary[f"mode_{row[5]}"] += 1
            else:
                summary["indexed"] += 1
                summary["path"] += row[3] != 255
                summary["final"] += row[4] != 255
        stages.append(dict(stage=stage, counts=summary, records=checks))
        totals.update(summary)
    if next(records, None) is not None:
        raise ValueError("unexpected extra records")
    return dict(totals=totals, stages=stages)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, type=Path)
    parser.add_argument("--probe", required=True, type=Path)
    args = parser.parse_args()
    original = ROOT/"original_game"
    image, fixups = checked_image(original/"FD2.EXE", args.image)
    field = (original/"FDFIELD.DAT").read_bytes()
    shapes = (original/"FDSHAP.DAT").read_bytes()
    output = subprocess.check_output([str(args.probe.resolve()), "--cells"], timeout=90, cwd=ROOT)
    result = check(image, field, shapes, output.decode("ascii").splitlines())
    result.update(fixups=fixups, image=sha(args.image), probe=sha(args.probe),
                  field=sha256(field).hexdigest(), shapes=sha256(shapes).hexdigest(),
                  receipt=sha256(output).hexdigest(),
                  columns=["x", "y", "terrain", "index", "flags", "path", "final", "mode", "value"],
                  scope="Original map query, SDL lookup and resource descriptors only. No actor, path or reward.")
    print(json.dumps(result, ensure_ascii=False))


if __name__ == "__main__":
    main()
