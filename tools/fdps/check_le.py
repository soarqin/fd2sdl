#!/usr/bin/env python3
"""Check the reference FDPS/FD LE images and compare optional DOSBox snapshots."""

import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
from struct import error as StructError, unpack_from
import sys

TOOLS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(TOOLS))

from rebuild_fd2_analysis import build_relbase_image, parse_fixups
from validate_le_fixups import decode_independently


def read_model(data):
    _, le, objects, independent = decode_independently(data, allow_selector_fixups=True)
    primary = parse_fixups(data, le, objects, allow_selector_fixups=True)
    primary_rows = [
        (r.record_file_off, r.page_index, r.source_offset, r.source_addr_relbase,
         r.source_type, r.target_flags, r.target_object, r.target_offset, r.target_linear)
        for r in primary
    ]
    independent_rows = [
        (r.record_file_off, r.page_index, r.source_offset, r.source_relbase,
         r.source_type, r.flags, r.target_object, r.target_offset, r.target_linear)
        for r in independent
    ]
    if primary_rows != independent_rows:
        raise ValueError("LE fixup decoders disagree")

    page_table = le.le_off + le.fixup_page_table_off
    record_table = le.le_off + le.fixup_record_table_off
    record_size = unpack_from("<I", data, page_table + 4 * le.num_pages)[0]
    import_modules, module_count, import_procedures = unpack_from("<III", data, le.le_off + 0x70)
    import_start = le.le_off + import_modules
    section_size = unpack_from("<I", data, le.le_off + 0x30)[0]
    if (module_count or import_modules != import_procedures or
            page_table + 4 * (le.num_pages + 1) != record_table or
            record_table + record_size != import_start or
            page_table + section_size != import_start + 1 or
            le.module_file_off + le.data_pages_off <= import_start or
            data[import_start:import_start + 1] != b"\0"):
        raise ValueError("unexpected LE fixup section boundary or import table")

    raw = bytes(build_relbase_image(data, le, objects))
    sources = {}
    for record in primary:
        source = record.source_addr_relbase
        width = 2 if record.source_type == 0x02 else 4
        target = objects[record.target_object - 1]
        if record.target_offset >= target.vsize:
            raise ValueError(f"fixup target outside its object at {source:#x}")
        # Read the preceding value from the raw page image, including zero fill at the file tail.
        if int.from_bytes(raw[source:source + width], "little") != record.target_offset:
            raise ValueError(f"fixup prevalue mismatch at {source:#x}")
        location = (width, target.index, record.target_offset)
        if sources.setdefault(source, location) != location:
            raise ValueError(f"conflicting fixups at {source:#x}")
    end = 0
    for source, (width, _, _) in sorted(sources.items()):
        if source < end:
            raise ValueError(f"overlapping fixup at {source:#x}")
        end = source + width
    return le, objects, primary, raw, sources


def relocate(raw, sources, bases, data_selector=None):
    image = bytearray(raw)
    for source, (width, index, offset) in sources.items():
        if width == 2:
            # IDA records the object ordinal in its static image. DOS/4GW uses the flat data selector.
            value = index if data_selector is None else data_selector
        else:
            value = bases[index] + offset
        image[source:source + width] = value.to_bytes(width, "little")
    return image


def compare_snapshot(directory, capture, stage, objects, raw, sources, le):
    sample = capture[stage]
    before = sample["before"]
    view = sample["view"]
    selector = sample["selector"]
    if (before != sample["after"] or not before["CR0"] & 1 or before["EFLAGS"] & (1 << 17) or
            not 0 < selector <= 0xffff or view["base"] != 0 or view["limit"] != 0xffffffff or
            view["type"] not in (0x12, 0x13) or not view["flags"].startswith("1") or view["flags"][-2] != "1"):
        raise ValueError(f"{stage} does not describe a paused 32-bit flat view")

    filename = "loaded-before-stack.bin" if stage == "L0" else "application-entry.bin"
    ram = (directory / filename).read_bytes()
    if len(ram) != sample["size"] or sha256(ram).hexdigest() != sample["sha256"]:
        raise ValueError(f"{stage} snapshot identity differs from the receipt")
    bases = {int(index): address for index, address in capture["object_bases"].items()}
    if set(bases) != {obj.index for obj in objects}:
        raise ValueError("capture object bases do not match the LE table")
    spans = sorted((bases[obj.index], bases[obj.index] + obj.vsize) for obj in objects)
    if spans[0][0] < 0 or spans[-1][1] > len(ram) or any(
            left[1] > right[0] for left, right in zip(spans, spans[1:])):
        raise ValueError("capture objects overlap or lie outside the dump")
    if stage == "L0" and [before["CS"], before["EIP"]] != capture["first_stack_write"]["runtime"]:
        raise ValueError("L0 snapshot does not match the first stack write breakpoint")
    if stage == "L1" and (before["EIP"] != bases[le.entry_object] + le.entry_eip or before["DS"] != selector):
        raise ValueError("L1 snapshot does not match the entry point or flat data selector")

    expected = relocate(raw, sources, bases, selector)
    differences = 0
    object_reports = []
    for obj in objects:
        base, start = bases[obj.index], obj.relbase
        actual = ram[base:base + obj.vsize]
        want = expected[start:start + obj.vsize]
        first = None
        count = 0
        bss_count = 0
        for offset, (a, b) in enumerate(zip(actual, want)):
            if a != b:
                if first is None:
                    first = {"offset": offset, "actual": a, "expected": b}
                count += 1
                bss_count += offset >= obj.page_count * le.page_size
        differences += count
        object_reports.append({"index": obj.index, "bytes": obj.vsize, "different_bytes": count,
                               "bss_different_bytes": bss_count, "first_difference": first})
    return {"matches_static_model": differences == 0, "different_bytes": differences,
            "objects": object_reports, "flat_data_selector": selector}


def check(path, capture_dir=None):
    data = path.read_bytes()
    identity = json.loads((TOOLS.parent / "docs/fdps/reference-identity.json").read_text(encoding="utf-8"))
    digest = sha256(data).hexdigest()
    known = [name for name in ("FDPS.EXE", "FD.EXE") if identity["installation"][name]["sha256"] == digest]
    if len(known) != 1:
        raise ValueError("expected a reference FDPS.EXE or FD.EXE")
    name = known[0]
    le, objects, records, raw, sources = read_model(data)
    static = relocate(raw, sources, {obj.index: obj.relbase for obj in objects})
    result = {
        "executable": name,
        "sha256": digest,
        "le_header_offset": le.le_off,
        "data_pages_file_offset": le.module_file_off + le.data_pages_off,
        "entry": objects[le.entry_object - 1].relbase + le.entry_eip,
        "fixup_records": len(records),
        "record_kinds": dict(Counter(f"{r.source_type:02x}/{r.target_flags:02x}" for r in records)),
        "fixup_sources": len(sources),
        "objects": [{
            "index": obj.index,
            "relbase": obj.relbase,
            "virtual_size": obj.vsize,
            "raw_sha256": sha256(raw[obj.relbase:obj.relbase + obj.vsize]).hexdigest(),
            "relocated_sha256": sha256(static[obj.relbase:obj.relbase + obj.vsize]).hexdigest(),
        } for obj in objects],
    }
    if capture_dir is not None:
        capture = json.loads((capture_dir / "report.json").read_text(encoding="utf-8"))
        if (capture["schema"] != "fdps-le-l0-l1-capture-v1" or capture["executable"] != name or
                capture["ok"] is not True or capture["sources_unchanged"] is not True):
            raise ValueError("capture receipt does not match the checked executable")
        result["L0"] = compare_snapshot(capture_dir, capture, "L0", objects, raw, sources, le)
        result["L1_static_comparison"] = compare_snapshot(capture_dir, capture, "L1", objects, raw, sources, le)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("--capture", type=Path, help="directory containing the paired DOSBox snapshots and report")
    args = parser.parse_args()
    try:
        result = check(args.exe, args.capture)
    except (OSError, ValueError, KeyError, OverflowError, StructError) as error:
        print(f"LE check failed: {error}", file=sys.stderr)
        return 1
    print(json.dumps(result, indent=2))
    return int(args.capture is not None and not result["L0"]["matches_static_model"])


if __name__ == "__main__":
    raise SystemExit(main())
