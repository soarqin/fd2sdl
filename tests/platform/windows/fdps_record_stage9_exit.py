"""从第 9 关出口前一格续玩，记录撤离、WIN09、村庄和第 10 关首回合。"""
import argparse
import json
from pathlib import Path
import re
import time

from PIL import Image

from fdps_dosbox_recording import read_field_snapshot, record_game, save_from_field
from fd2_app_mix_capture import fact
from fd2_dosbox_snapshot import OwnedRPC
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps_record_dialogue_pages import (captured_frames, keep_frame, record_key, record_response,
                                        record_village_chapter, script_masks, text_mask)
from fdps_window_support import capture_series, reference_entries


def run(driver, emulator, install, cue, reference, fixture, output):
    opening, previous = reference / "empty-new-game", reference / "stage8-handoff"
    title = reference / "stage-two-event/title-wgc.png"
    baseline = json.loads((previous / "report.json").read_bytes())
    seed = decode_save(fixture)
    assert baseline["passed"] and baseline["saved"]["sha256"] == fact(previous / "stage9.SAV")["sha256"]
    assert fact(fixture)["sha256"] == "849dd9e2f24aaff200579b9536c235eb201f370bcf004c8c17d9410c4453a5a9"
    assert seed[0x30c3:0x30ca] == bytes((1, 16, 9, 0, 16, 3, 22))
    assert seed[0x12a3 + 8 * 80:0x30c6] == decode_save(previous / "stage9.SAV")[0x12a3 + 8 * 80:0x30c6]
    inputs = reference_entries(opening, [opening / "recording.json"]) + reference_entries(title.parent, [title])
    inputs += reference_entries(previous, [previous / "report.json", previous / "stage9.SAV"])
    inputs.append((fixture, fact(fixture)))
    victory = script_masks(install, "WIN09.DAT", 9)
    chapter = script_masks(install, "ICON10.DAT", 10)
    assert (len(victory), len(chapter)) == (14, 20)
    palette = dict(iter_resources(install / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    ink = tuple((v << 2) | (v >> 4) for v in palette[624:627])

    def capture(controls, save, evidence, report):
        states = {}
        with Image.open(title) as stored:
            image = stored.convert("RGB")
        assert controls.wait(image, startup=True, timeout=45).tobytes() == image.tobytes()
        for key in ("DOWN", "DOWN", "ENTER"):
            controls.key(key)
        time.sleep(6)
        actors, entry = read_field_snapshot(rpc, install, controls.artifacts, "before-exit", 9, 16)
        assert actors == seed[0x12a3:0x12a3 + len(actors)] and entry["result"] == 0
        report.update(exit={"unit": 0, "from": [3, 22], "to": [3, 23]}, entry=entry,
                      victory_script="WIN09.DAT", responses=[])
        cap = report["captures"].setdefault("exit", {})
        with capture_series(controls, "exit", cap, size=(640, 400), interval_ms=30,
                            max_ms=110000, frame_limit=3400) as folder, (folder / "frames.jsonl").open("rb") as index:
            # 每次按键前保留该状态的步态与地形调色，最后一键在所选地格提交待机。
            intervals = []
            for name, key in (("actor", "ENTER"), ("movement", "DOWN"), ("exit-cell", "ENTER"),
                              ("unit-menu", "DOWN"), ("wait", "ENTER")):
                time.sleep(3.4)
                tick = record_key(controls, key, cap)
                intervals.append((name, tick - 2400, tick))
            finished = intervals[-1][2]
            transition = report["victory_transition"] = {}
            for row, full, frame in captured_frames(folder, index, 0, time.monotonic() + 70):
                now = row["arrival_tick_ms"]
                if now < finished:
                    for name, first, end in intervals:
                        if first <= now < end:
                            keep_frame(states.setdefault(name, {}), folder, row, full, evidence, name)
                            break
                elif text_mask(frame, ink) == victory[0]:
                    keep_frame(states.setdefault("page-1", {}), folder, row, full, evidence, "page-1")
                    if not report["responses"]:
                        report["responses"].append({"page": 1, "tick": now})
                    if now - report["responses"][0]["tick"] >= 1800:
                        break
                else:
                    keep_frame(transition, folder, row, full, evidence, "before-victory")
            else:
                raise AssertionError(("waiting at the exit did not reach WIN09", controls.artifacts))
        assert all(states[name] for name, _, _ in intervals) and transition
        for begin in range(1, len(victory), 8):
            label = f"victory-{begin + 1}"
            cap = report["captures"].setdefault(label, {})
            with capture_series(controls, label, cap, size=(640, 400), interval_ms=30,
                                max_ms=80000, frame_limit=2600) as folder, (folder / "frames.jsonl").open("rb") as index:
                for i in range(begin, min(begin + 8, len(victory))):
                    tick = record_key(controls, "ENTER", cap)
                    record_response(evidence, states, f"page-{i + 1}", folder, index, tick,
                                    lambda frame: text_mask(frame, ink) == victory[i], 1500,
                                    wait_for_close=victory[i] == victory[i - 1])
                    report["responses"].append({"page": i + 1, "tick": tick})
        log = controls.artifacts / "dosbox.log"
        def tracks():
            return [int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", log.read_text(encoding="utf-8", errors="replace"))]
        report["tracks"] = tracks()
        record_village_chapter(controls, evidence, report, states, install, ink, chapter, pages_per_capture=12)
        cap = report["captures"].setdefault("stage10", {})
        with capture_series(controls, "stage10", cap, size=(640, 400), interval_ms=30,
                            max_ms=60000, frame_limit=1900) as folder, (folder / "frames.jsonl").open("rb") as index:
            def field(frame):
                return frame.getbbox() is not None and text_mask(frame, ink) != chapter[-1]
            start = record_key(controls, "ENTER", cap)
            record_response(evidence, states, "field", folder, index, start + 6500, field, 3500)
            start = record_key(controls, "RIGHT", cap)
            record_response(evidence, states, "field-right", folder, index, start + 600, field, 3500)
        assert set(states["field"]).isdisjoint(states["field-right"])
        save_from_field(controls, save, fixture)
        result = decode_save(save)
        (evidence / "stage10.SAV").write_bytes(save.read_bytes())
        x, y = result[0x12a3:0x12a5]
        report["next_field"] = {"stage": 10, "turn": 1, "units": result[0x30c4], "roster": result[0x30cc],
                                "leader": [x, y], "cursor": list(result[0x30c8:0x30ca]),
                                "funds": int.from_bytes(result[0x30cd:0x30d1], "little")}
        assert (result[0x30c3], result[0x30c5]) == (1, 10) and result[0x30c8:0x30ca] == bytes((x + 1, y)), report["next_field"]
        assert result[0x312b:0x59a3] == seed[0x312b:0x59a3]
        report["all_tracks"] = tracks()
        return states

    with OwnedRPC({}) as rpc:
        record_game(driver, emulator, install, cue, opening, output, fixture, inputs, disc=1, cycles=20000,
                    case="stage9-handoff", capture=capture, receipt="recording.json", saved_evidence="stage10.SAV", rpc=rpc)


if __name__ == "__main__":
    owned_job_required()
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("driver", "emulator", "install", "cue", "reference", "fixture", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    run(**vars(parser.parse_args()))
