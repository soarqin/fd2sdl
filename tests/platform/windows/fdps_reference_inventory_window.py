"""第 27 关战场装备、丢弃与转交，核对原版实窗和活动单位表。"""
import json
from pathlib import Path
import re
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_reference_stage1_window import resumed_battle
from fdps_reference_stage17_window import compare_frames
from fdps_window_support import capture_series, reference_entries
from original_resources import ASSET_SUFFIXES, verify


def terrain_sample(path):
    # 第 27 关 (12,18) 的清单右侧保留了地图，窗口打开后该色带停止推进。
    with Image.open(path) as frame:
        assert frame.size == (640, 400)
        return frame.convert("RGB").crop((612, 258, 626, 280)).tobytes()


def run(app, driver, artifacts, install, cd1, cd2, fixture, recording):
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts/runs").resolve())
    assert not any(artifacts.is_relative_to(p) for p in (install, cd1, cd2, fixture.parent, recording))
    original = json.loads((recording / "report.json").read_bytes())
    assert original["passed"] and original["case"] in ("field-discard", "field-equip", "field-give")
    command = original["case"].removeprefix("field-")
    equipment = command == "equip"
    transfer = command == "give"
    assert original["fixture"]["sha256"] == fact(fixture)["sha256"]
    assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in original["captures"].values())
    openings = {"equip": ("inventory",), "discard": ("inventory", "cancelled", "discarded"),
                "give": ("inventory", "recipient", "cancelled", "recipient-again", "exchanged", "given")}[command]
    actions = (("selected", "DOWN", "inventory selected slot=1 id=11"),
               ("equipped", "ENTER", "equipment slot=1 id=11 equipped=1"),
               ("reselected", "ENTER", "equipment slot=1 id=11 equipped=1"),
               ("ineligible", "DOWN", "inventory selected slot=2 id=194"),
               ("rejected", "ENTER", "equipment slot=2 id=194 equipped=0")) if equipment else ()
    phases = {name: group for name, group in original["states"].items() if name != "field"}
    selections = {"recipient-selected"} if transfer else {name for name, _, _ in actions}
    assert set(phases) == {*openings, *selections}
    files = ["report.json", "dosbox.conf", "dosbox.log", "AFTER-ACTORS.BIN", *(f for group in original["states"].values() for f in group.values())]
    inputs = reference_entries(recording, [recording / f for f in files])
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs += [(install / n, e) for n, e in identity["installation"].items() if Path(n).suffix.upper() in ASSET_SUFFIXES or n == "FDPS.EXE"]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1, cd2), 1)]
    inputs += [(p, fact(p)) for p in (fixture, app, driver)]
    verify(inputs)
    field_colors = {terrain_sample(recording / f) for f in original["states"]["field"].values()}
    assert len(field_colors) == 10
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=command + "-", dir=artifacts)).resolve(strict=True)
    report = {"passed": False, "processes": [], "keys": [], "matches": {}, "missing": [], "captures": {}, "terrain_samples": {},
              "sources": [dict(path=str(path), sha256=e["sha256"]) for path, e in inputs]}
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report) as (controls, press, wait_for, log, save):
            def panel(label, key, response):
                cap = report["captures"][label] = {}
                with capture_series(controls, label, cap, size=(640, 400), interval_ms=30, max_ms=10000, frame_limit=330) as folder:
                    press(key, "FDPS field " + response)
                    delivery = controls.trace[-1]["delivery"]
                    assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                    time.sleep(1.4)
                assert cap["summary"]["backend"] == "WGC-HWND-session"
                return folder, cap["frames"], delivery["up_tick_ms"]

            for key, response in (("RIGHT", "cursor (11,18)"), ("RIGHT", "cursor (12,18)"), ("ENTER", "movement ready at"),
                                  ("ENTER", "unit menu ready"), ("RIGHT", "menu choice=2"), ("ENTER", "item menu ready")):
                press(key, "FDPS field " + response)
            def select(name, key, response, *, label=None, result=report):
                folder, frames, tick = panel(label or name, key, response)
                compare_frames(folder, frames, {name: [(tick, frames[-1]["arrival_tick_ms"] + 1)]}, phases, recording, result)

            def open_panel(name, selection=None):
                native_colors = {terrain_sample(recording / f) for f in phases[name].values()}
                assert native_colors <= field_colors
                samples = report["terrain_samples"][name] = []
                for attempt in range(60):
                    key, direction = {"equip": ("RIGHT", 2), "give": ("LEFT", 1), "discard": ("DOWN", 3)}[command]
                    press(key, f"FDPS field menu choice={direction}")
                    if name.startswith("recipient"):
                        press("ENTER", "FDPS field inventory ready slot=0")
                        press("ENTER", "FDPS field item target ready at (12,17)")
                    folder, frames, tick = panel(f"{name}-{attempt}", "ENTER", "inventory ready slot=0")
                    last = frames[-1]
                    color = terrain_sample(folder / last["file"])
                    assert color in field_colors, (folder, "terrain absent from the original field")
                    samples.append({"series": folder.name, "frame": last["file"], "native_phase": color in native_colors})
                    if color in native_colors:
                        trial = {"matches": {}, "missing": []}
                        compare_frames(folder, frames, {name: [(tick, last["arrival_tick_ms"] + 1)]}, phases, recording, trial)
                        if not trial["missing"] and selection:
                            select(*selection, label=f"{selection[0]}-{attempt}", result=trial)
                        samples[-1]["matched"] = list(trial["matches"])
                        if not trial["missing"]:
                            report["matches"].update(trial["matches"])
                            return
                    # 地形在清单内冻结，栏外单位、小像和选中色的时钟独立。经实际取消、重开对齐整帧。
                    press("ESC", "FDPS field item menu ready")
                    if attempt % 3 == 2:
                        press("ESC", "FDPS field unit menu ready")
                        time.sleep(.041 * (attempt % 16))
                        press("RIGHT", "FDPS field menu choice=2")
                        press("ENTER", "FDPS field item menu ready")
                raise AssertionError((name, "original inventory frame was not reached", work))

            # 选中第二格还没有换装，可以取消后重新进清单，对齐小像和选中色的组合。
            open_panel("inventory", actions[0] if equipment else None)
            if transfer:
                press("ENTER", "FDPS field item target ready at (12,17)")
                press("ESC", "FDPS field item menu ready")
                open_panel("recipient")
                press("ESC", "FDPS field item menu ready")
                open_panel("cancelled")
                press("ESC", "FDPS field item menu ready")
                open_panel("recipient-again", ("recipient-selected", "DOWN", "inventory selected slot=1 id=137"))
                offset = log.stat().st_size
                press("ENTER", "FDPS field transfer exchanged slot=1")
                wait_for("FDPS field item menu ready", offset)
                open_panel("exchanged")
                offset = log.stat().st_size
                for key, response in (("ENTER", "item target ready at (12,17)"), ("LEFT", "target cursor (11,17)"),
                                      ("DOWN", "target cursor (11,18)"), ("ENTER", "transfer given to (11,18)")):
                    press(key, "FDPS field " + response)
                wait_for("FDPS field item menu ready", offset)
                open_panel("given")
                for key, response in (("ESC", "item menu ready"), ("ESC", "unit menu ready"), ("ESC", "transfer action committed at (12,18)")):
                    press(key, "FDPS field " + response)
                assert save.read_bytes() == fixture.read_bytes()
            else:
                for name in openings[1:]:
                    offset = log.stat().st_size
                    press("ESC" if name == "cancelled" else "ENTER", "FDPS field discard slot=" + ("-1" if name == "cancelled" else "0"))
                    wait_for("FDPS field item menu ready", offset)
                    open_panel(name)
                for name, key, response in actions[1:]:
                    select(name, key, response)
                for key, response in (("ESC", "item menu ready"), ("ESC", "unit menu ready"), ("ESC", "movement withdrawn to"),
                                      ("ESC", "movement cancelled at"), ("LEFT", "cursor (11,18)"), ("LEFT", "cursor (10,18)"),
                                      ("ENTER", "system menu ready"), ("ENTER", "save menu ready"), ("LEFT", "menu choice=1"),
                                      ("ENTER", "question fragment=499"), ("ENTER", "active save written")):
                    press(key, "FDPS field " + response)
                result = decode_save(save)
                expected = (recording / "AFTER-ACTORS.BIN").read_bytes()
                assert len(expected) == 52*80 and result[0x12a3:0x12a3+len(expected)] == expected
                assert result[0x30c3:0x30ca] == bytes((3, 52, 27, 3, 12, 10, 18))
                assert result[0x312b:0x59a3] == decode_save(fixture)[0x312b:0x59a3]
            report["saved"] = fact(save)
            game_log = log.read_text(encoding="utf-8")
            native_tracks = re.findall(r"CDROM: Playing track # (\d+)", (recording / "dosbox.log").read_text(errors="replace"))
            assert native_tracks[:2] == ["2", "5"] and re.findall(r"FDPS CD source (CD\d/\d+) ", game_log)[:2] == ["CD2/02", "CD2/05"]
            assert "FDPS field inventory source MISC.VFS/BASEWAV.VFS/OPWIN1.WAV" in game_log
            cues = game_log.count("FDPS field equipment source MISC.VFS/BASEWAV.VFS/EQUIP.WAV")
            assert cues == (2 if equipment else 0)
            report["audio"] = {"disc_tracks": native_tracks[:2], "equipment_cues": cues}
        verify(inputs)
        assert not report["missing"], report["missing"]
        keep = {(m["series"], m["candidate"]) for m in report["matches"].values()}
        keep.update((s["series"], s["frame"]) for samples in report["terrain_samples"].values() for s in samples)
        for label in report["captures"]:
            folder = (work / (label + "-series")).resolve(strict=True)
            assert folder.parent == work
            for path in folder.glob("frame*.png"):
                if (folder.name, path.name) not in keep and path.resolve(strict=True).parent == folder:
                    path.unlink()
        report["passed"] = True
        outcome = "completed transfer action" if transfer else "4160 original actor bytes"
        print(f"Field {command}: {len(phases)} exact 640x400 inventory checkpoints and {outcome}")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
