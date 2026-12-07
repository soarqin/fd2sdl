"""Compare the desktop flow through original field arrival events."""

import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time

from launcher_windows_test import ROOT
from fdps.index_inputs import archived_entries
from fd2_app_mix_capture import fact
from fd2_windows_job import owned_job_required
from fdps_intro_window import check_fmv_audio_source, skip_opening
from fdps_reference_art_phases import confirmation_buttons, confirmation_indices, observed_field
from fdps_reference_cd2_field_window import SIZE
from fdps_reference_defeat_window import reference_entries
from fdps_reference_first_victory_window import compare_checkpoint, reference_frames, reference_rgb
from fdps_snapshot_window import capture_series, wait_for_wgc_frame
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def run(app, driver, artifacts, install, cd1, cd2, reference):
    protected = (install, cd1, cd2, reference, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt, fixture = (reference / name for name in ("report.json", "dos/FDE.SAV"))
    native = json.loads(receipt.read_bytes())
    fixture_id = fact(fixture)
    fixture_data = native["fixture"]
    stage = fixture_data["stage"]
    map07 = stage == 7
    evidence = [receipt, fixture]
    if map07:
        code = fixture_data["event"]
        assert code in (12, 13)
        if native["passed"]:
            arrival = native["event"]
        else:
            assert code == 12
            verified = reference / "verification.json"
            verification = json.loads(verified.read_bytes())
            assert verification["verified"] and verification["capture_sha256"] == fact(receipt)["sha256"]
            evidence.append(verified)
            arrival = verification["event"]
    else:
        arrival = native["arrival"]
        code = arrival["code"]
        assert native["passed"] and (stage, code) in ((2, 4), (4, 7), (9, 16), (20, 29), (20, 30), (28, 45), (28, 46))
    reinforcement = code in (4, 16, 29, 30)
    if not reinforcement:
        assert fixture_id["sha256"] == fixture_data["sha256"]
    spawn_after_dialogue = code == 4
    tracks = reference / ("dosbox.log" if reinforcement or map07 else "cd-tracks.txt")
    pages = arrival.get("pages", 0)
    assert bool(pages) == (code in (4, 12, 13, 29, 30))
    x, y = fixture_data["target" if map07 else "goal"]
    frames = reference_frames(reference, native)
    page_names = [f"event-page-{n}" for n in range(1, pages + 1)]
    if map07:
        frames = {"title": frames["title"], "arrival-field": frames["map07-arrival-field"],
                  "arrival-confirm": frames["map07-arrival-confirm"], page_names[0]: frames["arrival-first-page"]}
    else:
        assert list(frames) == ["title", "arrival-field", "arrival-confirm", *page_names]
    state = reference / ("EVENT-BEFORE-ACTORS.BIN" if pages else "EVENT-ACTED-ACTORS.BIN")
    sources = reference_entries(reference, (*evidence, tracks, state, *frames.values()))
    confirmation_plane = None
    if code in (4, 45):
        sample = next(row["guest_sample"] for row in native["checkpoints"] if row.get("name") == "arrival-confirm")
        confirmation_plane = reference / f"arrival-confirm-{sample}.vga"
        sources.extend(reference_entries(reference, (confirmation_plane,)))
    timing_path = reference / "march-and-dialogue-timing" / "timing.json"
    if timing_path.is_file():
        sources.extend(reference_entries(timing_path.parent, (timing_path,)))
    field_clock = reference / "confirmation-clock/timing.json" if stage == 20 else None
    if field_clock:
        sources.extend(reference_entries(field_clock.parent, (field_clock,)))
    verify(sources)
    menu_phases = camera = None
    if field_clock:
        clock = json.loads(field_clock.read_bytes())
        assert clock["fixture_sha256"] == fixture_id["sha256"] and clock["reference_sha256"] == fact(receipt)["sha256"]
        # sub_2BAE0 @0x2bb3d polls between copies. The terrain color step can
        # repeat while the camera advances, so the phase alone does not identify the input.
        field_key = clock["menu"]["field-key"]
        menu_phases = (field_key["palette"], 5, 7)
        camera = tuple(field_key["camera"])
        assert list(camera) == clock["menu"]["confirmation-copy"]["camera"]
    phase = 12 if menu_phases else None
    if timing_path.is_file():
        timing = json.loads(timing_path.read_bytes())
        assert timing["fixture_sha256"] == fixture_id["sha256"] and timing["reference_sha256"] == fact(receipt)["sha256"]
        phase = timing["accepted"]["palette"]
    side = fixture_data["side"] if map07 else 2
    if reinforcement or map07:
        disc, mover = (2 if stage >= 18 else 1), fixture_data["mover"]
        count = native["states"]["event-before"]["count"] if map07 else arrival["counts"][0 if spawn_after_dialogue else 1]
        actor = state.read_bytes()[80 * mover:80 * (mover + 1)]
        assert len(actor) == 80 and tuple(actor[:2]) == (x, y) and actor[6] == side
        facing, flags = actor[3], actor[5]
    else:
        disc, mover, facing, count, flags = (arrival[key] for key in ("disc", "mover", "facing", "actors", "acted"))
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    inserted = cd1 if disc == 1 else cd2
    sources.append((inserted / "PACK.VFS", identity["disc"][str(disc)]["pack"]))
    track_ids = re.findall(r"^CDROM: Playing track # (\d+)\b", tracks.read_text("ascii"), re.MULTILINE)
    assert track_ids == ["2", {4: "14", 12: "15", 13: "15", 16: "7", 29: "6", 30: "6"}.get(code, "5")], track_ids
    audio = [(track.zfill(2), (inserted / f"audio/track{track.zfill(2)}.ogg").resolve(strict=True)) for track in track_ids]
    sources.extend((path, fact(path)) for path in (app, driver, inserted / "FD1.VID", inserted / "FD1.AUD",
                                                 *(path for _, path in audio)))
    verify(sources)
    confirmation = None
    if confirmation_plane:
        program = (install / "FDPS.EXE").read_bytes()
        misc = dict(archived_entries((install / "MISC.VFS").read_bytes(), "MISC.VFS", ".CEL"))
        confirmation = confirmation_indices(confirmation_plane.read_bytes(), reference_rgb(frames["arrival-confirm"]),
                                            confirmation_buttons(misc))

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="candidate-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts and not any(work.is_relative_to(path) for path in protected)
    save, config, log = (work / name for name in ("FDE.SAV", "reference.cfg", "run.log"))
    initial = fixture.read_bytes()
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="app=trace,audio=debug", SDL_PREFERRED_LOCALES="zh_CN")
    report = dict(stage=stage, event=code, starting_disc=disc, fixture=fixture_id, processes=[], keys=[],
                  series={}, checkpoints=[], passed=False)
    command = [str(app), "--config", str(config), "--insert-disc", str(disc)]

    def seen(message, timeout=12, *, count=1):
        deadline = time.monotonic() + timeout
        while process.poll() is None and time.monotonic() < deadline:
            text = log.read_text(encoding="utf-8")
            if text.count(message) >= count:
                return text
            time.sleep(.025)
        raise AssertionError(f"Missing game response {message!r}")

    def press_at_phase(key, marker, expected):
        deadline = time.monotonic() + 5.5
        while process.poll() is None and time.monotonic() < deadline:
            phases = re.findall(marker, log.read_text(encoding="utf-8"))
            if phases and int(phases[-1]) == expected:
                controls.key(key, pulse_ms=8)
                return
            time.sleep(.002)
        raise AssertionError(f"Missing {key} input phase {expected} at {marker}")

    def compare_series(folder, record, ranges):
        matched = True
        for name, start, end in ranges:
            candidates = [folder / row["file"] for row in record["frames"]
                          if start <= row["arrival_qpc"] < end]
            expected = reference_rgb(frames[name])
            if confirmation and name == "arrival-confirm":
                chosen = observed_field(*confirmation, program, stage, log.read_text(encoding="utf-8"),
                                        candidates, "confirmation")
                if chosen:
                    path, expected, phases = chosen
                    candidates = [path]
                    record["confirmation_phases"] = phases
            matched &= compare_checkpoint(name, frames[name], expected, work / f"{name}.png", candidates, report)
        if matched:
            assert folder.resolve(strict=True).parent == work
            for row in record["frames"]:
                (folder / row["file"]).unlink()
        return matched

    def arrival_series():
        record = report["series"]["arrival"] = {}
        ranges = []
        capture_ms = 55000 if map07 else 37000 + 5000 * pages

        def key_receipt():
            delivery = report["keys"][-1]["delivery"]
            assert delivery["qpc_valid"] and int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
            return delivery

        with (controls.pulse_session(),
              capture_series(controls, "arrival", record, size=SIZE, interval_ms=8, max_ms=capture_ms,
                             frame_limit=3600) as folder):
            controls.key("ENTER", pulse_ms=8)
            loaded = key_receipt()["down_qpc"]
            if menu_phases:
                opened_phase, choice_phase, march_phase = menu_phases
                x_cam, y_cam = camera
                press_at_phase("ENTER", rf"FDPS field free copy scheduled palette=(\d+) camera=\({x_cam},{y_cam}\)",
                               opened_phase)
                opened = key_receipt()["down_qpc"]
                menu_dac = r"FDPS field system menu DAC palette=(\d+) "
                press_at_phase("LEFT", menu_dac, choice_phase)
                press_at_phase("ENTER", menu_dac, march_phase)
                text = seen("FDPS field end turn asks")
                opened_at = re.findall(r"FDPS field system menu opening palette=(\d+)", text)
                selected_at = re.findall(r"FDPS field menu choice=1 palette=(\d+)", text)
                marched_at = re.findall(r"FDPS field system menu input choice=1 confirm=1 .* palette=(\d+)", text)
                assert (opened_at, selected_at, marched_at) == tuple([str(value)] for value in menu_phases), (
                    opened_at, selected_at, marched_at)
            else:
                seen("FDPS first field ready")
                if code == 13:
                    assert [row["key"] for row in native["inputs"]][5:10] == ["RIGHT", "ENTER", "LEFT", "ENTER", "ENTER"]
                    controls.key("RIGHT", pulse_ms=8)
                    loaded = key_receipt()["down_qpc"]
                wait_for_wgc_frame(folder, reference_rgb(frames["arrival-field"]), 7)
                controls.key("ENTER", pulse_ms=8)
                opened = key_receipt()["down_qpc"]
                seen("FDPS field system menu ready")
                controls.key("LEFT", pulse_ms=8)
                seen("FDPS field menu choice=1")
                controls.key("ENTER", pulse_ms=8)
            march = key_receipt()
            ranges.append(("arrival-field", loaded, opened))
            text = seen("FDPS field end turn asks")
            assert "FDPS disc prompt" not in text
            played = [(track, Path(path).resolve(strict=True)) for track, path in
                      re.findall(rf"FDPS CD source CD{disc}/(\d\d) (.+)", text)]
            assert played == audio, played
            report["cd_tracks"] = [track for track, _ in played]
            report["menu_audio"] = "MISC.VFS/BASEWAV.VFS/OPWIN.WAV"
            assert f"FDPS field command source {report['menu_audio']}" in text

            if not menu_phases:
                wait_for_wgc_frame(folder, reference_rgb(frames["arrival-confirm"]), 9, after_ms=march["down_tick_ms"])
            if phase is not None:
                press_at_phase("ENTER", r"FDPS march confirmation raster palette=(\d+)", phase)
            else:
                controls.key("ENTER", pulse_ms=8)
            accepted = key_receipt()
            text = seen("FDPS field end turn answered refused=0")
            if phase is not None:
                answer = re.search(r"^FDPS field end turn answered refused=0 .* palette=(\d+)$", text, re.MULTILINE)
                assert answer and int(answer[1]) == phase, (answer and int(answer[1]), phase)
                report["accepted_palette_phase"] = phase
            if menu_phases:
                copies = re.findall(r"FDPS field scanout confirmation palette=(\d+) camera=\((-?\d+),(-?\d+)\)"
                                    r" .* counter=(\d+)", text)
                assert [int(value) for value, *_ in copies] == [10, 11, 12], copies
                assert all((int(cx), int(cy)) == camera for _, cx, cy, _ in copies), copies
                report["confirmation_camera"] = camera
                # The DOSBox image is the first submitted confirmation frame.
                ranges.append(("arrival-confirm", int(copies[0][-1]), int(copies[1][-1])))
            else:
                ranges.append(("arrival-confirm", march["down_qpc"], accepted["down_qpc"]))
            seen(f"FDPS field arrival event={code} cell=({x},{y}) actors={count}")
            start = accepted
            for index, page in enumerate(page_names, 1):
                seen("FDPS opening dialogue ", count=index)
                if page in frames:
                    wait_for_wgc_frame(folder, reference_rgb(frames[page]), 4.5, after_ms=start["down_tick_ms"])
                controls.key("ENTER", pulse_ms=8)
                end = key_receipt()
                if page in frames:
                    ranges.append((page, start["down_qpc"], end["down_qpc"]))
                start = end
            if code == 12:
                seen(f"FDPS field event script=3 finished actors={native['states']['event-after']['count']}")
            elif spawn_after_dialogue:
                seen(f"FDPS field event reinforcement group={arrival['group']} actors={arrival['counts'][1]}")
            elif pages:
                seen("FDPS field event dialogue finished")
        return compare_series(folder, record, ranges)

    try:
        with running(command, work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            report["startup_audio"] = check_fmv_audio_source(log, inserted / "FD1.AUD")
            seen(f"FDPS CD source CD{disc}/02 ")
            record = report["series"]["title"] = {}
            with capture_series(controls, "title", record, size=SIZE) as folder:
                wait_for_wgc_frame(folder, reference_rgb(frames["title"]), 3)
            ok = compare_series(folder, record, [("title", 0, float("inf"))])
            for key in ("DOWN", "DOWN"):
                controls.key(key, fast=True)
            ok &= arrival_series()
            arrived = f"FDPS field arrival event={code} cell=({x},{y}) actors={count}"
            text = seen(arrived)
            expected = (f"FDPS field AI unit={mover} side={side} landing=({x},{y}) steps=1 "
                        f"facing={facing} flags=0x{flags:02x}")
            assert expected in text and text.count(arrived) == 1 and save.read_bytes() == initial, expected
            if pages:
                assert text.count("FDPS opening dialogue ") == pages
            assert ok, f"Arrival event {code} has Windows pixel differences"
        verify(sources)
        report["passed"] = True
        print(f"Original MAP{stage:02d} event {code}: {len(frames)} exact WGC checkpoints, "
              f"marched to ({x},{y}), CD{disc} tracks {'/'.join(report['cd_tracks'])}")
    finally:
        if save.is_file() and save.read_bytes() == initial:
            save.unlink()
        (work / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    owned_job_required()
    if len(sys.argv) != 8:
        raise SystemExit(2)
    run(*(Path(arg).resolve(strict=i != 2) for i, arg in enumerate(sys.argv[1:])))
