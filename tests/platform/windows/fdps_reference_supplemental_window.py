"""Compare FDPS village trades, WIN26 and player casting using local original-game recordings."""
from functools import cache
import json
import os
from pathlib import Path
import re
import struct
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_window_support import capture_series, skip_opening, wait_for_wgc_frame
from fdps_reference_art_phases import map_tiles, shadow_blender, still_field_poses
from fdps_reference_cel import blit_frame, cel_frame, icon_panel_frames
from fdps_reference_cd2_field_window import SIZE
from fdps_reference_first_victory_window import compare_checkpoint, reference_frames, reference_rgb
from fdps_reference_palette import indexed_frame, original_dac_run, original_vga_plane, terrain_palette
from original_resources import ASSET_SUFFIXES, verify
from check_cel_indexes import reference_frame
from check_saf_indexes import section_records
from index_inputs import iter_resources
from run_original_comparison import Capture, running


def panel_planes(pixels, background, icons, icon, position, *, number=None, hp=None):
    """Rebuild the three original icon poses on the panel's recorded background."""
    for panel in icon_panel_frames(background, icons, icon, number=number, hp=hp):
        out = Image.frombytes("L", (320, 200), pixels)
        out.paste(panel, position)
        yield out.tobytes()


def shop_roster_poses(pixels, entry, icons, members, selection, *, equipment=False):
    # sub_336D0 and the equipment preview compose both portraits over SHOPWIN.CEL.
    assert len(members) == 160
    background = Image.new("L", (320, 200))
    background.paste(cel_frame(entry("SHOPWIN.CEL"), 0).crop((5, 3, 309, 70)), (8, 125))
    x0, y, label_y, bar_y = (12, 134, 151, 142) if equipment else (14, 131, 147, 136)
    blit_frame(background, cel_frame(entry("SELBAR.CEL"), 2), 8 + 101 * selection, bar_y)
    command = entry("COMMAND.CEL")
    tiles = []
    for slot, x in enumerate((x0, x0 + 101)):
        blit_frame(background, cel_frame(command, 42), x - 2, label_y)
        blit_frame(background, cel_frame(command, 43), x + 23, label_y)
        tile = background.crop((x, y, x + 24, y + 24))
        tiles.append(list(icon_panel_frames(tile, icons, members[80 * slot + 7])))
    for a in range(3):
        for b in range(max(0, a - 1), min(3, a + 2)):
            field = Image.frombytes("L", (320, 200), pixels)
            field.paste(tiles[0][a], (x0, y))
            field.paste(tiles[1][b], (x0 + 101, y))
            yield field.tobytes(), {"portraits": (a, b)}


def stage26_actor_poses(install, camera, pixels, actors, foreground=None, *, ground_transform=None):
    offsets, poses, native = still_field_poses(
        install, 26, camera, None, actors, pixels, foreground,
        clock_steps=True, ground_transform=ground_transform)
    seen = set()
    for pose, bits in poses:
        bits = bytes(bits)
        if bits in seen:
            continue
        seen.add(bits)
        plane = bytearray(pixels)
        for offset, index in zip(offsets, bits, strict=True):
            plane[offset] = index
        yield bytes(plane), dict(original_actors=native, sdl_actors=pose)


def win26_first_page_poses(install, fixture, pixels):
    # WIN26.DAT @0x1c、0x21 放置槽 2 和 1，@0x63 向上走一格。首页下缘露出两人的小像。
    script = next(data for name, data in iter_resources(install / "ICONANI.VFS", ".DAT")
                  if name == "ICONANI.VFS/WIN26.DAT")
    assert script[0x1c:0x26] == bytes((10, 2, 7, 13, 2, 10, 1, 9, 13, 2))
    assert script[0x63:0x6b] == bytes((1, 1, 1, 8, 2, 2, 1, 2))
    saved = decode_save(fixture)
    actors = bytearray()
    for slot, x in ((1, 9), (2, 7)):
        offset = 0x12a3 + 80 * slot
        actor = bytearray(saved[offset:offset + 80])
        actor[:2] = bytes((x, 12))
        actor[3:5] = bytes((2, 0))
        actor[5] &= ~1
        actor[0x22:0x28] = bytes(6)  # SHOW 清除能力修正和行动限制。
        actors.extend(actor)
    return stage26_actor_poses(install, (48, 96), pixels, actors,
                               lambda x, y: 9 <= x < 311 and 120 <= y < 193)


def healing_target_poses(install, executable, entry, pixels, actors):
    # sub_2C330 @0x2c330 mixes the range under the cursor and both actor passes.
    caster_x, caster_y = actors[:2]
    reach = entry("MAGICDAT.DAT")[7 * 14 + 3]
    tiles, tile_at = map_tiles(install, 26)
    edge = cel_frame(tiles, tile_at(caster_x - reach, caster_y))
    probe_x, probe_y = 4 + 24 * (caster_x - reach) - 96, 4 + 24 * caster_y - 240
    probe = [(edge.getpixel((x, y)), pixels[320 * (probe_y + y) + probe_x + x])
             for y in range(14) for x in range(2, 22)]
    start = 0x2b280 - 0xe00
    palette = entry("FDE.PAL")
    tints = [shadow_blender(palette, weight) for weight in sorted(set(executable[start:start + 14]))]
    tint, = (mix for mix in tints if all(mix(255, tile) == index for tile, index in probe))
    # sub_2C6A0 @0x2c6a0 模式 3 的五块光标覆盖原版着色后的地形。
    frames = {(0, 0): 14, (0, -1): 2, (-1, 0): 3, (1, 0): 4, (0, 1): 5}
    cursors = {cell: cel_frame(entry("CUSOR.CEL"), frame) for cell, frame in frames.items()}

    def terrain(px, py, index):
        gx, sx = divmod(px + 96 - 4, 24)
        gy, sy = divmod(py + 240 - 4, 24)
        dx, dy = gx - caster_x, gy - caster_y
        if (dx, dy) in cursors:
            cursor = cursors[dx, dy].getpixel((sx, sy))
            if cursor >= 0:
                return cursor
        return tint(255, index) if abs(dx) + abs(dy) <= reach else index

    return stage26_actor_poses(install, (96, 240), pixels, actors, ground_transform=terrain)


def spell_poses(install, asset, pixels, actors, target, frame_index):
    # sub_26E00 @0x26f85 在 (96,240) 的视口依次绘制投影、小像和单个目标的 SAF。
    # 从 EMG14 解码覆盖坐标，保持原版已绘制的每个法术像素。
    frames, grids, tiles = (list(section_records(asset, struct.unpack_from("<HII", asset, offset)))
                            for offset in (12, 22, 32))
    width, height = struct.unpack_from("<HH", asset, 7)
    frame = frames[frame_index]
    assert struct.unpack_from("<H", frame, 8)[0] == 1
    grid, x, y, mode = struct.unpack_from("<HhhB", frame, 10)
    assert mode == 0
    target_x, target_y = actors[80 * target:80 * target + 2]
    x, y = x + 24 * target_x - 96 - 44, y + 24 * target_y - 240 - 50
    columns, rows = struct.unpack_from("<hh", grids[grid])
    foreground = set()
    for tile_row in range(rows):
        for column in range(columns):
            tile = struct.unpack_from("<h", grids[grid], 4 + 2 * (columns * tile_row + column))[0]
            if tile < 0:
                continue
            raster = reference_frame(tiles[tile], width, height, 2)
            for i, color in enumerate(raster):
                if color == 0xa5:
                    continue
                px, py = x + column * width + i % width, y + tile_row * height + i // width
                if 4 <= px < 316 and 4 <= py < 196:
                    assert pixels[320 * py + px] == color, (frame_index, px, py)
                    foreground.add((px, py))
    assert foreground
    for plane, phase in stage26_actor_poses(install, (96, 240), pixels, actors, lambda x, y: (x, y) in foreground):
        yield plane, dict(phase, saf=frame_index)


def check_growth(start, original, saved, table, seeds):
    # sub_1E370 @0x1e370 对五项非零区间各抽一次，sub_23980 @0x23980 将存活者的 HP、MP 恢复到上限。
    offsets = (55, 57, 62, 66, 70)
    row = table[11 * start[7]:11 * start[7] + 10]
    gains = [0] * len(offsets)
    for seed in seeds:
        for i, (low, high) in enumerate(zip(row[::2], row[1::2], strict=True)):
            gains[i] += low
            if high > low:
                seed = (1103515245 * seed + 12345) & 0xffffffff
                gains[i] += (seed >> 16 & 0x7fff) % (high - low)
    assert start[33] + len(seeds) == saved[33] == original[33]
    for offset, gain, low, high in zip(offsets, gains, row[::2], row[1::2], strict=True):
        base, native, actual = (struct.unpack_from("<H", unit, offset)[0] for unit in (start, original, saved))
        assert low * len(seeds) <= native - base <= max(low, high - 1) * len(seeds)
        assert actual == base + gain, (offset, base, gain, actual)
    for unit in (original, saved):
        assert unit[64:66] == unit[66:68] and unit[68:70] == unit[70:72]
    for base, combat in zip(offsets[:3], (72, 74, 76), strict=True):
        differences = [struct.unpack_from("<h", unit, combat)[0] - struct.unpack_from("<h", unit, base)[0]
                       for unit in (original, saved)]
        assert differences[0] == differences[1], (base, differences)
    variable = {i for offset in (*offsets, 64, 68, 72, 74, 76) for i in (offset, offset + 1)}
    assert all(a == b for i, (a, b) in enumerate(zip(original, saved, strict=True)) if i not in variable)


def manual_date_plane(pixels, entry, original, saved):
    # sub_24A40 @0x24a40 writes the slot's date over SAVE.CEL and COMMAND.CEL using sub_17530.
    background = Image.new("L", (320, 200))
    blit_frame(background, cel_frame(entry("SAVE.CEL"), 0), 0, 0)
    command, number = entry("COMMAND.CEL"), entry("NUMBER.CEL")
    for frame, x, y in ((55, 52, 45), (56, 73, 45), (57, 106, 46)):
        blit_frame(background, cel_frame(command, frame), x, y)
    native = Image.frombytes("L", (320, 200), pixels)
    expected = native.copy()
    for x, y, color, component in ((113, 45, 1, 3), (94, 45, 1, 2), (113, 55, 2, 0), (94, 55, 2, 1)):
        bounds = (x, y, x + 12, y + 8)
        tile = background.crop(bounds)
        for frame, stamp in ((native, original[component]), (expected, saved[component])):
            digits = tile.copy()
            for column, digit in enumerate(f"{stamp:02d}"):
                blit_frame(digits, cel_frame(number, color * 13 + int(digit)), 6 * column, 0)
            if frame is native:
                assert digits.tobytes() == frame.crop(bounds).tobytes(), bounds
            else:
                frame.paste(digits, bounds)
    return expected.tobytes()


def run(case, app, driver, artifacts, install, cd1, cd2, recording):
    protected = (install, cd1, cd2, recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt, fixture = (recording / name for name in ("report.json", "fixture.sav"))
    original = json.loads(receipt.read_bytes())
    source_case = {"church": "village", "stage26-good": "good"}.get(case, case)
    assert original["passed"] and original["case"] == f"original-{source_case}"
    frames = reference_frames(recording, original)
    prefixes = {"shops": ("item-", "hidden-"), "bad-ending": ("win26-",),
                "player-spell": ("player-spell-",),
                "village-services": ("sale-", "item-menu-after-sale", "transfer-", "weapon-"),
                "church": ("revive", "church-"), "stage26-good": ("good-",)}
    if case in prefixes:
        frames = {name: path for name, path in frames.items() if name.startswith(prefixes[case])}
        # 旧录制只保留了一个动画相位。继续检查商店交易和写档后的选择画面。
        if case == "shops":
            frames.pop("item-recipient", None)
        elif case == "stage26-good":
            frames.pop("good-save-picker", None)
    else:
        # sub_2B4F0 @0x2b9e0 已提交选格视口。首次按键轮询之前仍可能保留旧地形栏。
        target = "spell-target-idle" if "spell-target-idle" in frames else "spell-target"
        effects = ("spell-effect", "spell-effect-next", "spell-effect-later") if case == "spell-heal" else ("spell-effect",)
        frames = {"spell-list": frames["spell-list"], "spell-target": frames[target],
                  **{name: frames[name] for name in effects}}
    sums = {name: digest for digest, name in (line.split("  ", 1) for line in
            (recording / "SHA256SUMS").read_text(encoding="utf-8").splitlines())}
    page_stages = {"bad-ending": {"win26-first-page": 26},
                   "stage26-good": {"good-first-page": 26, "good-next-opening": 27}}.get(case, {})
    inventories = {"sale-inventory-first": "SALE", "sale-inventory-last": "SALE", "transfer-inventory": "TRANSFER"}
    rosters = {"sale-roster": ("SALE", 0, False), "transfer-destination": ("TRANSFER", 1, False),
               "weapon-recipient": ("WEAPON", 0, True)}
    indexed_names = set(page_stages)
    if case == "stage26-good":
        indexed_names.update(("good-next-field", "good-save-written"))
    elif case == "village-services":
        indexed_names.update((*inventories, *rosters))
    elif case in ("spell-heal", "spell-status"):
        indexed_names.update(("spell-list", *effects))
    if case == "spell-heal":
        indexed_names.add("spell-target")
    guest_samples = {row["name"]: row["guest_sample"] for row in original["checkpoints"] if "guest_sample" in row}
    indexed = {}
    for name in indexed_names:
        native = target if case == "spell-heal" and name == "spell-target" else name
        indexed[name] = recording / f"{native}-{guest_samples[native]}.vga"
    sources = []
    evidence = (receipt, fixture, *frames.values(), *indexed.values())
    if case in ("village-services", "church"):
        evidence += tuple(recording / name for name in sums if name.endswith(("-MEMBERS.BIN", "-FUNDS.BIN")))
    if case == "stage26-good":
        evidence += (recording / "manual.sav", recording / "GOOD-NEXT-FIELD-ACTORS.BIN")
    elif case in ("spell-heal", "spell-status"):
        evidence += (recording / "SPELL-BEFORE-ACTORS.BIN",)
    if case == "spell-heal":
        evidence += (recording / "SPELL-HUD-IDLE.BIN", recording / "SPELL-TARGET-CURSOR.BIN")
    for path in evidence:
        assert path.resolve(strict=True).is_relative_to(recording), path
        sources.append((path, {"size": path.stat().st_size, "sha256": sums[path.name]}))
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    for digest in (sums[fixture.name], identity["installation"]["FDPS.EXE"]["sha256"]):
        assert any(row["unchanged"] and row["sha256"] == digest for row in original["sources"])
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    sources.extend((disc / "PACK.VFS", identity["disc"][str(number)]["pack"])
                   for number, disc in enumerate((cd1, cd2), 1))
    disc = cd1 if case in ("shops", "village-services", "church") else cd2
    required_media = (disc / "FD1.VID", disc / "FD1.AUD", disc / "audio/track02.ogg")
    if case == "bad-ending":
        required_media += (cd2 / "END.VID", cd2 / "END.AUD")
    sources.extend((path, fact(path)) for path in (app, driver, *required_media))
    verify(sources)
    executable = (install / "FDPS.EXE").read_bytes()
    planes = {name: original_vga_plane(path.read_bytes(), reference_rgb(frames[name]))
              for name, path in indexed.items()}
    variants = {}

    @cache
    def original_entry(name):
        return next(data for path, data in iter_resources(install / "MISC.VFS", Path(name).suffix)
                    if path.upper() == f"MISC.VFS/{name}")

    if case == "village-services":
        icons = (install / "ICON.CEL").read_bytes()
        squads = {action: (recording / f"{action}-BEFORE-MEMBERS.BIN").read_bytes()
                  for action in ("SALE", "TRANSFER", "WEAPON")}
        for name, (action, selection, equipment) in rosters.items():
            dac, pixels = planes[name]
            poses = list(shop_roster_poses(pixels, original_entry, icons, squads[action], selection, equipment=equipment))
            assert any(plane == pixels for plane, _ in poses), name
            variants[name] = [(indexed_frame(plane, dac), phase) for plane, phase in poses]
        # sub_170C0 uses the same (161,10) SHADOW.CEL base as the spell list.
        background = cel_frame(original_entry("SHADOW.CEL"), 3)
        for name, action in inventories.items():
            dac, pixels = planes[name]
            poses = list(panel_planes(pixels, background, icons, squads[action][7], (161, 10)))
            assert pixels in poses, name
            variants[name] = [(indexed_frame(plane, dac), {"portrait": i}) for i, plane in enumerate(poses)]

    if case in ("spell-heal", "spell-status"):
        actors = (recording / "SPELL-BEFORE-ACTORS.BIN").read_bytes()
        icons = (install / "ICON.CEL").read_bytes()
        dac, pixels = planes["spell-list"]
        # sub_278E0 @0x278e0 合成 SHADOW.CEL 第 3 帧与 12*缓存槽号+步态帧。
        poses = list(panel_planes(pixels, cel_frame(original_entry("SHADOW.CEL"), 3), icons, actors[2], (161, 10)))
        assert pixels in poses
        variants["spell-list"] = [(indexed_frame(plane, dac), {"portrait": i}) for i, plane in enumerate(poses)]
        cast = original["cast"]
        asset = original_entry(f"EMG{cast['spell']:02}.SAF")
        for name, frame_index in zip(effects, (5, 8, 11) if case == "spell-heal" else (5,), strict=True):
            dac, pixels = planes[name]
            variants[name] = [(indexed_frame(plane, dac), phase) for plane, phase in
                              spell_poses(install, asset, pixels, actors, cast["target"], frame_index)]
    if case == "spell-heal":
        dac, pixels = planes["spell-target"]
        assert (recording / "SPELL-HUD-IDLE.BIN").read_bytes() == bytes((1, 0))
        y, mode, x = struct.unpack("<3I", (recording / "SPELL-TARGET-CURSOR.BIN").read_bytes())
        assert (x, y, mode) == (24 * actors[0], 24 * actors[1], 3)
        variants["spell-target"] = [(indexed_frame(plane, dac), phase) for plane, phase in
                                    healing_target_poses(install, executable, original_entry, pixels, actors)]

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f"{case}-", dir=artifacts)).resolve(strict=True)
    assert work.is_relative_to(artifacts) and not any(work.is_relative_to(path) for path in protected)
    log, config, save = (work / name for name in ("run.log", "reference.cfg", "FDE.SAV"))
    initial = fixture.read_bytes()
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    app_logging = "trace" if case in ("spell-heal", "spell-status") else "debug"
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING=f"audio=debug,app={app_logging}", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"reference": str(recording),
              "sources": [dict(path=str(path), size=entry["size"], sha256=entry["sha256"]) for path, entry in sources],
              "processes": [], "keys": [], "checkpoints": [], "series": {}, "passed": False}
    captured = []

    def seen(pattern, count=1, timeout=30):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            output = log.read_text(encoding="utf-8")
            if output.count(pattern) >= count:
                return output
            if process.poll() is not None:
                break
            time.sleep(.02)
        raise AssertionError(f"Missing game response {pattern!r} ({count}): {log}")

    def send(key, response, count=1, *, timeout=30):
        controls.key(key, fast=True)
        return seen(response, count, timeout)

    def checkpoint(name, *, key=None, response=None, seconds=2.55, timeout=30, following=()):
        record = report["series"][name] = {}
        with capture_series(controls, name, record, size=SIZE, interval_ms=9,
                            max_ms=int((timeout + seconds + 3) * 1000), frame_limit=1400) as folder:
            after = 0
            if key:
                controls.key(key, fast=True)
                delivery = controls.trace[-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                after = delivery["down_tick_ms"]
            if response:
                output = seen(*response, timeout=timeout)
                if name in page_stages:
                    page = response[1] if len(response) > 1 else 1
                    phase = int(re.findall(r"FDPS opening dialogue 0x[0-9a-f]+ palette=(\d+)\n", output)[page - 1])
                    dac, pixels = planes[name]
                    dac, phases = terrain_palette(executable, dac, page_stages[name], phase)
                    poses = win26_first_page_poses(install, fixture, pixels) if name == "win26-first-page" else [(pixels, {})]
                    variants[name] = [(indexed_frame(plane, dac), {**phases, **pose}) for plane, pose in poses]
            deadline = time.monotonic() + seconds
            for checkpoint_name in (name, *following):
                options = variants.get(checkpoint_name)
                expected = options[0][0] if options else reference_rgb(frames[checkpoint_name])
                more = tuple(image for image, _ in options[1:]) if options else ()
                match = wait_for_wgc_frame(folder, expected, max(0.01, deadline - time.monotonic()),
                                           after_ms=after, additional=more)
                phases = None
                if match and options:
                    with Image.open(folder / match["file"]) as image:
                        actual = image.convert("RGB").tobytes()
                    expected, phases = next((image, info) for image, info in options if image.tobytes() == actual)
                captured.append((checkpoint_name, folder, record, after, match, expected, phases))
                if match:
                    after = match["arrival_tick_ms"] + 1

    def unit_menu(x, y):
        for key in ("DOWN", "DOWN", "ENTER"):
            controls.key(key, fast=True)
        seen("FDPS first field ready")
        send("ENTER", f"FDPS field movement ready at ({x},{y})")
        send("ENTER", "FDPS field unit menu ready choice=0")

    def play_pages(pages):
        for page in range(2, pages + 1):
            send("ENTER", "FDPS opening dialogue ", page, timeout=60 if page == 41 else 30)

    def first_village():
        unit_menu(16, 16)
        send("ENTER", "FDPS field target ready at (16,15)")
        send("ENTER", "FDPS opening dialogue ")
        play_pages(61)
        send("ENTER", "FDPS village VILLAGE.CEL selection=0")
        for option in (1, 2, 3):
            send("RIGHT", f"FDPS village selection={option}")

    def shops():
        assert len(frames) == 8
        first_village()
        for trade, number, cel, option in zip(original["transactions"], (0, 2), ("ITEM", "SECRET"), (3, 5), strict=True):
            shop, price = trade["shop"], trade["price"]
            checkpoint(f"{shop}-menu", key="ENTER", response=(f"FDPS {shop} shop {cel}.CEL selection=0",))
            controls.key("RIGHT", fast=True)
            checkpoint(f"{shop}-offers", key="ENTER", response=(f"FDPS shop stock group={number} offers=2",))
            recipient = f"FDPS shop offer item={trade['item']}"
            if number:
                checkpoint(f"{shop}-recipient", key="ENTER", response=(recipient,))
            else:
                send("ENTER", recipient)
            checkpoint(f"{shop}-confirmation", key="ENTER", response=(f"FDPS shop quote member=0 price={price}",))
            send("ENTER", f"FDPS shop bought item={trade['item']} member=0 price={price} funds={trade['funds'][1]}")
            seen(f"FDPS shop purchase finished group={number}")
            controls.key("ESC", fast=True)
            send("ESC", f"FDPS village VILLAGE.CEL selection={option}")
            if not number:
                for key, selection, count in (("RIGHT", 4, 1), ("DOWN", 0, 1), ("RIGHT", 1, 2)):
                    send(key, f"FDPS village selection={selection}", count)
                checkpoint("hidden-sign", key="A", response=("FDPS village selection=5",))
        output = log.read_text(encoding="utf-8")
        assert output.count("FDPS field shop trade source MISC.VFS/BASEWAV.VFS/INCOM.WAV") == 2
        report["transactions"] = original["transactions"]

    def village_services():
        assert len(frames) == 12
        sale, transfer, weapon = (original["transactions"][kind] for kind in ("sale", "transfer", "weapon"))
        first_village()
        send("ENTER", "FDPS item shop ITEM.CEL selection=0")
        for selection in (1, 2):
            send("RIGHT", f"FDPS shop command selection={selection}")
        checkpoint("sale-roster", key="ENTER", response=("FDPS shop sale roster",))
        checkpoint("sale-inventory-first", key="ENTER", response=(f"FDPS shop sale inventory member={sale['member']} slot=0",))
        checkpoint("sale-inventory-last", key="UP",
                   response=(f"FDPS shop sale inventory member={sale['member']} slot={sale['slot']}",))
        checkpoint("sale-quote", key="ENTER", response=(f"FDPS shop quote member={sale['member']} price={sale['price']}",))
        send("ENTER", f"FDPS shop sold item={sale['item']} member={sale['member']} price={sale['price']} funds={sale['funds'][1]}")
        seen("FDPS shop sale roster", 2)
        checkpoint("item-menu-after-sale", key="ESC", response=("FDPS shop returned selection=2",))
        send("RIGHT", "FDPS shop command selection=3")
        send("ENTER", "FDPS shop transfer roster")
        send("ENTER", f"FDPS shop transfer inventory member={transfer['member']} slot=0")
        checkpoint("transfer-inventory", key="UP",
                   response=(f"FDPS shop transfer inventory member={transfer['member']} slot={transfer['slot']}",))
        send("ENTER", f"FDPS shop transfer recipient={transfer['member']}")
        checkpoint("transfer-destination", key="RIGHT", response=(f"FDPS shop transfer recipient={transfer['recipient']}",))
        send("ENTER", f"FDPS shop transferred item={transfer['item']} from={transfer['member']} to={transfer['recipient']}")
        send("ESC", "FDPS shop returned selection=3")
        send("ESC", "FDPS village VILLAGE.CEL selection=3")
        send("RIGHT", "FDPS village selection=4")
        checkpoint("weapon-menu", key="ENTER", response=("FDPS weapon shop WEAPON.CEL selection=0",))
        send("RIGHT", "FDPS shop command selection=1", 2)
        checkpoint("weapon-offers", key="ENTER", response=("FDPS shop stock group=1 offers=4",))
        checkpoint("weapon-recipient", key="ENTER", response=(f"FDPS shop offer item={weapon['item']}",))
        checkpoint("weapon-trade-in", key="ENTER", response=(f"FDPS shop trade-in member={weapon['member']} item=2",))
        checkpoint("weapon-quote", key="ENTER", response=(f"FDPS shop quote member={weapon['member']} price={weapon['price']}",))
        output = send("ENTER", f"FDPS shop bought item={weapon['item']} member={weapon['member']} "
                               f"price={weapon['price']} funds={weapon['funds'][1]}")
        assert output.count("FDPS field shop inventory source MISC.VFS/BASEWAV.VFS/OPWIN1.WAV") == 4
        assert output.count("FDPS field shop trade source MISC.VFS/BASEWAV.VFS/INCOM.WAV") == 2
        assert "FDPS CD source CD1/03 " in output
        report["transactions"] = original["transactions"]

    def bad_ending():
        assert original["victory"]["script"] == "WIN26.DAT" and original["exit"] == 0
        unit_menu(11, 16)
        send("ENTER", "FDPS field target ready at (11,15)")
        checkpoint("win26-first-page", key="ENTER", response=("FDPS opening dialogue ",), timeout=45)
        pages = original["victory"]["pages"]
        play_pages(pages)
        for position, cast in enumerate(original["cast"]):
            slot = cast["slot"]
            label = f"win26-cast-{slot}"
            response = (f"FDPS cast caption slot={slot}\n",)
            if label in frames:
                checkpoint(label, key="ENTER" if not position else None, response=response, timeout=60)
            else:
                seen(*response, timeout=60)
        output = seen("FDPS bad ending WIN26.DAT completed", timeout=220)
        assert process.wait(timeout=15) == 0
        assert "GOODEND.DAT" not in output and "FDPS disc prompt" not in output
        assert [int(slot) for slot in re.findall(r"FDPS cast caption slot=(\d+)", output)] == [
            cast["slot"] for cast in original["cast"]]
        expected_audio = (cd2 / "END.AUD").resolve(strict=True)
        assert Path(re.findall(r"FDPS FMV audio source (.+)", output)[-1]).resolve(strict=True) == expected_audio
        assert output.count("FDPS CD source CD2/02 ") == 2
        report["victory"] = original["victory"]
        report["movie_audio"] = str(expected_audio)

    def player_spell():
        cast = original["cast"]
        assert (cast["caster"], cast["target"], cast["spell"]) == (0, 12, 0)
        unit_menu(11, 16)
        controls.key("LEFT", fast=True)
        ready = "FDPS field spells ready count=4 selected=0"
        target = "FDPS field spell target ready at (11,15)"
        checkpoint("player-spell-list", key="ENTER", response=(ready,))
        checkpoint("player-spell-target", key="ENTER", response=(target,))
        canceled = send("ESC", ready, 2)
        assert "FDPS field spell MP=" not in canceled
        send("ENTER", target, 2)
        output = send("ENTER", "FDPS field spell committed")
        assert output.count(f"FDPS field spell MP={cast['mp'][0]}->{cast['mp'][1]}") == 1
        # 命中点取各自运行的随机状态，定向逻辑用例另用相同状态逐字节核对。
        impacts = re.findall(r"FDPS field spell impact target=12 HP=(\d+)->(\d+) RNG=([\da-f]+)->([\da-f]+)",
                             output)
        assert len(impacts) == 1 and int(impacts[0][0]) == cast["hp"][0], impacts
        assert "FDPS field spell source MISC.VFS/ML00.SAF" in output
        seen("FDPS field attack committed")
        report["cast"] = {"mp": cast["mp"], "impact": impacts[0]}

    def church():
        expected = original["result"]
        unit_menu(16, 16)
        send("ENTER", "FDPS field target ready at (16,15)")
        send("ENTER", "FDPS opening dialogue ")
        play_pages(expected["pages"])
        checkpoint("revive", key="ENTER", response=(f"price={expected['revive_cost']} funds=0",))
        send("ENTER", "FDPS village VILLAGE.CEL selection=0")
        send("RIGHT", "FDPS village selection=1")
        send("RIGHT", "FDPS village selection=2")
        checkpoint("church-menu", key="ENTER", response=("FDPS church CHURCH.CEL selection=0",))
        send("RIGHT", "FDPS shop command selection=1")
        checkpoint("church-promotion-list", key="ENTER", response=("FDPS church promotion candidates=1",))
        checkpoint("church-promotion-quote", key="ENTER", response=("FDPS church promotion quote member=0",))
        output = send("ENTER", "FDPS church growth page=1", timeout=55)
        assert "FDPS church promotion SAF STAND000.SAF " in output
        from fdps_reference_church_services import check_growth_pages
        check_growth_pages(controls, recording, install, report, expected["icon"][0])
        send("ESC", "FDPS shop notice fragment=532")
        seen(f"FDPS church promoted member=0 icon={expected['icon'][1]} level=1")
        seen("FDPS church promotion candidates=0")
        send("ENTER", "FDPS shop commands restored selection=1")
        send("LEFT", "FDPS shop command selection=0")
        report["result"] = expected

    def good():
        result = original["result"]
        unit_menu(11, 16)
        send("ENTER", "FDPS field target ready at (11,15)")
        checkpoint("good-first-page", key="ENTER", response=("FDPS opening dialogue ",), timeout=45)
        pages = 1
        levels = 0
        pattern = r"FDPS (?:opening dialogue 0x|stage26 level actor=3 |revival member=|interlude SAVE\.CEL stage=27)"

        def next_result(after):
            deadline = time.monotonic() + 45
            while time.monotonic() < deadline:
                matches = list(re.finditer(pattern, log.read_text(encoding="utf-8")))
                if len(matches) > after:
                    return matches[after][0]
                if process.poll() is not None:
                    break
                time.sleep(.02)
            raise AssertionError(f"Missing next WINGA26 state after {after} results: {log}")

        while True:
            previous = pages + levels
            controls.key("ENTER", fast=True)
            marker = next_result(previous)
            if "revival" in marker or "SAVE.CEL" in marker:
                break
            if "level" in marker:
                levels += 1
            else:
                pages += 1
            assert pages <= result["pages"] and levels <= 10
        assert pages == result["pages"]
        if "good-revival" in frames:
            checkpoint("good-revival")
            send("ENTER", "FDPS interlude SAVE.CEL stage=27")
        started = time.time()
        output = send("ENTER", "FDPS interlude saved stage=27 slot=1")
        finished = time.time()
        saved = decode_save(save)
        vanilla = decode_save(recording / "manual.sav")
        assert saved[0x3b2b:0x3b35] == vanilla[0x3b2b:0x3b35]
        old_stamp, stamp = (struct.unpack_from("<4I", data, 0x3b1b) for data in (vanilla, saved))
        assert any(stamp == (local.tm_min, local.tm_hour, local.tm_mday, local.tm_mon)
                   for local in (time.localtime(60 * minute)
                                 for minute in range(int(started // 60), int(finished // 60) + 1)))
        dac, pixels = planes["good-save-written"]
        plane = manual_date_plane(pixels, original_entry, old_stamp, stamp)
        # sub_24650 @0x24650 shows the same selection while sub_15BE0 rotates DAC entries 8–15.
        channels = (0x14740, 0x14758, 0x14770)
        colors = [original_dac_run(executable, channels, phase, 8) for phase in range(16)]
        assert dac[24:48] in colors
        variants["good-save-written"] = [
            (indexed_frame(plane, dac[:24] + color + dac[48:]),
             {"highlight": phase, "original_time": old_stamp, "sdl_time": stamp})
            for phase, color in enumerate(colors)]
        checkpoint("good-save-written")
        starting = decode_save(fixture)
        growth = original_entry("FRILEVUP.DAT")
        seeds = {
            0: re.findall(r"FDPS field level ready actor=0 level=\d+ RNG=0x([\da-f]+)", output),
            3: re.findall(r"FDPS stage26 level actor=3 level=\d+ RNG=0x([\da-f]+)", output),
        }
        assert (len(seeds[0]), len(seeds[3])) == (1, 10), seeds
        for member in range(saved[0x3b2c]):
            offset = 0x312b + 80 * member
            a, b = (data[offset:offset+80] for data in (vanilla, saved))
            if member in seeds:
                start = 0x12a3 + 80 * member
                check_growth(starting[start:start+80], a, b, growth, [int(seed, 16) for seed in seeds[member]])
            else:
                assert a == b, member
        player = (recording / "GOOD-NEXT-FIELD-ACTORS.BIN").read_bytes()[:80]
        cursor = tuple(player[:2])
        assert cursor == (12, 17) and player[7] == saved[0x3132]
        original_hp, sdl_hp = struct.unpack_from("<H", player, 64)[0], struct.unpack_from("<H", saved, 0x316b)[0]
        assert original_hp == struct.unpack_from("<H", vanilla, 0x316b)[0] and max(original_hp, sdl_hp) < 10000
        dac, pixels = planes["good-next-field"]
        terrain, tile = map_tiles(install, 27)
        background = cel_frame(terrain, tile(*cursor))
        icons = (install / "ICON.CEL").read_bytes()
        number = original_entry("NUMBER.CEL")
        # sub_2DCF0 @0x2deaf 独立读取地形栏小像时钟，再绘制实际 HP。
        assert pixels in panel_planes(pixels, background, icons, player[2], (14, 155), number=number, hp=original_hp)
        options = variants["good-next-field"] = []
        for ground in range(10):
            colors, phases = terrain_palette(executable, dac, 27, 4 * ground)
            for pose, plane in enumerate(panel_planes(pixels, background, icons, player[2], (14, 155),
                                                      number=number, hp=sdl_hp)):
                options.append((indexed_frame(plane, colors), dict(phases, hud=pose, original_hp=original_hp, sdl_hp=sdl_hp)))
        pages = result["pages"] + 1
        checkpoint("good-next-opening", key="ESC", response=("FDPS opening dialogue ", pages), timeout=55)
        seen("FDPS chapter entry ICONANI.VFS/ICON27.DAT")
        for i in range(1, result["opening_pages"]):
            send("ENTER", "FDPS opening dialogue ", pages + i)
        # 原版样本在第 1 回合的空闲循环采集，两边都等战场提交后检查尺寸与画面。
        output = send("ENTER", "FDPS first field ready", 2, timeout=50)
        assert "FDPS opening battle stage=27 turn=1 actors=49" in output
        assert "FDPS CD source CD2/05 " in output
        checkpoint("good-next-field")
        report["result"] = dict(result, growth_seeds=seeds, original_hp=original_hp, sdl_hp=sdl_hp)

    def expanded_spell():
        cast = original["cast"]
        magic = cast["spell"]
        unit_menu(11, 16)
        controls.key("LEFT", fast=True)
        checkpoint("spell-list", key="ENTER", response=(f"FDPS field spells ready count=1 selected={magic}",))
        target = f"FDPS field spell target ready at (11,{16 if magic == 14 else 15})"
        checkpoint("spell-target", key="ENTER", response=(target,))
        checkpoint("spell-effect", key="ENTER", timeout=45, seconds=8, following=effects[1:])
        output = seen("FDPS field spell committed", timeout=45)
        result = dict(cast)
        if magic:
            match = re.search(rf"FDPS map spell resolve id={magic} RNG=0x([0-9a-f]+)", output)
            assert match, output
            seed = int(match[1], 16)
            hp = cast["hp"][1]
            if magic == 14:
                magic_table = next(data for name, data in iter_resources(install / "MISC.VFS", ".DAT")
                                   if name.upper() == "MISC.VFS/MAGICDAT.DAT")
                power = struct.unpack_from("<h", magic_table, 7 * magic)[0]

                def heal(state):
                    state = (1103515245 * state + 12345) & 0xffffffff
                    return cast["hp"][0] + 9 * power // 10 + power * ((state >> 16 & 0x7fff) % 100) // 1000

                # 此存档的最大 HP 高于两边的回复量。各自以结算前的原始随机状态复算。
                assert heal(cast["seed"]) == hp
                hp = heal(seed)
            expected = (f"FDPS map spell result id={magic} target={cast['target']} hp={hp} "
                        f"mp={cast['mp'][1]} status=0,0,{cast['status'][1]}")
            assert expected in output and f"MISC.VFS/EMG{magic:02}.SAF" in output
            asset = original_entry(f"EMG{magic:02}.SAF")
            timeline = list(section_records(asset, struct.unpack_from("<HII", asset, 12)))
            passes = [(int(frame), int(present)) for frame, present in re.findall(
                rf"FDPS map spell SAF id={magic} frame=(\d+) pass=(\d+) clock=", output)]
            assert passes == [(frame, present) for frame in range(len(timeline)) for present in (0, 1)], passes
            audio = [int(frame) for frame in re.findall(rf"FDPS field SFX MISC\.VFS/EMG{magic:02}\.SAF frame=(\d+)", output)]
            assert audio == [frame for frame, row in enumerate(timeline) if struct.unpack_from("<h", row)[0] >= 0]
            result.update(sdl_seed=seed, sdl_hp=hp, audio_frames=audio)
        else:
            assert f"FDPS field spell MP={cast['mp'][0]}->{cast['mp'][1]}" in output
            assert "FDPS field spell source MISC.VFS/ML00.SAF" in output
        seen("FDPS field attack committed")
        report["cast"] = result

    finished = False
    try:
        args = [str(app), "--config", str(config)]
        if disc == cd2:
            args.extend(("--insert-disc", "2"))
        with running(args, work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            seen(f"FDPS CD source CD{2 if disc == cd2 else 1}/02 ")
            {"shops": shops, "village-services": village_services, "church": church, "stage26-good": good,
             "bad-ending": bad_ending, "player-spell": player_spell}.get(case, expanded_spell)()
        verify(sources)
        if case != "stage26-good":
            assert save.read_bytes() == initial
        assert {name for name, *_ in captured} == set(frames)
        finished = True
    finally:
        try:
            if finished:
                for name, folder, record, after, match, expected, phases in captured:
                    paths = [folder / match["file"]] if match else [
                        folder / row["file"] for row in record["frames"] if row["arrival_tick_ms"] >= after]
                    compare_checkpoint(name, frames[name], expected, work / f"{name}.png", paths, report)
                    if phases:
                        report["checkpoints"][-1]["phase"] = phases
        finally:
            for name, record in report["series"].items():
                folder = work / f"{name}-series"
                if folder.is_dir():
                    assert folder.resolve(strict=True).parent == work
                    for path in folder.glob("frame*.png"):
                        path.unlink()
            if save.is_file() and save.read_bytes() == initial:
                save.unlink()
            failed = [row["name"] for row in report["checkpoints"] if row["different_pixels"]]
            report["passed"] = finished and not failed
            (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
            print(f"{case}: {len(captured) - len(failed)}/{len(frames)} exact WGC checkpoints. {work}", flush=True)
    assert not failed, failed


if __name__ == "__main__":
    owned_job_required()
    assert sys.argv[1] in ("shops", "village-services", "bad-ending", "player-spell", "church", "stage26-good",
                           "spell-heal", "spell-status", "spell-off")
    run(sys.argv[1], *(Path(arg).resolve() for arg in sys.argv[2:]))
