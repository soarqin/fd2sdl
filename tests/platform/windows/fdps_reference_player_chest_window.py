"""核对普通开箱的确认、领取和拒绝画面。"""

import ctypes
from hashlib import sha256
import json
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps_record_dialogue_pages import captured_frames, text_mask
from fdps_record_player_chest import (
    ANSWERS, END_TURN_CELL, LEADER_START, LEADER_WAIT, MOVER_START, REPLY, SAVE_CELL, check_saved, cursor_steps,
)
from fdps_record_stage1_victory import first_turn_hud
from fdps_reference_stage1_window import resumed_battle
from fdps_window_support import capture_series, match_recorded_frame, reference_entries


def inactive_choice_marker(frame, direction):
    # 只用未选中按钮的固定像素标记选择状态，允许选中按钮各帧按原节奏闪动。
    box = (516, 208, 556, 250) if direction == "LEFT" else (462, 208, 500, 250)
    return box, frame.crop(box).tobytes()


def original_frames(reference, fixture, install):
    receipt = reference / "report.json"
    original = json.loads(receipt.read_bytes())
    assert original["passed"] and original["fixture"]["sha256"] == fact(fixture)["sha256"]
    sources = original["sources"]
    assert any(Path(row["path"]).name.upper() == "FDPS.EXE" and
               row["sha256"] == fact(install / "FDPS.EXE")["sha256"] for row in sources)
    paths = [reference / original["states"][name] for name in ("wait-result", "result")]
    records = [receipt, *paths]
    if "chest_save" in original:
        records.extend(reference / name for name in original["states"].values())
        records.append(reference / "round2.SAV")
    entries = reference_entries(reference, dict.fromkeys(records)) + reference_entries(fixture.parent, [fixture])
    for path, info in entries:
        assert sha256(path.read_bytes()).hexdigest() == info["sha256"], path
    return original, paths


def read_frame(path):
    with Image.open(path) as image:
        assert image.size == (640, 400)
        return image.convert("RGB")


def answer_at_palette(controls, directory, reference, after, refused, *, key="ENTER", selected=None):
    # sub_17990 推进地形色带，答复页的 sub_203D0 沿用最后一次选项绘制的 DAC。
    # 只用右上方宝石选择投递时机，提问和答复仍要求完整窗口逐像素相同。
    gem = (504, 30, 526, 44)
    target = reference.crop(gem).tobytes()
    ticks = ctypes.windll.kernel32.GetTickCount64
    ticks.restype = ctypes.c_ulonglong
    previous = None
    with (directory / "frames.jsonl").open("rb") as index, controls.pulse_session():
        for row, frame, _ in captured_frames(directory, index, after, time.monotonic() + 10):
            color = frame.crop(gem).tobytes()
            correct_selection = selected is None or frame.crop(selected[0]).tobytes() == selected[1]
            if (correct_selection and previous is not None and color != previous and color == target
                    and ticks() - row["arrival_tick_ms"] < 80):
                controls.key(key, pulse_ms=25)
                delivered = controls.trace[-1]["delivery"]
                assert int(delivered["hwnd"], 16) == int(row["hwnd"], 16)
                return {"frame": row, "refused": refused, "delivery": delivered,
                        "selection_sample": selected[0] if selected is not None else None}
            previous = color
    raise AssertionError(("No fresh matching choice palette", directory, refused))


def match_via_wgc(folder, checkpoint, after, predicate, work, report, native=None):
    with (folder / "frames.jsonl").open("rb") as index:
        for row, frame, logical in captured_frames(folder, index, after, time.monotonic() + 9):
            if predicate(frame, logical):
                name = checkpoint + ".png"
                shutil.copyfile(folder / row["file"], work / name)
                report["comparisons"][checkpoint] = {"candidate": name, "native": native, "frame": row}
                return
    raise AssertionError((checkpoint, folder))


def verify_after_choice(controls, press, wait, log, save, fixture, native, reference, install, work, report):
    answer = native["answer"]
    assert check_saved(fixture, reference / "round2.SAV", answer) == native["chest_save"]
    for key, (x, y) in cursor_steps(SAVE_CELL, LEADER_START):
        press(key, f"field cursor ({x},{y})")
    press("ENTER", f"field movement ready at ({LEADER_START[0]},{LEADER_START[1]})")
    for key, (x, y) in cursor_steps(LEADER_START, LEADER_WAIT):
        press(key, f"field cursor ({x},{y})")
    press("ENTER", "field unit menu ready")
    press("DOWN", "field menu choice=3")
    ambush_start = log.stat().st_size
    capture = report["ambush_capture"] = {}
    palette = dict(iter_resources(install / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    ink = tuple((color << 2) | (color >> 4) for color in palette[3 * 208:3 * 209])
    with capture_series(controls, "ambush", capture, size=(640, 400),
                        interval_ms=25, max_ms=45000, frame_limit=1600) as ambush:
        tick = press("ENTER", "field wait committed at (24,19) turn=1")
        page_start = ambush_start
        for page in range(1, 4):
            wait("FDPS opening dialogue 0x0 ", page_start, 9)
            name = f"ambush-page-{page}"
            source = native["states"][name]
            frame = read_frame(reference / source).resize((320, 200), Image.Resampling.NEAREST)
            expected = text_mask(frame, ink)
            assert any(expected)
            match_via_wgc(ambush, name, tick, lambda _, logical: text_mask(logical, ink) == expected,
                          work, report, source)
            page_start = log.stat().st_size
            controls.key("ENTER", fast=True)
            delivery = controls.trace[-1]["delivery"]
            assert int(delivery["hwnd"], 16) == int(capture["ready"]["hwnd"], 16)
            tick = delivery["down_tick_ms"]
        wait("field event reinforcement group=1 actors=10", page_start, 9)
        returned = native["post_retreat"]
        assert returned["turn"] == 1 and returned["actors"] == 10
        x, y = returned["cursor"]
        marker = f"FDPS field player arrival ready cursor=({x},{y})"
        wait(marker, page_start, 9)
        receipt = re.search(re.escape(marker) + r" camera=\((-?\d+),(-?\d+)\)",
                            log.read_bytes()[page_start:].decode("utf-8"))
        assert receipt is not None
        camera = list(map(int, receipt.groups()))
        assert camera == [tile * 24 for tile in returned["camera"]], (camera, returned)
        report["post_retreat"] = {"cursor": [x, y], "camera_px": camera,
                                  "native_camera_tiles": returned["camera"]}
        for key, (x, y) in cursor_steps(returned["cursor"], END_TURN_CELL):
            press(key, f"field cursor ({x},{y})")
    assert ambush.resolve(strict=True).parent == work
    shutil.rmtree(ambush)
    capture["frames"] = len(capture["frames"])
    assert log.read_bytes()[ambush_start:].count(b"FDPS opening dialogue 0x0 ") == 3
    report["ambush_pages"] = 3
    for key, marker in (("ENTER", "field system menu ready"), ("DOWN", "field menu choice=3"),
                        ("ENTER", "field question fragment=493")):
        press(key, marker)
    offset = log.stat().st_size
    press("ENTER", "field round begins turn=1")
    wait("field round ready turn=2 ", offset, 55)
    assert b"field event reinforcement group=1" not in log.read_bytes()[offset:]
    round_ready = re.search(r"field round ready turn=2 cursor=\((\d+),(\d+)\)",
                            log.read_bytes()[offset:].decode("utf-8"))
    assert round_ready is not None
    for key, (x, y) in cursor_steps(tuple(map(int, round_ready.groups())), SAVE_CELL):
        press(key, f"field cursor ({x},{y})")
    for key, marker in (("ENTER", "field system menu ready"), ("ENTER", "field save menu ready"),
                        ("LEFT", "field menu choice=1"), ("ENTER", "field question fragment=499")):
        press(key, marker)
    saved_start = log.stat().st_size
    press("ENTER", "field active save written")
    wait("FDPS first field ready", saved_start)
    report["chest_save"] = check_saved(fixture, save, answer)
    assert report["chest_save"] == native["chest_save"]
    shutil.copyfile(save, work / "round2.SAV")
    saved = fact(save)
    press("RIGHT", "field cursor (9,15)")
    for key, marker in (("ENTER", "field system menu ready"), ("ENTER", "field save menu ready"),
                        ("RIGHT", "field menu choice=2"), ("ENTER", "field question fragment=517")):
        press(key, marker)
    capture = report["reload_capture"] = {}
    with capture_series(controls, "reload", capture, size=(640, 400),
                        interval_ms=25, max_ms=43000, frame_limit=1600) as folder:
        def match_reply(name, tick, original):
            pixels = original.crop(REPLY).tobytes()
            match_via_wgc(folder, name, tick, lambda frame, _: frame.crop(REPLY).tobytes() == pixels,
                          work, report, native["states"][name])

        tick = press("ENTER", "FDPS first field ready")
        match_via_wgc(folder, "reloaded", tick, lambda _, frame: first_turn_hud(frame, False),
                      work, report, native["states"]["reloaded-field"])
        press("LEFT", "field cursor (7,15)")
        press("ENTER", "field movement ready at (7,15)")
        press("ENTER", "field unit menu ready")
        press("DOWN", "field menu choice=3")
        offset = log.stat().st_size
        if answer == "yes":
            tick = press("ENTER", "field wait committed at (7,15) turn=2")
            match_via_wgc(folder, "already-open", tick, lambda _, frame: first_turn_hud(frame, True),
                          work, report, native["states"]["already-open"])
            assert b"opening choice fragment=522" not in log.read_bytes()[offset:]
        else:
            tick = press("ENTER", "opening choice fragment=522")
            match_reply("reopened", tick, read_frame(reference / native["states"]["reopened"]))
            controls.key("LEFT", fast=True)
            result = read_frame(reference / native["states"]["reopen-result"])
            start = log.stat().st_size
            controls.key("ENTER", pulse_ms=25)
            delivery = controls.trace[-1]["delivery"]
            wait("FDPS opening choice refused=0", start, 8)
            wait("field chest dialogue fragment=525", start, 8)
            match_reply("reopen-result", delivery["down_tick_ms"], result)
            press("ENTER", "field chest finished actor=2 flags=0x80")
            assert b"FDPS field chest awarded index=4 value=198 funds=0" in log.read_bytes()[offset:]
    assert fact(save) == saved
    capture["frames"] = len(capture["frames"])
    assert folder.resolve(strict=True).parent == work
    shutil.rmtree(folder)


def run(app, driver, output, install, cd1, cd2, fixture, reference):
    native, paths = original_frames(reference, fixture, install)
    answer = native["answer"]
    has_save = "chest_save" in native
    assert answer in (ANSWERS if has_save else ("yes", "no"))
    refused = answer != "yes"
    fragment = 524 if refused else 525
    assert all(not output.is_relative_to(path.resolve()) for path in (install, cd1, cd2, ROOT / "original_game"))
    output.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f"chest-{answer}-", dir=output)).resolve(strict=True)
    print(work, flush=True)
    report = {"passed": False, "answer": answer, "game": fact(app), "fixture": fact(fixture),
              "keys": [], "processes": [], "capture": {}, "comparisons": {}, "native_reference": str(reference)}
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report, trace=True) as (controls, press, wait, log, save):
            for x, y in (LEADER_START, (24, 18), MOVER_START):
                press("Z", f"field next unit cursor ({x},{y})")
            press("ENTER", "field movement ready at (7,10)")
            for y in range(11, 16):
                press("DOWN", f"field cursor (7,{y})")
            press("ENTER", "field unit menu ready")
            press("DOWN", "field menu choice=3")
            with capture_series(controls, "chest", report["capture"], size=(640, 400),
                                interval_ms=16, max_ms=35000, frame_limit=1800) as series:
                tick = press("ENTER", "opening choice fragment=522")
                source = paths[0]
                prompt_digest = sha256(read_frame(source).tobytes()).hexdigest()
                prompt = match_recorded_frame(series, tick, {prompt_digest: source.name}, reference)
                report["comparisons"]["prompt"] = prompt
                shutil.copyfile(series / prompt["candidate"], work / "prompt.png")
                direction, key = ANSWERS[answer]
                controls.key(direction, fast=True)
                offset = log.stat().st_size
                source = paths[1]
                result = read_frame(source)
                selected = None
                if has_save:
                    selected = inactive_choice_marker(read_frame(reference / native["states"]["selected"]), direction)
                response = answer_at_palette(controls, series, result, controls.trace[-1]["delivery"]["down_tick_ms"],
                                             refused, key=key, selected=selected)
                report["phase_input"] = response
                if has_save:
                    shutil.copyfile(series / response["frame"]["file"], work / "selected.png")
                    wait(f"FDPS opening choice refused={int(refused)}", offset, 8)
                wait(f"field chest dialogue fragment={fragment}", offset, 8)
                found = match_recorded_frame(series, response["delivery"]["down_tick_ms"],
                                             {sha256(result.tobytes()).hexdigest(): source.name}, reference)
                report["comparisons"]["result"] = found
                shutil.copyfile(series / found["candidate"], work / "result.png")
                press("ENTER", "field chest finished actor=2 flags=0x80")
                press("RIGHT", "field cursor (8,15)")
            text = log.read_text(encoding="utf-8")
            assert ("FDPS field chest awarded index=4 value=198 funds=0" in text) == (not refused)
            cue = "FDPS field chest source MISC.VFS/BASEWAV.VFS/CHESS.WAV"
            confirmation = text.split("opening choice fragment=522", 1)[1]
            assert (cue in confirmation) == (not refused)
            if not refused:
                assert confirmation.index(cue) < confirmation.index("FDPS dialogue close map_end_ns=")
            assert save.read_bytes() == fixture.read_bytes()
            if has_save:
                verify_after_choice(controls, press, wait, log, save, fixture, native, reference, install, work, report)
        assert all(process["cleaned"] and not process["forced_cleanup"] for process in report["processes"])
        report["capture"]["frames"] = len(report["capture"]["frames"])
        assert series.resolve(strict=True).parent == work
        shutil.rmtree(series)
        save.unlink()
        report["passed"] = True
        lifecycle = ", next-turn save and reload" if has_save else ""
        print(f"PASS: {answer}, two full 640x400 frames, chest state and sound{lifecycle}", flush=True)
    finally:
        assert fact(fixture)["sha256"] == report["fixture"]["sha256"]
        (work / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
