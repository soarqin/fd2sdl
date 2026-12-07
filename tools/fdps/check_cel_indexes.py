#!/usr/bin/env python3
"""Check top-level and archived CEL indexes and optionally decode all frames in memory."""

import argparse
from pathlib import Path
from struct import unpack_from
import subprocess
import sys

from index_inputs import iter_resources


def reference_frame(source, width, height, kind):
    offset = 0
    raster = bytearray()
    for _ in range(height):
        row = bytearray()
        while kind == 1 or len(row) < width:
            if offset == len(source):
                raise ValueError("truncated scanline")
            opcode = source[offset]
            offset += 1
            if kind == 1 and opcode < 0x80:
                if opcode == 0:
                    break
                row.append(opcode)
            else:
                length = opcode % 64 + 1
                command = opcode // 64
                if command == 2:
                    if offset + length > len(source):
                        raise ValueError("truncated literal run")
                    row.extend(source[offset:offset + length])
                    offset += length
                elif command == 3 and kind == 2:
                    row.extend(b"\xa5" * length)
                else:
                    if offset == len(source):
                        raise ValueError("missing run color")
                    pair = (0xa5, source[offset]) if command == 1 else (source[offset],)
                    row.extend(bytes(pair) * length)
                    offset += 1
            if len(row) > width:
                raise ValueError("run crosses scanline")
        raster.extend(row)
        raster.extend(b"\xa5" * (width - len(row)))
    if offset != len(source):
        raise ValueError("unconsumed frame payload")
    return raster


def reference_digest(data):
    index, width, height, frames, kind = unpack_from("<5H", data, 5)
    offsets = unpack_from(f"<{frames + 1}I", data, index)
    digest = 14695981039346656037
    for start, end in zip(offsets, offsets[1:]):
        for pixel in reference_frame(data[start:end], width, height, kind):
            digest = ((digest ^ pixel) * 1099511628211) & 0xffffffffffffffff
    return f"{digest:016x}"


def check(root, tester, *, decode_frames=False):
    cells = frames = gaps = 0

    def inspect(name, data):
        args = ["--frames"] if decode_frames else []
        result = subprocess.check_output([str(tester), *args, str(len(data))], input=data)
        fields = result.decode("ascii").split()
        width, height, count, kind, index, first = map(int, fields[:6])
        details = f"{name}: {width}x{height}, {count} frames, field={kind}, first={first}"
        if decode_frames:
            expected = reference_digest(data)
            if len(fields) != 7 or fields[6] != expected:
                raise ValueError(f"decoded pixels differ from Python reference (expected {expected})")
            details += f", pixels={expected}"
        print(details)
        return count, first > index + 4 * (count + 1)

    for name, data in iter_resources(root, ".CEL"):
        try:
            count, has_gap = inspect(name, data)
        except (ValueError, subprocess.CalledProcessError) as exc:
            raise ValueError(f"{name}: CEL verification failed: {exc}") from exc
        cells += 1
        frames += count
        gaps += has_gap
    if not cells:
        raise ValueError("no CEL resources found")
    print(f"{cells} CEL files, {frames} frames, {gaps} files with an index-to-frame gap")
    if decode_frames:
        print("C and Python decoded pixel checksums match for every CEL file")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("installation", type=Path, help="installation directory or VFS archive")
    parser.add_argument("tester", type=Path, help="path to the fdps_cel_test executable")
    parser.add_argument("--frames", action="store_true", help="decode frames with both C and Python")
    args = parser.parse_args()
    try:
        check(args.installation.resolve(strict=True), args.tester.resolve(strict=True), decode_frames=args.frames)
    except (OSError, ValueError) as exc:
        print(exc, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
