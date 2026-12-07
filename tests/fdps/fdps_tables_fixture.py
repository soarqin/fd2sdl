"""Check table layouts and references in standalone and nested VFS archives."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

from fdps_resume_fixture import vfs


LAYOUTS = {
    "ENEMYDAT.DAT": (91, 10),
    "FRIAPRDA.DAT": (60, 24),
    "FRILEVUP.DAT": (60, 11),
    "GETMGTAB.DAT": (60, 12),
    "ITEM.DAT": (251, 23),
    "MAGICDAT.DAT": (40, 7),
    "PROEQU.DAT": (36, 6),
    "PROMAP.DAT": (41, 10),
    "RANKUP.DAT": (9, 12),
}


def run(tool, build):
    original = (Path(__file__).resolve().parents[2] / "original_game").resolve()
    if build.is_relative_to(original):
        raise ValueError("artifact path inside original resources")
    with tempfile.TemporaryDirectory(prefix="fdps-tables-", dir=build) as directory:
        work = Path(directory).resolve(strict=True)
        assert work.is_relative_to(build)
        archive = work / "tables.vfs"

        def check(blob, error=None, *, mode=None, field=None):
            archive.write_bytes(blob)
            command = [tool, mode, archive] if mode else [tool, archive]
            if field is not None:
                command.append(field)
            result = subprocess.run(command, capture_output=True, encoding="utf-8", timeout=10)
            assert archive.read_bytes() == blob
            if error:
                assert result.returncode == 1 and error in result.stderr and not result.stdout, result
            else:
                assert result.returncode == 0 and not result.stderr, result
            return result.stdout.splitlines()

        tables = {}
        expected = []
        for number, (name, (records, stride)) in enumerate(LAYOUTS.items(), 1):
            data = bytes((index * number + stride) % 256 for index in range(records * stride))
            tables[name] = data
            expected.append(f"{name} records={records} stride={stride} crc32={zlib.crc32(data):08x}")

        child = vfs(tables)
        assert check(vfs({**tables, "OTHER.BIN": b"unrelated entry"})) == expected
        assert check(vfs({"PASS.DAT": b"2\r\n", "data.vfs": child, "AFTER.BIN": b"extra"})) == expected
        assert check(vfs({name.lower(): data for name, data in tables.items()})) == expected

        check(vfs({name: data for name, data in tables.items() if name != "RANKUP.DAT"}), "Missing external table RANKUP.DAT")
        check(vfs({**tables, "ITEM.DAT": tables["ITEM.DAT"][:-1]}), "ITEM.DAT has a partial 23-byte record")
        check(vfs({**tables, "ITEM.DAT": tables["ITEM.DAT"][:-23]}), "ITEM.DAT has 250 records, expected 251")
        check(vfs({**tables, "MAGICDAT.DAT": tables["MAGICDAT.DAT"] + bytes(7)}), "MAGICDAT.DAT has 41 records, expected 40")
        check(vfs({"DATA.VFS": child[:5], "AFTER.BIN": child[5:]}), "Invalid nested DATA.VFS directory")

        # 最后一个子条目指向外层的相邻数据，文件总长足够但子归档范围无效。
        escape = bytearray(child)
        directory, count = struct.unpack_from("<HI", escape, 5)
        struct.pack_into("<I", escape, directory + 26 * (count - 1) + 22, len(child))
        check(vfs({"DATA.VFS": escape, "AFTER.BIN": tables["RANKUP.DAT"]}), "Invalid nested DATA.VFS directory")

        empty = bytes([255]) * 36
        shop_files = {f"SHOP{stage:02d}.DAT": empty for stage in range(30)}
        first_shop = bytearray(empty)
        first_shop[1] = 0
        first_shop[3] = 250
        first_shop[12] = 1
        shop_files["SHOP00.DAT"] = first_shop
        shop_files["SHOP29.DAT"] = empty[:-1] + bytes([3])
        field_path = work / "field.vfs"
        field_blob = vfs(shop_files)
        field_path.write_bytes(field_blob)
        counts = {"SHOP00.DAT": "2,1,0", "SHOP29.DAT": "0,0,1"}
        expected_shops = [f"{name} groups={counts.get(name, '0,0,0')} crc32={zlib.crc32(data):08x}"
                          for name, data in shop_files.items()]

        def pack(field_entries):
            return vfs({"DATA.VFS": child, "FIELD.VFS": vfs(field_entries)})

        item_archive = vfs({"ITEM.DAT": tables["ITEM.DAT"]})
        assert check(item_archive, mode="--shops", field=field_path) == expected_shops
        assert field_path.read_bytes() == field_blob
        assert check(pack(shop_files), mode="--shops") == expected_shops
        check(item_archive, "Cannot read shop FIELD.VFS directory", mode="--shops")
        check(vfs({"FIELD.VFS": field_blob}), "Missing external table ITEM.DAT", mode="--shops")
        check(vfs({"ITEM.DAT": tables["ITEM.DAT"][:-23]}), "ITEM.DAT has 250 records, expected 251",
              mode="--shops", field=field_path)

        missing = {name: data for name, data in shop_files.items() if name != "SHOP07.DAT"}
        check(pack(missing), "Missing or invalid SHOP07.DAT (expected 36 bytes)", mode="--shops")
        check(pack({**shop_files, "SHOP29.DAT": empty[:-1]}), "Missing or invalid SHOP29.DAT", mode="--shops")
        check(pack({**shop_files, "SHOP29.DAT": empty + bytes([0])}), "Missing or invalid SHOP29.DAT", mode="--shops")
        check(pack({**shop_files, "SHOP29.DAT": empty[:-1] + bytes([251])}),
              "SHOP29.DAT group 2 slot 11 item 251 is outside ITEM.DAT", mode="--shops")

        usage = subprocess.run([tool, "--shops"], capture_output=True, encoding="utf-8", timeout=10)
        assert usage.returncode == 2 and "--shops TABLES.VFS [FIELD.VFS]" in usage.stderr, usage

        friend_row = bytes(14) + b"\xff" * 4 + bytes(6)
        friends = bytearray(friend_row * 60)
        friends[59 * 24 + 1] = 35
        friends[59 * 24 + 0x0c] = 250
        friends[59 * 24 + 0x11] = 0
        growth = bytearray((bytes(10) + b"\xff") * 60)
        growth[10] = 0
        growth[-1] = 59
        learning = bytearray(b"\xff" * (60 * 12))
        learning[:2] = bytes([2, 0])
        learning[3] = 254  # 空槽内的未使用字节。
        learning[-2:] = bytes([26, 39])
        enemies = bytearray(91 * 10)
        enemies[90 * 10 + 1] = 39
        promotions = bytearray(9 * 12)
        promotions[-3:] = bytes([59, 35, 255])
        reference_tables = {name: tables[name] for name in ("ITEM.DAT", "PROEQU.DAT", "MAGICDAT.DAT", "PROMAP.DAT")}
        reference_tables.update({"ENEMYDAT.DAT": enemies, "FRIAPRDA.DAT": friends, "FRILEVUP.DAT": growth,
                                 "GETMGTAB.DAT": learning, "RANKUP.DAT": promotions})
        expected_refs = [
            "ENEMYDAT.DAT terrain_refs=91",
            "FRIAPRDA.DAT class_refs=60 item_refs=121",
            "FRILEVUP.DAT learning_refs=2",
            "GETMGTAB.DAT spell_refs=2",
            "RANKUP.DAT slots=36",
        ]
        assert check(vfs(reference_tables), mode="--references") == expected_refs
        assert check(vfs({"DATA.VFS": vfs(reference_tables)}), mode="--references") == expected_refs
        basic_tables = {name: data for name, data in reference_tables.items()
                        if name not in ("ENEMYDAT.DAT", "PROMAP.DAT", "RANKUP.DAT")}
        assert check(vfs(basic_tables), mode="--references") == expected_refs[1:-1]
        assert check(vfs({**basic_tables, "RANKUP.DAT": promotions}), mode="--references") == expected_refs[1:]

        def bad_reference(name, byte, value, error):
            invalid = bytearray(reference_tables[name])
            invalid[byte] = value
            check(vfs({**reference_tables, name: invalid}), error, mode="--references")

        bad_reference("FRIAPRDA.DAT", 59 * 24 + 1, 36, "FRIAPRDA.DAT record 59 class 36 is outside PROEQU.DAT")
        bad_reference("FRIAPRDA.DAT", 59 * 24 + 0x0c, 255, "record 59 byte 0x0c item 255 is outside ITEM.DAT")
        bad_reference("FRIAPRDA.DAT", 59 * 24 + 0x11, 251, "record 59 byte 0x11 item 251 is outside ITEM.DAT")
        bad_reference("FRILEVUP.DAT", len(growth) - 1, 60, "record 59 learning index 60 is outside GETMGTAB.DAT")
        bad_reference("GETMGTAB.DAT", len(learning) - 1, 40, "record 59 slot 5 spell 40 is outside MAGICDAT.DAT")
        bad_reference("GETMGTAB.DAT", len(learning) - 1, 255, "record 59 slot 5 spell 255 is outside MAGICDAT.DAT")
        bad_reference("ENEMYDAT.DAT", 90 * 10 + 1, 40, "record 90 class 40 needs PROMAP.DAT record 41 outside range")
        bad_reference("RANKUP.DAT", len(promotions) - 3, 60, "record 8 slot 3 character 60 is outside FRILEVUP.DAT")
        bad_reference("RANKUP.DAT", len(promotions) - 2, 36, "record 8 slot 3 class 36 is outside PROEQU.DAT")

        without_magic = {name: data for name, data in reference_tables.items() if name != "MAGICDAT.DAT"}
        check(vfs(without_magic), "Missing external table MAGICDAT.DAT", mode="--references")
        without_terrain = {name: data for name, data in reference_tables.items() if name != "PROMAP.DAT"}
        check(vfs(without_terrain), "Missing external table PROMAP.DAT", mode="--references")
        check(vfs({**reference_tables, "RANKUP.DAT": promotions[:-1]}), "RANKUP.DAT has a partial 12-byte record",
              mode="--references")

        def template(unit, first, second, carried=255, spells=(0, 0, 0, 0, 0)):
            row = bytearray(26)
            row[1] = unit
            row[5:13] = bytes([first, second, *([255] * 5), carried])
            row[13:17] = bytes(spells[:4])
            row[25] = spells[4]
            return row

        def map_entry(*rows):
            return bytes([0, 0, len(rows)]) + bytes(128) + b"".join(rows)

        maps = {f"MAP{stage:02d}.DAT": map_entry() for stage in range(30)}
        friend = template(59, 0, 250, carried=250, spells=(1, 2, 4, 8, 128))
        enemy = template(60, 255, 250, spells=(0, 0, 0, 0, 128))
        last_enemy = template(150, 255, 0)
        extra = template(255, 255, 255)
        maps["MAP00.DAT"] = map_entry(friend, enemy)
        maps["MAP29.DAT"] = map_entry(last_enemy) + extra
        maps["MAP46.DAT"] = map_entry(extra)
        row_counts = {0: (1, 1, 4, 6), 29: (0, 1, 1, 0)}
        expected_templates = []
        for stage in range(30):
            friends, enemies, items, spells = row_counts.get(stage, (0, 0, 0, 0))
            expected_templates.append(f"MAP{stage:02d}.DAT friend_refs={friends} enemy_refs={enemies} "
                                      f"item_refs={items} spell_refs={spells}")
        field_blob = vfs(maps)
        field_path.write_bytes(field_blob)
        assert check(child, mode="--templates", field=field_path) == expected_templates
        assert field_path.read_bytes() == field_blob
        assert check(pack(maps), mode="--templates") == expected_templates

        for name in ("FRILEVUP.DAT", "MAGICDAT.DAT"):
            missing = {key: value for key, value in tables.items() if key != name}
            check(vfs(missing), f"Missing external table {name}", mode="--templates", field=field_path)
        check(vfs({**tables, "MAGICDAT.DAT": tables["MAGICDAT.DAT"][:-7]}),
              "MAGICDAT.DAT has 39 records, expected 40", mode="--templates", field=field_path)
        check(child, "Cannot read map FIELD.VFS directory", mode="--templates")
        check(pack({name: data for name, data in maps.items() if name != "MAP29.DAT"}),
              "Missing or invalid MAP29.DAT template extent", mode="--templates")
        check(pack({**maps, "MAP29.DAT": map_entry(last_enemy)[:-1]}),
              "Missing or invalid MAP29.DAT template extent", mode="--templates")

        def bad_template(offset, value, expected):
            invalid = bytearray(last_enemy)
            invalid[offset] = value
            check(pack({**maps, "MAP29.DAT": map_entry(invalid)}),
                  f"MAP29.DAT template 0 {expected}", mode="--templates")

        bad_template(1, 151, "unit 151 needs ENEMYDAT.DAT record 91 outside range")
        bad_template(5, 251, "byte 0x05 item 251 is outside ITEM.DAT")
        bad_template(6, 255, "byte 0x06 item 255 is outside ITEM.DAT")
        bad_template(12, 251, "byte 0x0c item 251 is outside ITEM.DAT")


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
