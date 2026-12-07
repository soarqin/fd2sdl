"""Exercise the selector record and the partially file-backed tail used by FDPS/FD."""

from hashlib import sha256
from pathlib import Path
from struct import pack_into
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from fdps.check_le import compare_snapshot, read_model, relocate
from rebuild_fd2_analysis import apply_fixups, parse_fixups
from validate_le_fixups import decode_independently


def tiny_le(records, page):
    le = 0x40
    page_data = 0x180
    section = 0xac
    record_table = section + 8
    imports = record_table + len(records)
    image = bytearray(page_data + len(page))
    image[:2] = b"MZ"
    pack_into("<I", image, 0x3c, le)
    image[le:le + 2] = b"LE"
    pack_into("<HH", image, le + 8, 2, 1)
    pack_into("<III", image, le + 0x14, 1, 1, 0)
    pack_into("<III", image, le + 0x28, 8, len(page), imports - section + 1)
    pack_into("<III", image, le + 0x40, 0x90, 1, 0xa8)
    pack_into("<IIIII", image, le + 0x68, section, record_table, imports, 0, imports)
    pack_into("<I", image, le + 0x80, page_data)
    pack_into("<6I", image, le + 0x90, 12, 0x10000, 0x2043, 1, 1, 0)
    image[le + 0xa8:le + section] = bytes.fromhex("00 00 01 00")
    pack_into("<II", image, le + section, 0, len(records))
    image[le + record_table:le + imports] = records
    image[page_data:] = page
    return bytes(image)


class FdpsLETest(unittest.TestCase):
    def test_two_byte_selector_preserves_neighbors_and_requires_opt_in(self):
        data = tiny_le(bytes.fromhex("02 00 00 00 01"), b"\0\0DATA!")
        le, objects, records, raw, sources = read_model(data)
        self.assertEqual(sources, {0x10000: (2, 1, 0)})
        runtime = relocate(raw, sources, {1: 0x2000}, 0x0168)
        self.assertEqual(runtime[0x10000:0x10007], b"h\x01DATA!")
        self.assertEqual(raw[0x10000:0x10007], b"\0\0DATA!")
        with self.assertRaises(ValueError):
            parse_fixups(data, le, objects)
        with self.assertRaises(ValueError):
            decode_independently(data)
        with self.assertRaises(ValueError):
            apply_fixups(raw, records)

    def test_offset_source_can_end_in_page_zero_fill(self):
        data = tiny_le(bytes.fromhex("07 00 04 00 01 03 00"), b"DATA\x03\0\0")
        _, _, _, raw, sources = read_model(data)
        self.assertEqual(raw[0x10004:0x10008], b"\x03\0\0\0")
        runtime = relocate(raw, sources, {1: 0x12000})
        self.assertEqual(runtime[0x10004:0x10008], bytes.fromhex("03 20 01 00"))

    def test_truncated_and_overlapping_records_fail(self):
        for encoded in ("02 00 00 00", "02 00 02 00 01 07 00 00 00 01 00 00"):
            with self.subTest(encoded=encoded), self.assertRaises(ValueError):
                read_model(tiny_le(bytes.fromhex(encoded), bytes(7)))

    def test_bss_difference_fails_full_snapshot_comparison(self):
        data = tiny_le(bytes.fromhex("02 00 00 00 01"), b"\0\0DATA!")
        le, objects, _, raw, sources = read_model(data)
        bases = {1: 0x100}
        registers = {"CS": 0x80, "EIP": 0x24, "CR0": 1, "EFLAGS": 2}
        view = {"base": 0, "limit": 0xffffffff, "type": 0x12, "flags": "10011"}
        image = relocate(raw, sources, bases, 0x168)
        ram = bytearray(bases[1]) + image[0x10000:]
        with tempfile.TemporaryDirectory() as temp:
            directory = Path(temp)
            for value in (0, 1):
                ram[-1] = value
                (directory / "loaded-before-stack.bin").write_bytes(ram)
                capture = {
                    "object_bases": bases, "first_stack_write": {"runtime": [0x80, 0x24]},
                    "L0": {"before": registers, "after": registers, "view": view, "selector": 0x168,
                           "size": len(ram), "sha256": sha256(ram).hexdigest()},
                }
                result = compare_snapshot(directory, capture, "L0", objects, raw, sources, le)
                self.assertEqual(result["matches_static_model"], value == 0)
                self.assertEqual(result["objects"][0]["bss_different_bytes"], value)


if __name__ == "__main__":
    unittest.main()
