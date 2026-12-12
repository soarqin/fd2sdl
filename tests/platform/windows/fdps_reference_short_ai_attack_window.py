"""Compare the original map strike and counter with battle animation disabled."""

from hashlib import sha256
import json
from pathlib import Path
import re
from struct import unpack_from
import sys
import tempfile

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps_reference_cel import cel_frame, rle_frame
from fdps_reference_stage1_window import played_tracks, resumed_battle
from fdps_reference_stage17_window import saf_sample_frames
from fdps_window_support import capture_series, reference_entries
from original_resources import verify


EFFECT = "MISC.VFS/BASEANI.VFS/EASYANI.SAF"
CASE = "field-ai-short-physical"
ACTOR, TARGET = 4, 0
PLAYER_HP = (60, 170)
ENEMY_HP = (128, 108)
MAX_HP = 600


def attack_art(install):
    archive = install / "MISC.VFS"
    dac = dict(iter_resources(archive, ".PAL"))["MISC.VFS/FDE.PAL"]
    rgb = [tuple((c << 2) | (c >> 4) for c in dac[offset:offset+3]) for offset in range(0, len(dac), 3)]
    saf = dict(iter_resources(archive, ".SAF"))[EFFECT]
    assert saf[:5] == b"SAF\x06\0"
    tile_width, tile_height = unpack_from("<HH", saf, 7)
    sections = [unpack_from("<HII", saf, 12 + 10*i) for i in range(3)]

    def record(section, index):
        count, table, size = sections[section]
        assert 0 <= index < count
        first = unpack_from("<I", saf, table + 4*index)[0]
        last = unpack_from("<I", saf, table + 4*(index+1))[0] if index+1 < count else table+size
        return first, last

    art = []
    for index in range(sections[0][0]):
        start, _ = record(0, index)
        layers = unpack_from("<H", saf, start + 8)[0]
        assert layers in (0, 1)
        art.append([])
        if not layers:
            continue
        grid, dx, dy, mode = unpack_from("<HhhB", saf, start + 10)
        assert mode == 0
        grid, _ = record(1, grid)
        columns, rows = unpack_from("<HH", saf, grid)
        for row in range(rows):
            for column in range(columns):
                tile = unpack_from("<h", saf, grid + 4 + 2*(row*columns+column))[0]
                if tile < 0:
                    continue
                first, last = record(2, tile)
                frame = rle_frame(saf, first, last, tile_width, tile_height)
                art[-1].extend((dx+column*tile_width+x, dy+row*tile_height+y, rgb[color])
                               for y in range(tile_height) for x in range(tile_width)
                               if (color := frame.getpixel((x, y))) > 0)

    cells = dict(iter_resources(archive, ".CEL"))
    empty, friendly, enemy = (cel_frame(cells["MISC.VFS/EASYBAR.CEL"], i) for i in range(3))
    assert all(bar.size == (43, 6) for bar in (empty, friendly, enemy))
    bars = []
    for full, (left, top) in ((friendly, PLAYER_HP), (enemy, ENEMY_HP)):
        bars.append([[(left+x, top+y, rgb[color]) for y in range(6) for x in range(43)
                      if (color := (empty if 2+width <= x < 41 else full).getpixel((x, y))) > 0]
                     for width in range(42)])
    cursor = cel_frame(cells["MISC.VFS/CUSOR.CEL"], 0)
    # Fix the checked segment at the bottom of the defender's tile, below the
    # two unit sprites and the SAF's opaque pixels at the required poses.
    focus = [(100+x, 171, rgb[cursor.getpixel((x, 23))]) for x in range(10, 21)]
    return art, bars, focus, list(saf_sample_frames(saf))


def observe_frames(files, art, bars, focus):
    # sub_1EF40 projects from scratch (24,24) to VGA (4,4). Raw SAF
    # coordinates omit the extra 24 pixels used by the bar compositor.
    origins = ((76, 118), (76, 94))
    effects = [[[(left+x, top+y, color) for x, y, color in pixels
                 if 4 <= left+x < 316 and 4 <= top+y < 196] for pixels in art] for left, top in origins]
    observed = {"strike": {}, "counter": {}, "player_hp": {}, "enemy_hp": {}, "hashes": {},
                "focus": {"strike": {}, "counter": {}}}
    for path in sorted(files):
        with Image.open(path) as original:
            assert original.size == (640, 400), path
            image = original.convert("RGB")
        pixels = image.resize((320, 200), Image.Resampling.NEAREST).load()
        visible = False
        focused = all(pixels[x, y] == color for x, y, color in focus)
        for label, frames in zip(("strike", "counter"), effects, strict=True):
            for index, expected in enumerate(frames):
                if expected and all(pixels[x, y] == color for x, y, color in expected):
                    observed[label].setdefault(index, []).append(path.name)
                    if focused:
                        observed["focus"][label].setdefault(index, []).append(path.name)
                    visible = True
        for label, widths in zip(("player_hp", "enemy_hp"), bars, strict=True):
            for width, expected in enumerate(widths):
                if all(pixels[x, y] == color for x, y, color in expected):
                    observed[label].setdefault(width, []).append(path.name)
                    visible = True
        if visible:
            observed["hashes"][sha256(image.tobytes()).hexdigest()] = path.name
    return observed


def check_visual(observed, matching_poses, player_drains=True, enemy_drains=True):
    for phase in ("strike", "counter"):
        assert matching_poses[phase] <= observed[phase].keys(), (phase, observed[phase])
        assert matching_poses[phase] <= observed["focus"][phase].keys(), (phase, observed["focus"][phase])
    first = min(observed["strike"][frame][0] for frame in matching_poses["strike"])
    counter = min(observed["counter"][frame][0] for frame in matching_poses["counter"])
    player = observed["player_hp"]
    enemy = observed["enemy_hp"]
    assert first < counter
    if player_drains:
        assert any(first < file < counter for width in player if width < 39 for file in player[width]), player
    if enemy_drains:
        assert any(counter < file for width in enemy if width < 39 for file in enemy[width]), enemy


def bar_width(hp):
    return (41 * hp + MAX_HP - 1) // MAX_HP


def run(app, driver, artifacts, install, cd1, cd2, recording):
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts/runs").resolve(strict=True))
    assert all(not artifacts.is_relative_to(path) for path in (install, cd1, cd2, recording))
    native = json.loads((recording / "report.json").read_bytes())
    assert native["case"] == CASE and native["passed"]
    assert native["captures"]["round"]["summary"]["backend"] == "WGC-HWND-session"
    state = native["states"]
    assert (state["battle_animation"], state["attacker"], state["defender"]) == (0, ACTOR, TARGET)
    assert state["before"]["camera"] == state["after"]["camera"] == [7, 11]
    fixture = recording / "fixture.sav"
    source = decode_save(fixture)
    assert source[0x30c3:0x30c6] == bytes((1, 9, 6)) and not source[0x30d1]
    native_frames = [recording / name for name in state["frames"].values()]
    inputs = reference_entries(recording, [recording / name for name in
                               ("report.json", "fixture.sav", "round2.SAV", "dosbox.log")] + native_frames)
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs.append((install / "MISC.VFS", identity["installation"]["MISC.VFS"]))
    verify(inputs)
    art, bars, focus, samples = attack_art(install)
    original = observe_frames(native_frames, art, bars, focus)
    # These four consecutive poses include both types of embedded sample.
    poses = {side: {3, 4, 5, 6} for side in ("strike", "counter")}
    check_visual(original, poses)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=CASE+"-", dir=artifacts)).resolve(strict=True)
    report = {"passed": False, "keys": [], "processes": [], "capture": {}, "app": fact(app),
              "driver": fact(driver), "original": original}
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report, trace=True) as (
                controls, press, wait_for, log, save):
            press("ENTER", "FDPS field system menu ready")
            press("DOWN", "FDPS field menu choice=3")
            press("ENTER", "FDPS field question fragment=493")
            with capture_series(controls, "round", report["capture"], size=(640, 400), interval_ms=9,
                                max_ms=26000, frame_limit=1100) as folder:
                press("ENTER", "FDPS field round begins turn=1")
                assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(report["capture"]["ready"]["hwnd"], 16)
                wait_for("FDPS field round ready turn=2 cursor=(11,17) camera=(168,264)", timeout=20)
            press(state["save_key"], "FDPS field cursor (11,18)")
            press("ENTER", "FDPS field system menu ready")
            press("ENTER", "FDPS field save menu ready choice=0")
            press("LEFT", "FDPS field menu choice=1")
            press("ENTER", "FDPS field question fragment=499")
            press("ENTER", "FDPS field active save written")

            output = log.read_text(encoding="utf-8")
            assert "FDPS field attack source FIGACT.VFS/" not in output
            result, = re.findall(r"FDPS field attack actor=4 target=0 HP=600/600->(\d+)/(\d+) "
                                 r"exp=\d+ strikes=(\d+) counter=(\d+)", output)
            enemy_hp, player_hp, strikes, counters = map(int, result)
            assert 0 < enemy_hp <= MAX_HP and 0 < player_hp <= MAX_HP
            assert strikes in (1, 2) and counters in (1, 2)
            poses_shown = [(int(side), int(frame)) for side, frame in
                           re.findall(r"FDPS short attack SAF side=(\d+) frame=(\d+)", output)]
            assert poses_shown == ([(0, frame) for frame in range(len(art))] * strikes +
                                   [(1, frame) for frame in range(len(art))] * counters), poses_shown
            for side, hp in ((0, player_hp), (1, enemy_hp)):
                widths = list(map(int, re.findall(rf"FDPS short attack HP side={side} width=(\d+)", output)))
                assert widths and widths[0] == 41 and widths[-1] == bar_width(hp), widths
                assert all(0 <= a-b <= 1 for a, b in zip(widths, widths[1:])), widths
            expected = [int(frame) for frame, _ in samples] * (strikes+counters)
            sounds = [int(frame) for frame in re.findall(r"FDPS field SFX "+re.escape(EFFECT)+r" frame=(\d+)", output)]
            assert sounds == expected, (sounds, expected)
            save_payload = decode_save(save)
            assert save_payload[0x30c3:0x30c6] == bytes((2, 9, 6))
            for slot, hp in ((ACTOR, enemy_hp), (TARGET, player_hp)):
                base = 0x12a3 + slot*80
                assert save_payload[base:base+2] == source[base:base+2] and not save_payload[base+5] & 1
                assert unpack_from("<H", save_payload, base+64)[0] == hp
            tracks = played_tracks(output, cd1, cd2, 1)
            reference_tracks = list(map(int, re.findall(r"CDROM: Playing track # (\d+)",
                                                        (recording / "dosbox.log").read_text(errors="replace"))))
            assert tracks == reference_tracks, (tracks, reference_tracks)
            report.update(sounds=sounds, hp_enemy_player=[enemy_hp, player_hp], save=fact(save), cd_tracks=tracks)

        candidate = observe_frames(folder.glob("frame*.png"), art, bars, focus)
        report["candidate"] = candidate
        common = original["hashes"].keys() & candidate["hashes"].keys()
        report["whole_frame_matches"] = {key: (original["hashes"][key], candidate["hashes"][key])
                                         for key in sorted(common)}
        check_visual(candidate, poses, bar_width(player_hp) < 39, bar_width(enemy_hp) < 39)
        verify(inputs)
        report["passed"] = True
        kept = set(candidate["hashes"].values())
        for path in folder.glob("frame*.png"):
            if path.name not in kept and path.resolve(strict=True).parent == folder:
                path.unlink()
        print(f"{CASE}: both map strikes, HP bars and defender cursor match the original art, "
              f"{len(common)} whole frames matched.")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve(strict=index != 2) for index, arg in enumerate(sys.argv[1:])))
