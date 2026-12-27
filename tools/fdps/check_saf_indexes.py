#!/usr/bin/env python3
"""Check installed SAF indexes and optionally validate and decode records in memory."""

import argparse
from collections import Counter
from pathlib import Path
from struct import iter_unpack, unpack_from
import subprocess
import sys

from check_cel_indexes import reference_frame
from index_inputs import iter_resources


def section_records(data, descriptor):
    count, start, length = descriptor
    offsets = unpack_from(f"<{count}I", data, start)
    for entry, end in zip(offsets, (*offsets[1:], start + length)):
        yield data[entry:end]


def check_records(data, width, height, entries, formats):
    data = memoryview(data)
    sections = [unpack_from("<HII", data, 12 + 10 * i) for i in range(4)]
    if (width, height) != unpack_from("<HH", data, 7) or entries != [part[0] for part in sections]:
        raise ValueError("C and Python header fields differ")
    for i, frame in enumerate(section_records(data, sections[0])):
        if len(frame) < 10 or unpack_from("<h", frame)[0] >= entries[3]:
            raise ValueError(f"frame {i}: invalid sample reference or truncated header")
        count = unpack_from("<h", frame, 8)[0]
        if len(frame) != 10 + 13 * count:
            raise ValueError(f"frame {i}: layer count and length differ")
        for offset in range(10, len(frame), 13):
            grid, _, _, mode, level, _ = unpack_from("<HhhBhI", frame, offset)
            if grid >= entries[1] or mode not in (0, 1) or (mode == 1 and not 0 <= level <= 16):
                raise ValueError(f"frame {i}: invalid layer reference or mode")
    for i, grid in enumerate(section_records(data, sections[1])):
        if len(grid) < 4:
            raise ValueError(f"grid {i}: truncated header")
        columns, rows = unpack_from("<hh", grid)
        if min(columns, rows) <= 0 or len(grid) != 4 + 2 * columns * rows:
            raise ValueError(f"grid {i}: dimensions and length differ")
        if any(tile >= entries[2] for (tile,) in iter_unpack("<h", grid[4:])):
            raise ValueError(f"grid {i}: tile reference out of range")
    for i, sample in enumerate(section_records(data, sections[3])):
        if len(sample) <= 8:
            raise ValueError(f"sample {i}: no PCM data")
        channels, bits, rate, length = unpack_from("<BBHI", sample)
        if not rate or length != len(sample) - 8 or (channels, bits) not in ((1, 8), (1, 16), (2, 8), (2, 16)):
            raise ValueError(f"sample {i}: invalid PCM descriptor")
        if length % (channels * (bits // 8)):
            raise ValueError(f"sample {i}: incomplete PCM frame")
        # sub_142D0 @0x14390 按这两个字节分派。统计整张样本表，包括未被帧引用的样本。
        formats[channels, bits, rate] += 1

    digest = 14695981039346656037
    for i, tile in enumerate(section_records(data, sections[2])):
        try:
            pixels = reference_frame(tile, width, height, 2)
        except ValueError as exc:
            raise ValueError(f"tile {i}: {exc}") from exc
        for pixel in pixels:
            digest = ((digest ^ pixel) * 1099511628211) & 0xffffffffffffffff
    return f"{digest:016x}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("installation", type=Path, help="installation directory or VFS archive")
    parser.add_argument("tester", type=Path, help="path to the fdps_saf_test executable")
    parser.add_argument("--records", action="store_true", help="validate records and compare decoded tile checksums")
    args = parser.parse_args()
    try:
        root = args.installation.resolve(strict=True)
        tester = args.tester.resolve(strict=True)
        checked = 0
        totals = [0, 0, 0, 0]
        formats = Counter()
        probe = [str(tester), "--records"] if args.records else [str(tester)]
        for name, data in iter_resources(root, ".SAF"):
            try:
                result = subprocess.check_output([*probe, str(len(data))], input=data).decode("ascii").split()
                width, height, *entries = map(int, result[:6])
                details = f"{name}: header fields={width}x{height}, section counts={entries}"
                if args.records:
                    expected = check_records(data, width, height, entries, formats)
                    if len(result) != 7 or result[6] != expected:
                        raise ValueError(f"decoded tile pixels differ from Python reference (expected {expected})")
                    details += f", pixels={expected}"
                elif len(result) != 6:
                    raise ValueError("unexpected C index probe output")
            except subprocess.CalledProcessError as exc:
                raise ValueError(f"{name}: C SAF parser rejected input") from exc
            except ValueError as exc:
                raise ValueError(f"{name}: {exc}") from exc
            print(details)
            totals = [total + count for total, count in zip(totals, entries)]
            checked += 1
        if not checked:
            raise ValueError("no SAF resources found")
        print(f"{checked} SAF files, section totals={totals}, {sum(totals)} indexed entries")
        if args.records:
            for (channels, bits, rate), count in sorted(formats.items()):
                print(f"SAF PCM: channels={channels}, bits={bits}, rate={rate}, samples={count}")
            print("All SAF records validated; C and Python decoded tile checksums match for every file")
    except (OSError, ValueError) as exc:
        print(exc, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
