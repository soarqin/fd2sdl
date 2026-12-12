"""Exercise resume preparation and its command with synthetic saves and media."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from zlib import crc32

from disc_fixture import pack, vfs
from fdps_save_fixture import SAVE_BYTES, encrypted_save


ICON_GROUPS = 245


def text_table(*fragments):
    offset = 2 * len(fragments)
    table, payload = bytearray(), bytearray()
    for fragment in fragments:
        table += struct.pack("<H", offset)
        payload += struct.pack(f"<{len(fragment)}h", *fragment)
        offset += 2 * len(fragment)
    return table + payload


def active_bytes(stage, units, roster):
    plain = bytearray((13 * offset + stage) % 256 for offset in range(SAVE_BYTES))
    plain[0x30C3:0x30D5] = bytes((5, units, stage, 6, 7, 41, 19, 0x41, 0x52, roster,
                                0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE))
    return plain


def snapshot(stage, units, roster=1, *, clear_state=None, template_count=None, last_icon=None, actor_icons=None):
    plain = active_bytes(stage, units, roster)
    if clear_state is not None:
        plain[0x30A3 + clear_state] = 0
    if template_count is not None:
        plain[2] = template_count
    if last_icon is not None:
        plain[0x12A3 + (units - 1) * 0x50 + 7] = last_icon
    if actor_icons is not None:
        assert len(actor_icons) == units
        for actor, icon in enumerate(actor_icons):
            start = 0x12A3 + actor * 0x50
            plain[start + 2] = 255
            plain[start + 7] = icon
    return encrypted_save(plain)[0]


def manual_save(entries):
    plain = bytearray((13 * offset + 37) % 256 for offset in range(SAVE_BYTES))
    plain[0x30C5] = 0xff
    plain[0x30A3 + 31] = 1
    for index, (stage, roster) in enumerate(entries):
        start = 0x312B + 0xA28 * index
        plain[start + 0xA00:start + 0xA02] = bytes((stage, roster))
        for member in range(min(roster, 32)):
            plain[start + 0x50 * member + 7] = member + 1
    return plain


def tile_cel(count, width=1, height=1, *, index_offset=15, colors=None, transparent_left=False):
    header = struct.pack("<5s5H", b"CEL\1\0", index_offset, width, height, count, 2).ljust(index_offset, b"\0")
    first = len(header) + 4 * (count + 1) + 2
    if colors is None:
        span = height
        frames = bytes((0xc0 + width - 1,)) * height * count
    else:
        assert width == 24 and len(colors) == count
        left = b"\xc7" if transparent_left else bytes((7, 0))
        span = (len(left) + 3) * height
        frames = b"".join((left + bytes((0xc7, 7, color))) * height for color in colors)
    index = struct.pack(f"<{count+1}I", *range(first, first + (count + 1) * span, span))
    return header + index + b"\0\0" + frames


def corrupt_frame(cel, frame):
    index, = struct.unpack_from("<H", cel, 5)
    start, = struct.unpack_from("<I", cel, index + 4 * frame)
    return cel[:start] + b"\xff" + cel[start + 1:]


def attributes(flags, movement_costs=False):
    header = struct.pack("<7s3H4s", b"ATR\0\1\x0d\0", len(flags), 4, 4, b"\x01" * 4)
    return header + b"".join(struct.pack("<4B", flag, index, index if movement_costs else 0x5a, 0xa5)
                             for index, flag in enumerate(flags))


PHASE_PCM_SECONDS = 12


def make_phase_saf(half_frames=20):
    def frame(sample, grid, x, y, mode=0, weight=0):
        return struct.pack("<h6xHHhhBh4x", sample, 1, grid, x + 24, y + 24, mode, weight)

    frames = ([frame(0, 0, 8, 8)] + [frame(-1, 0, 8, 8)] * (half_frames - 1) +
              [frame(-1, 1, 121, 60, 1, 8)] * half_frames)
    grids = [struct.pack("<HHh", 1, 1, tile) for tile in range(2)]
    tiles = [bytes((23, color)) * 24 for color in (3, 4)]
    pcm = bytes((160,)) * (11025 * PHASE_PCM_SECONDS)
    samples = [struct.pack("<BBHI", 1, 8, 11025, len(pcm)) + pcm]
    return pack_saf(frames, grids, tiles, samples)


def pack_saf(frames, grids, tiles, samples):
    header = bytearray(struct.pack("<5sHHHB", b"SAF\x06\0", 52, 24, 24, 0))
    sections = bytearray()
    for records in (frames, grids, tiles, samples):
        start = 52 + len(sections)
        offset = start + 4 * len(records)
        for record in records:
            sections += struct.pack("<I", offset)
            offset += len(record)
        sections += b"".join(records)
        header += struct.pack("<HII", len(records), start, offset - start)
    return header + sections


def make_install(path, *, stage18_detail=(5, 4), broken_preview=False, movement_costs=False, extra_misc=()):
    field = {"FDETXT.FON": bytes(64), "FDETXT00.TXT": struct.pack("<3H", 2, 0, 0xffff)}
    field1, field2 = {}, {}
    for stage in range(15, 30):
        groups = 2 if stage in (18, 19, 20, 23, 25) else 1
        map_data = b"\x00\x03\x03" + bytes(131 - 3 + 3 * 26)
        field[f"MAP{stage:02d}.DAT"] = map_data[:-1] if stage == 16 else map_data
        field[f"MAP{stage:02d}.COD"] = struct.pack("<5sHH", b"COD\0\x01", 9, 6) + bytes(6 * 6)
        field[f"FDETXT{stage+1:02d}.TXT"] = struct.pack("<3H", 2, 2 if stage == 15 else 1, 0xffff)
        detail_width, detail_height = (2 if stage == 22 else 5), 4
        if stage == 18:
            detail_width, detail_height = stage18_detail
        detail = bytearray(struct.pack("<7sHH", b"DTL\0\1\x0e\0", detail_width, detail_height))
        detail += bytes(5 + detail_width * detail_height)
        if stage in (18, 26, 27):
            detail[16] = 255
            detail[16 + 2 * detail_width + 2] = 32 if stage == 26 else 31
        if stage == 18:
            detail[-1] = 0x37
        field1[f"M{stage:02d}.DTL"] = detail[:-1] if stage == 21 else detail
        field2[f"DSC{stage:02d}.DAT"] = struct.pack("<I", groups) + bytes(32 * (1 if stage == 20 else groups))
        for index in range(groups):
            width, height = (2, 1) if index else (3, 3)
            if stage in (18, 25) and index == 1:
                width = 513
            grid = struct.pack("<7sHH", b"MPL\0\1\x0b\0", width, height) + bytes(2 * width * height)
            if movement_costs and (stage, index) == (17, 0):
                grid = bytearray(grid)
                grid[11 + 2 * (width + 2)] = grid[11 + 4 * width] = 1
            uses_state = index == 0 and stage in (18, 26, 27)
            if uses_state or stage == 24 or (stage in (18, 25) and index == 1):
                grid = grid[:-2] + b"\x01\0"
            field1[f"M{stage:02d}{index}.MPL"] = grid[:-1] if (stage, index) == (23, 1) else grid
            count = 3 if uses_state and stage != 27 else 2
            cel = tile_cel(1 if (stage, index) == (25, 1) else count)
            if (stage, index) == (17, 0):
                cel = tile_cel(2, 24, 24, colors=(1, 2))
            if (stage, index) == (18, 0):
                cel = tile_cel(3, 24, 24, colors=(2, 255, 3))
                if broken_preview:
                    cel = corrupt_frame(cel, 2)
            field1[f"M{stage:02d}{index}.CEL"] = cel[:-1] if stage == 29 else cel
            if (stage, index) != (19, 1):
                flags = [0] * (1 if stage == 24 else count)
                if uses_state:
                    flags[1] = 0x60 if stage == 27 else 0x20
                if stage == 18:
                    if index == 0:
                        flags[2] = 0x40
                    else:
                        flags[1] = 0x94
                table = attributes(flags, movement_costs)
                field2[f"ATTR{stage:02d}{index}.DAT"] = table[:-1] if stage == 28 else table
    palette = bytearray(768)
    palette[:12] = bytes((4, 8, 12, 63, 0, 0, 0, 0, 63, 0, 63, 0))
    palette[12:21] = bytes((63, 63, 0, 0, 63, 63, 63, 32, 0))
    palette[-3:] = bytes((63, 0, 63))
    misc = {"FDE.PAL": palette}
    if movement_costs:
        row0 = bytes((3, 3, 3, 1, 1, 1, 1, 1, 10, 90))
        class0 = bytes((1, 2, 255, 1, 1, 1, 1, 1, 10, 90))
        other = bytes((1, 5, 255, 1, 1, 1, 1, 1, 0, 60))
        misc["PROMAP.DAT"] = row0 + class0 + other * 39
    misc.update(extra_misc)
    for name, entries in (("FIELD.VFS", field), ("FIELD1.VFS", field1), ("FIELD2.VFS", field2),
                          ("MISC.VFS", misc)):
        (path / name).write_bytes(vfs(entries))
    count = ICON_GROUPS * 12 + 11
    colors = tuple(6 if frame % 12 else 4 + (frame // 12) % 2 for frame in range(count))
    icons = tile_cel(count, 24, 24, colors=colors, transparent_left=True)
    if broken_preview:
        icon = active_bytes(18, 67, 1)[0x12A3 + 7]
        icons = corrupt_frame(icons, icon * 12)
    (path / "ICON.CEL").write_bytes(icons)
    return field


def make_target_install(path):
    items = bytearray(251 * 23)
    for i, (category, low, high) in enumerate(((22, 0, 0), (1, 1, 2), (21, 2, 2), (1, 9, 18), (1, 3, 1))):
        items[i * 23] = category
        items[i * 23 + 11:i * 23 + 13] = bytes((low, high))
    items[7 * 23] = 21
    items[7 * 23 + 11:7 * 23 + 13] = bytes((1, 3))
    # ITEM.DAT 顺序为攻击、命中、防御、回避。
    for i, modifiers in ((0, (-7, 5, 16, -8)), (1, (22, -4, -3, 6)), (3, (9, 8, -2, 0)),
                         (7, (-153, 7, -41, -3))):
        struct.pack_into("<4h", items, i * 23 + 1, *modifiers)
    equipment = bytes((1, 0, 0, 0, 0, 21)).ljust(36 * 6, b"\0")
    costs = bytes((1,) * 8 + (10, 90)) * 41
    palette = bytes((4, 8, 12, 63, 0, 0, 0, 0, 63, 0, 63, 0)).ljust(768, b"\0")
    misc = {"PROMAP.DAT": costs, "ITEM.DAT": items, "PROEQU.DAT": equipment, "FIGHT.PAL": palette}
    make_install(path, movement_costs=True, extra_misc=misc)
    cue = bytes((192,)) * (11025 * PHASE_PCM_SECONDS)
    counter = pack_saf(
        [struct.pack("<h6xHHhhBh4x", 0 if i == 0 else -1, 1, 0, 112, 80, 0, 0) for i in range(24)],
        [struct.pack("<HHh", 1, 1, 0)], [bytes((23, 2)) * 24],
        [struct.pack("<BBHI", 1, 8, 11025, len(cue)) + cue],
    )
    animations = {"ACT007.SAF": make_phase_saf(), "ACT008.SAF": b"invalid", "ACT009.SAF": counter}
    (path / "FIGACT.VFS").write_bytes(vfs(animations))


def target_plain():
    actors = [(0, 0, 2, 0x10, 7, 600), (2, 1, 0, 0x20, 8, 360), (1, 2, 0, 0, 9, 510),
              (1, 1, 1, 0, 10, 420), (0, 2, 0, 1, 11, 160)]
    plain = active_bytes(17, len(actors), 1)
    plain[0x30C8:0x30CA] = bytes(2)
    for i, (x, y, side, flags, icon, hp) in enumerate(actors):
        start = 0x12A3 + i * 0x50
        plain[start:start + 2] = bytes((x, y))
        plain[start + 5:start + 8] = bytes((flags, side, icon))
        plain[start + 0x0A:start + 0x1A] = bytes(16)
        plain[start + 0x20] = plain[start + 0x26] = 0
        plain[start + 0x3B] = 3
        struct.pack_into("<H", plain, start + 0x40, hp)
    plain[0x12AD:0x12B5] = bytes((0, 255, 0x40, 0, 0x48, 1, 0x40, 3))
    plain[0x12A3 + 0x22:0x12A3 + 0x25] = bytes((2, 0x81, 1))
    struct.pack_into("<2h", plain, 0x12A3 + 0x37, 260, 125)
    struct.pack_into("<h", plain, 0x12A3 + 0x3E, -3)
    struct.pack_into("<4h", plain, 0x12A3 + 0x48, 326, 156, 21, 10)
    for i in (1, 2):
        item = 0x12AD + i * 0x50
        plain[item:item + 2] = bytes((0x40, 2))
    return plain


def target_snapshot():
    return encrypted_save(target_plain())[0]


def run(app, native, build):
    repo = Path(__file__).resolve().parents[2]
    if build.is_relative_to((repo / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    env = {key: value for key, value in os.environ.items() if key not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}
    with tempfile.TemporaryDirectory(prefix="fdps-resume-", dir=build) as temporary:
        root = Path(temporary).resolve(strict=True)
        assert root.is_relative_to(build)
        for directory in ("install", "cd1", "cd2", "wrong", "damaged-disc", "exchange", "replacement CD2", "bad-preview"):
            (root / directory).mkdir()
        (root / "weighted-install").mkdir()
        (root / "target-install").mkdir()
        field = make_install(root / "install")
        make_install(root / "bad-preview", broken_preview=True)
        make_install(root / "weighted-install", movement_costs=True)
        make_target_install(root / "target-install")
        (root / "targets.sav").write_bytes(target_snapshot())
        (root / "bad-preview/clean-field1.vfs").write_bytes((root / "install/FIELD1.VFS").read_bytes())
        (root / "bad-preview/clean-icons.cel").write_bytes((root / "install/ICON.CEL").read_bytes())
        for name, tag in (("cd1", b"1"), ("cd2", b"2"), ("wrong", b"1")):
            (root / name / "PACK.VFS").write_bytes(pack(tag))
            (root / name / "MARKER.DAT").write_bytes(tag)
        (root / "damaged-disc/PACK.VFS").write_bytes(b"invalid archive")
        (root / "exchange/MARKER.DAT").write_bytes(b"2")
        (root / "replacement CD2/PACK.VFS").write_bytes(pack(b"2"))
        (root / "replacement CD2/MARKER.DAT").write_bytes(b"R")
        for stage in range(15, 30):
            (root / f"stage{stage}.sav").write_bytes(snapshot(stage, 67 if stage == 18 else 2))
        (root / "stage18-zero.sav").write_bytes(snapshot(18, 67, clear_state=31))
        (root / "stage27-zero.sav").write_bytes(snapshot(27, 2, clear_state=31))
        (root / "bad-map.sav").write_bytes(snapshot(18, 67, template_count=81))
        (root / "bad-icon.sav").write_bytes(snapshot(18, 67, last_icon=ICON_GROUPS))
        for stage in (30, 46, 52, 55):
            (root / f"unsupported{stage}.sav").write_bytes(snapshot(stage, 2))
        (root / "bad-count.sav").write_bytes(snapshot(18, 97))
        (root / "bad-roster.sav").write_bytes(snapshot(18, 67, 33))
        (root / "capacity.sav").write_bytes(snapshot(17, 96, 32))
        (root / "reused-icons.sav").write_bytes(snapshot(17, 5, actor_icons=(244, 0, 244, 1, 0)))
        (root / "full-icon-index.sav").write_bytes(snapshot(17, 96, actor_icons=range(96)))
        (root / "zero-counts.sav").write_bytes(snapshot(17, 0, 0))
        (root / "empty.sav").write_bytes(snapshot(255, 255))
        damaged = bytearray(snapshot(18, 67))
        damaged[0] ^= 1
        (root / "damaged.sav").write_bytes(damaged)
        manual = manual_save(((17, 0), (18, 32), (27, 1)))
        (root / "manual.sav").write_bytes(encrypted_save(manual)[0])
        (root / "bad-slots.sav").write_bytes(encrypted_save(manual_save(((255, 199), (18, 33), (30, 1))))[0])
        bad_icon = manual[:]
        bad_icon[0x312B + 0xA28 + 31 * 0x50 + 7] = ICON_GROUPS
        (root / "bad-slot-icon.sav").write_bytes(encrypted_save(bad_icon)[0])
        prefixes = b"[paths]\ngame_dir=install\ncd1_dir=cd1\nsave_path=stage17.sav\ncd2_dir="
        for number, target in (("valid", "cd2"), ("wrong", "wrong"), ("absent", "absent"), ("bad", "damaged-disc")):
            (root / (number + ".cfg")).write_bytes(prefixes + target.encode("ascii") + b"\n")
        (root / "manual.cfg").write_bytes(prefixes.replace(b"stage17.sav", b"manual.sav") + b"cd2\n")

        def identities():
            return {path.relative_to(root): path.read_bytes() for path in root.rglob("*") if path.is_file()}

        before = identities()
        (root / "retry.sav").write_bytes(before[Path("stage18.sav")])
        memory_save = root / "memory-handoff.sav"
        memory_save.write_bytes(before[Path("manual.sav")])
        subprocess.run([str(native)], cwd=root, env=env, check=True, timeout=10)
        assert not (root / "retry.sav").exists()
        inserted = root / "exchange/PACK.VFS"
        assert inserted.read_bytes() == before[Path("cd2/PACK.VFS")]
        inserted.unlink()
        expected = manual[:]
        edited = active_bytes(17, 2, 1)
        edited[0x30C3] = 9
        edited[0x30C8:0x30CA] = bytes((3, 2))
        actor_end = 0x12A3 + 2 * 0x50
        expected[:actor_end] = edited[:actor_end]
        expected[0x30A3:0x30D5] = edited[0x30A3:0x30D5]
        assert memory_save.read_bytes() == encrypted_save(expected)[0]
        memory_save.unlink()
        memory_lock = memory_save.with_suffix(".sav.lock")
        assert memory_lock.read_bytes() == b""
        memory_lock.unlink()
        session_save = root / "session-output.sav"
        expected = manual[:]
        edited = active_bytes(18, 67, 1)
        edited[0x30C3] = 9
        edited[0x30C8:0x30CA] = bytes((1, 0))
        placement = ((2, 3, 0), (1, 0, 0), (1, 0, 0), (0, 1, 0x81), (0, 4, 0))
        for index in range(67):
            start = 0x12A3 + index * 0x50
            if index < len(placement):
                x, y, flags = placement[index]
                edited[start:start + 2] = bytes((x, y))
                edited[start + 5] = flags
            else:
                edited[start:start + 2] = b"\xff\xff"
                edited[start + 5] |= 1
        actor_end = 0x12A3 + 67 * 0x50
        expected[:actor_end] = edited[:actor_end]
        expected[0x30A3:0x30D5] = edited[0x30A3:0x30D5]
        slot1, slot3, copied = 0x312B, 0x312B + 2 * 0xA28, 0xA0A
        expected[slot1:slot1 + copied] = manual[slot3:slot3 + copied]
        assert session_save.read_bytes() == encrypted_save(expected)[0]
        session_save.unlink()
        session_lock = session_save.with_suffix(".sav.lock")
        assert session_lock.read_bytes() == b""
        session_lock.unlink()
        target_save = root / "target-readback.sav"
        target_lock = target_save.with_suffix(".sav.lock")
        assert target_lock.read_bytes() == b""
        target_save.unlink()
        target_lock.unlink()
        for name in ("chest-refused.sav", "chest-opened.sav"):
            path = root / name
            assert not path.exists()
            lock = path.with_suffix(".sav.lock")
            assert lock.read_bytes() == b""
            lock.unlink()
        for name, actors in (("active-written.sav", 1), ("active-no-actors.sav", 0), ("first-active.sav", 1)):
            changed = active_bytes(18, actors, 1)
            changed[0x30C3], changed[0x30C8] = 9, 12
            changed[0x12A3], changed[0x30A3] = 3, 0x40
            if name == "first-active.sav":
                expected = bytearray(SAVE_BYTES)
                for offset in (0x3B2B, 0x4553, 0x4F7B, 0x59A3):
                    expected[offset] = 255
            else:
                expected = active_bytes(17, 2, 1)
            stop = 0x12A3 + actors * 0x50
            expected[:stop] = changed[:stop]
            expected[0x30A3:0x30D5] = changed[0x30A3:0x30D5]
            output = root / name
            assert output.read_bytes() == encrypted_save(expected)[0]
            output.unlink()
        expected = manual[:]
        expected[0x312B:0x3B35] = manual[0x3B53:0x455D]
        expected[0x312B] = 91
        expected[0x312B + 0x9EC] = 0x62
        expected[0x3B2C], expected[0x3B2F] = 0, 0xA7
        written_slot = root / "manual-written.sav"
        assert written_slot.read_bytes() == encrypted_save(expected)[0]
        written_slot.unlink()
        first = bytearray([255]) * SAVE_BYTES
        first[0x3B53:0x455D] = expected[0x312B:0x3B35]
        first_slot = root / "first-manual.sav"
        assert first_slot.read_bytes() == encrypted_save(first)[0]
        first_slot.unlink()
        for slot in (1, 2, 3):
            start = 0x312B + 0xA28 * (slot - 1)
            expected = f"{crc32(manual[start+0xA00:start+0xA0A]):08x} {crc32(manual[start:start+0xA00]):08x}\n"
            actual = subprocess.check_output([str(native), "--fingerprint-slot", str(slot), "manual.sav"],
                                             cwd=root, env=env, encoding="utf-8", timeout=10)
            assert actual == expected

        def invoke(config, *args, environment=env, exit_code=0, command="--check-resume"):
            result = subprocess.run([str(app), "--config", config + ".cfg", command, *args],
                                    cwd=root, env=environment, encoding="utf-8", capture_output=True, timeout=10)
            assert result.returncode == exit_code, result
            return result.stdout if not exit_code else result.stderr

        cd1 = "stage=17 turn=5 units=2 roster=1 disc=CD1\n"
        cd2 = "stage=18 turn=5 units=67 roster=1 disc=CD2\n"
        assert invoke("valid") == cd1
        assert invoke("valid", "stage18.sav") == cd2
        overridden = dict(env, FDPSSDL_SAVE_PATH="stage18.sav")
        assert invoke("valid", environment=overridden) == cd2
        assert invoke("valid", "stage17.sav", environment=overridden) == cd1
        assert "CD2 PACK.VFS disc number does not match" in invoke("wrong", "stage18.sav", exit_code=1)
        assert "Cannot open CD2 PACK.VFS" in invoke("absent", "stage18.sav", exit_code=1)
        assert "CD2 PACK.VFS archive or PASS.DAT is invalid" in invoke("bad", "stage18.sav", exit_code=1)
        assert "FDETXT16.TXT fragment 0 glyph 2 is out of range" in invoke("valid", "stage15.sav", exit_code=1)
        assert "Invalid scene MAP template extent in MAP16.DAT" in invoke("valid", "stage16.sav", exit_code=1)
        assert "Invalid saved MAP template extent" in invoke("valid", "bad-map.sav", exit_code=1)
        assert "Actor 66 icon 245 is outside ICON.CEL frame range" in invoke("valid", "bad-icon.sav", exit_code=1)
        assert invoke("valid", "zero-counts.sav") == "stage=17 turn=5 units=0 roster=0 disc=CD1\n"
        assert "ATTR191.DAT" in invoke("valid", "stage19.sav", exit_code=1)
        assert "DSC20.DAT" in invoke("valid", "stage20.sav", exit_code=1)
        assert "dimensions or length in M21.DTL" in invoke("valid", "stage21.sav", exit_code=1)
        assert "does not cover M220.MPL" in invoke("valid", "stage22.sav", exit_code=1)
        assert "dimensions or length in M231.MPL" in invoke("valid", "stage23.sav", exit_code=1)
        assert "Tile 1 at (2,2) in M240.MPL" in invoke("valid", "stage24.sav", exit_code=1)
        assert "Tile 1 at (512,0) in M251.MPL" in invoke("valid", "stage25.sav", exit_code=1)
        assert "Terrain state index 32 at (2,2) in M26.DTL" in invoke("valid", "stage26.sav", exit_code=1)
        assert "Saved terrain tile 2 at (2,2) in M270.MPL" in invoke("valid", "stage27.sav", exit_code=1)
        assert invoke("valid", "stage27-zero.sav") == "stage=27 turn=5 units=2 roster=1 disc=CD2\n"
        assert "Invalid scene ATTR length in ATTR280.DAT" in invoke("valid", "stage28.sav", exit_code=1)
        assert "Invalid scene CEL index in M290.CEL" in invoke("valid", "stage29.sav", exit_code=1)
        for stage in (30, 46, 52, 55):
            assert f"Unsupported active snapshot stage {stage}" in invoke("valid", f"unsupported{stage}.sav", exit_code=1)
        assert "Usage:" in invoke("valid", "stage17.sav", "extra", exit_code=2)

        def check_slot(config, *args, **kwargs):
            return invoke(config, *args, command="--check-slot", **kwargs)

        assert check_slot("manual", "1") == "slot=1 stage=17 roster=0 disc=CD1\n"
        assert check_slot("valid", "2", "manual.sav") == "slot=2 stage=18 roster=32 disc=CD2\n"
        assert check_slot("valid", "3", environment=dict(env, FDPSSDL_SAVE_PATH="manual.sav")) == \
            "slot=3 stage=27 roster=1 disc=CD2\n"
        assert "Manual slot 1 is empty" in check_slot("valid", "1", "bad-slots.sav", exit_code=1)
        assert "Manual slot 2 has an invalid count" in check_slot("valid", "2", "bad-slots.sav", exit_code=1)
        assert "Unsupported manual slot stage 30" in check_slot("valid", "3", "bad-slots.sav", exit_code=1)
        assert "Roster member 31 icon 245" in check_slot("valid", "2", "bad-slot-icon.sav", exit_code=1)
        assert "checksum mismatch" in check_slot("valid", "2", "damaged.sav", exit_code=1)
        assert "disc number does not match" in check_slot("wrong", "2", "manual.sav", exit_code=1)
        assert "Cannot open CD2 PACK.VFS" in check_slot("absent", "2", "manual.sav", exit_code=1)
        for args in ((), ("0",), ("4",), ("01",), ("2", "manual.sav", "extra")):
            assert "Usage:" in check_slot("manual", *args, exit_code=2)

        def reject_resource(name, payload, message, *, slot=None):
            path = root / "install" / name
            original = path.read_bytes()
            path.write_bytes(payload)
            try:
                outcome = check_slot("manual", slot, exit_code=1) if slot else invoke("valid", "stage18.sav", exit_code=1)
                assert message in outcome
                assert path.read_bytes() == payload
            finally:
                path.write_bytes(original)

        reject_resource("ICON.CEL", tile_cel(12, 24, 24)[:-1], "Invalid installation ICON.CEL index")
        reject_resource("ICON.CEL", tile_cel(12, 23, 24), "Invalid installation ICON.CEL dimensions")
        reject_resource("ICON.CEL", tile_cel(12, 24, 24, index_offset=16), "ICON.CEL dimensions or index position")
        reject_resource("MISC.VFS", vfs({"FDE.PAL": bytes(767)}), "short scene resource FDE.PAL")
        reject_resource("MISC.VFS", vfs({"FDE.PAL": bytes(767) + b"\x40"}), "FDE.PAL component 767 is outside VGA range")
        reject_resource("MISC.VFS", vfs({"FDE.PAL": bytes(768), "PROMAP.DAT": bytes(409)}),
                        "Invalid scene movement table PROMAP.DAT")
        reject_resource("FIELD1.VFS", (root / "bad-preview/FIELD1.VFS").read_bytes(),
                        "Invalid preview frame 2 in M180.CEL")
        icon = active_bytes(18, 67, 1)[0x12A3 + 7]
        reject_resource("ICON.CEL", (root / "bad-preview/ICON.CEL").read_bytes(),
                        f"Invalid preview frame {icon * 12} in ICON.CEL")
        reject_resource("FIELD.VFS", vfs({**field, "FDETXT00.TXT": struct.pack("<3H", 2, 2, 0xffff)}),
                        "FDETXT00.TXT fragment 0 glyph 2 is out of range")
        reject_resource("FIELD.VFS", vfs({name: content for name, content in field.items() if name != "MAP18.COD"}),
                        "Missing or short scene resource MAP18.COD", slot="2")
        short_cod = struct.pack("<5sHH", b"COD\0\x01", 9, 5) + bytes(6 * 5)
        reject_resource("FIELD.VFS", vfs({**field, "MAP18.COD": short_cod}), "MAP18.COD has 5 positions, needs 6", slot="2")
        assert identities() == before


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
