"""从最后一名友军撤离到第 8 关保存，用两端实窗和原版存档逐项比较。"""
import json
from pathlib import Path
import re
import sys
import tempfile
import time

from fdps_reference_stage1_window import played_tracks, resumed_battle, story_effects
from fdps_reference_stage17_window import compare_frames, compare_save
from fdps_window_support import capture_series, reference_entries
from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from original_resources import ASSET_SUFFIXES, verify


def run(app, driver, artifacts, install, cd1, cd2, fixture, reference):
    original = json.loads((reference / "report.json").read_bytes())
    phases = original["states"]
    next_field = original["next_field"]
    assert original["passed"] and original["case"] == "stage7-rescue" and original["victory_script"] == "WIN07.DAT"
    assert original["fixture"]["sha256"] == fact(fixture)["sha256"]
    assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in original["captures"].values())
    assert not any(artifacts.is_relative_to(p) for p in (install, cd1, cd2, reference, fixture.parent))
    inputs = reference_entries(reference, [reference / n for n in ("report.json", "dosbox.conf", "stage8.SAV", "RESCUE-ACTORS.BIN",
                               *(f for state in phases.values() for f in state.values()))])
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    native_media = {Path(s["path"]).name.upper(): s["sha256"] for s in original["sources"]}
    assert native_media["FDPS.EXE"] == identity["installation"]["FDPS.EXE"]["sha256"]
    for ext in ("bin", "cue"):
        assert native_media["FDPS1." + ext.upper()] == identity["disc"]["1"][ext]["sha256"]
    inputs += [(install / n, row) for n, row in identity["installation"].items() if Path(n).suffix in ASSET_SUFFIXES or n == "FDPS.EXE"]
    inputs += [(cd1 / "PACK.VFS", identity["disc"]["1"]["pack"])]
    inputs += [(p, fact(p)) for p in (app, driver, fixture)]
    verify(inputs)
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="rescue-", dir=artifacts))
    seed = decode_save(fixture)
    original_save = decode_save(reference / "stage8.SAV")
    report = {"passed": False, "reference": str(reference), "keys": [], "processes": [], "captures": {},
              "matches": {}, "missing": [], "sources": [dict(path=str(p), sha256=row["sha256"]) for p, row in inputs]}
    dialogue = "FDPS opening dialogue "
    batches = [
        ("march", [("restored", None, None), ("field", "RIGHT", f"FDPS field cursor ({seed[0x30c8]+1},{seed[0x30c9]})"),
                   (None, "ENTER", "FDPS field system menu ready"), (None, "LEFT", "FDPS field menu choice="),
                   ("march-question", "ENTER", "FDPS field end turn asks"),
                   *((tag, "ENTER", dialogue) for tag in ("event-28-1", "event-32-1", "event-35-1", "event-35-2"))]),
        ("victory", [(f"victory-{i}", "ENTER", dialogue) for i in range(1, 12)] +
                    [("village", "ENTER", "FDPS village VILLAGE.CEL selection=0")]),
        ("chapter", [(f"chapter-{i}", "ENTER", dialogue) for i in range(1, 16)]),
        ("chapter-next", [(f"chapter-{i}", "ENTER", dialogue) for i in range(16, 30)] +
                         [("next-field", "ENTER", "FDPS first field ready"), ("next-field-right", "RIGHT", "FDPS field cursor (4,18)")])]
    assert {name for _, actions in batches for name, _, _ in actions if name} == phases.keys()
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report) as (controls, press, _, log, save):
            for label, actions in batches:
                cap = report["captures"][label] = {}
                ticks = []
                with capture_series(controls, label, cap, size=(640, 400), interval_ms=25, max_ms=120000, frame_limit=3500) as folder:
                    for name, key, marker in actions:
                        tick = 0 if key is None else press(key, marker)
                        if key:
                            assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                        ticks.append((name, tick))
                        if name:
                            time.sleep(4.5 if name in ("restored", "field", "next-field", "next-field-right") else 1.65)
                end = cap["frames"][-1]["arrival_tick_ms"] + 1
                spans = {name: [[start, stop]] for (name, start), (_, stop) in zip(ticks, ticks[1:] + [(None, end)], strict=True) if name}
                cap["intervals"] = spans
                compare_frames(folder, cap["frames"], spans, phases, reference, report)
                print(f"{label}: {len(report['matches'])} matched, missing {report['missing']}", flush=True)
            text = log.read_text(encoding="utf-8")
            assert text.count(dialogue) == 4 + 11 + 29 and "FDPS field victory dialogue fragment=35" in text
            departure = text.split("FDPS field arrival event=13 ", 1)[1].split("FDPS field victory dialogue fragment=35", 1)[0]
            assert "FDPS field spell committed" not in departure and "FDPS field attack committed" not in departure
            assert "FDPS chapter entry ICONANI.VFS/ICON08.DAT" in text
            report["all_tracks"] = played_tracks(text, cd1, cd2, 1)
            assert report["all_tracks"] == original["all_tracks"]
            report["story_effects"] = story_effects(install, text, "WIN07.DAT", "ICON08.DAT")
            report["retreat_effects"] = re.findall(r"FDPS field SFX (\S+) frame=(\d+)", text)
            assert report["retreat_effects"] == [("MISC.VFS/BASEANI.VFS/EXPLO.SAF", "2")]
            assert save.read_bytes() == fixture.read_bytes()
            for key, marker in (("ENTER", "FDPS field system menu ready"), ("ENTER", "FDPS field save menu ready"),
                                ("LEFT", "FDPS field menu choice=1"), ("ENTER", "FDPS field question fragment=499"),
                                ("ENTER", "FDPS field active save written")):
                press(key, marker)
            actual = decode_save(save)
            assert list(actual[0x30c3:0x30c6]) == [next_field["turn"], next_field["units"], next_field["stage"]]
            assert actual[0x30cc] == next_field["roster"] and list(actual[0x30c8:0x30ca]) == next_field["cursor"]
            assert int.from_bytes(actual[0x30cd:0x30d1], "little") == next_field["funds"]
            report["saved"] = fact(save)
        compare_save(actual, original_save, seed, install, report)
        verify(inputs)
        assert not report["missing"], report["missing"]
        for label, _ in batches:
            folder = work / (label + "-series")
            keep = {m["candidate"] for m in report["matches"].values() if m["series"] == folder.name}
            for p in folder.glob("frame*.png"):
                if p.name not in keep:
                    p.unlink()
        report["passed"] = True
        print(f"WIN07.DAT: {len(phases)} exact 640x400 checkpoints, {next_field['units']} actors and {next_field['roster']} party members saved")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
