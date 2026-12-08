"""Compare the original MAP29 arrival sequence through the normal field menu."""

import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time
from zlib import crc32

from launcher_windows_test import ROOT
from fdps.index_inputs import archived_entries
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_window_support import capture_series, check_fmv_audio_source, skip_opening, wait_for_wgc_frame
from fdps_reference_art_phases import (confirmation_buttons, confirmation_indices, dialogue_arrow, dialogue_variants,
                                       observed_dialogue, observed_field, still_field_poses)
from fdps_reference_cel import cel_frame
from fdps_reference_cd2_field_window import SIZE
from fdps_reference_defeat_window import reference_entries
from fdps_reference_first_victory_window import compare_checkpoint, reference_frames, reference_rgb
from fdps_reference_palette import original_vga_plane
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def actor_planes(install, camera, cursor, actors, plane, bases, foreground=None, *, clock_steps=False):
    offsets, poses, native = still_field_poses(install, 29, camera, cursor, actors, plane, foreground,
                                               clock_steps=clock_steps)
    variants = {}
    for (shadow, sprite), values in poses:
        for base, art in bases:
            pixels = bytearray(base)
            for offset, index in zip(offsets, values, strict=True):
                pixels[offset] = index
            variants.setdefault(crc32(pixels), (bytes(pixels), dict(art, shadow=shadow, sprite=sprite)))
    return variants, native


def run(app, driver, artifacts, install, cd1, cd2, reference):
    protected = (install, cd1, cd2, reference, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt, fixture, tracks = (reference / name for name in ("report.json", "dos/FDE.SAV", "cd-tracks.txt"))
    timing_path = reference / "paint-timing/timing.json"
    spawn_path = reference / "spawn-timing/timing.json"
    panel_path = reference / "confirmation-opening-timing/timing.json"
    reply_path = reference / "confirmation-timing/timing.json"
    menu_path = reference / "system-menu-render-clock/timing.json"
    dialogue_path = reference / "dialogue-preamble-clock/timing.json"
    raster_path = reference / "actor-raster-timing/timing.json"
    close_walk_path = reference / "close-walk-timing/timing.json"
    phase_index = reference / "menu-and-held-frame/index.json"
    native = json.loads(receipt.read_bytes())
    assert native["passed"] and native["fixture"]["stage"] == 29 and native["fixture"]["mover"] == 4
    assert native["arrival"] == dict(code=47, motion_pixels=[[96, 336], [408, 336]], fragment=8, pages=2,
                                    count_before=19, count_after=23, state_before=0, state_after=1)
    frames = reference_frames(reference, native)
    names = ["title", "event47-march-field", "event47-march-confirm",
             "event47-focus-1", "event47-focus-2", "event47-page-1", "event47-page-2"]
    assert list(frames) == names and all(row["wgc"]["bad_pixels"] == 0 for row in native["checkpoints"] if row.get("name"))
    field_raw = reference / "event47-march-field-0.vga"
    spawned = reference / "EVENT47-AFTER-ACTORS.BIN"
    page_raw = {row["name"]: reference / f"{row['name']}-{row['guest_sample']}.vga"
                for row in native["checkpoints"] if row.get("name") in names[-2:]}
    sources = reference_entries(reference, (receipt, fixture, tracks, field_raw, spawned, *page_raw.values(),
                                            *frames.values()))
    timing_paths = [timing_path, spawn_path]
    if panel_path.is_file():
        timing_paths.append(panel_path)
    for path in timing_paths:
        sources.extend(reference_entries(path.parent, (path,)))
    for optional in (reply_path, menu_path, dialogue_path, raster_path, close_walk_path):
        if optional.is_file():
            sources.extend(reference_entries(optional.parent, (optional,)))
    sources.extend(reference_entries(phase_index.parent, (phase_index,)))
    verify(sources)
    timing, spawn_timing, *panel_timing = [json.loads(path.read_bytes()) for path in timing_paths]
    reply_timing = json.loads(reply_path.read_bytes()) if reply_path.is_file() else None
    menu_timing = json.loads(menu_path.read_bytes()) if menu_path.is_file() else None
    dialogue_timing = json.loads(dialogue_path.read_bytes()) if dialogue_path.is_file() else None
    raster_timing = json.loads(raster_path.read_bytes()) if raster_path.is_file() else None
    close_walk_timing = json.loads(close_walk_path.read_bytes()) if close_walk_path.is_file() else None
    fixture_identity = fact(fixture)
    receipt_sha = fact(receipt)["sha256"]
    for evidence in (timing, spawn_timing, *panel_timing, reply_timing, menu_timing, dialogue_timing, raster_timing,
                     close_walk_timing):
        if evidence is None:
            continue
        assert evidence["fixture_sha256"] == fixture_identity["sha256"] and evidence["reference_sha256"] == receipt_sha
    spawn = spawn_timing["header"]
    phase = timing["header"]["accepted"]["palette"]
    phase_frames = json.loads(phase_index.read_bytes())
    assert phase_frames["fixture_sha256"] == fixture_identity["sha256"]
    assert phase_frames["previous_baseline_sha256"] == receipt_sha and phase == 12
    scanout = {}
    # sub_17990 @0x17bef 与 sub_2BEB0 @0x2bf32 的取证包含原版显存、DAC 和 WGC。
    # 使用对应存档和行军输入的逐拍记录核对两张完整画面。
    for checkpoint, sample in (("event47-march-confirm", "confirmation-10"), ("event47-focus-1", "held-panorama")):
        raw_entry, wgc_entry = (phase_frames["native_wgc_images"][f"{sample}{suffix}"]
                                for suffix in (".vga", "-wgc.png"))
        raw, frame = (reference / entry["relative_to_arrival"] for entry in (raw_entry, wgc_entry))
        assert all(path.resolve(strict=True).is_relative_to(reference) for path in (raw, frame))
        entries = [(path, {"size": path.stat().st_size, "sha256": entry["sha256"]})
                   for path, entry in ((raw, raw_entry), (frame, wgc_entry))]
        verify(entries)
        sources.extend(entries)
        scanout[checkpoint] = raw.read_bytes()
        frames[checkpoint] = frame
    native_focus = [(row["copy"]["palette"], row["copy"]["camera"]) for row in timing["world"]]
    assert len(native_focus) == 37
    native_spawn_us = round((spawn["spawn-end"]["guest_ms"] - spawn["spawn-start"]["guest_ms"]) * 1000)
    tracks_played = re.findall(r"^CDROM: Playing track # (\d+)\b", tracks.read_text("ascii"), re.MULTILINE)
    assert tracks_played == ["2", "14"]
    audio = {track.zfill(2): (cd2 / f"audio/track{track.zfill(2)}.ogg").resolve(strict=True) for track in tracks_played}
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    for number, root in ((1, cd1), (2, cd2)):
        sources.append((root / "PACK.VFS", identity["disc"][str(number)]["pack"]))
    sources.extend((path, fact(path)) for path in (app, driver, cd2 / "FD1.VID", cd2 / "FD1.AUD", *audio.values()))
    verify(sources)
    expected = {name: reference_rgb(path) for name, path in frames.items()}
    field_dac, field_plane = original_vga_plane(field_raw.read_bytes(), expected[names[1]])
    plain = decode_save(fixture)
    assert plain[0x30c4] == 19
    actors = plain[0x12a3:0x12a3 + 19 * 80]
    field_variants, native_pose = actor_planes(install, (120, 72), (6, 6), actors, field_plane, [(field_plane, {})])
    assert native_pose == (0, 0)
    executable = (install / "FDPS.EXE").read_bytes()
    misc = dict(archived_entries((install / "MISC.VFS").read_bytes(), "MISC.VFS", ".CEL"))
    face = cel_frame((install / "FACE.CEL").read_bytes(), 0)

    def question_overlay(x, y):
        return (9 <= x < 311 and 120 <= y < 193 or 229 <= x < 279 and 103 <= y < 127 or
                12 <= x < 12 + face.width and 90 <= y < 90 + face.height and face.getpixel((x - 12, y - 90)) >= 0)

    # 行军画面隐藏光标。原版按钮、头像和文本覆盖地图，头像透明处仍可看到小像。
    confirm_raw = scanout[names[2]]
    confirm_dac, buttons = confirmation_indices(confirm_raw, expected[names[2]], confirmation_buttons(misc))
    confirm, _ = actor_planes(install, (120, 72), None, actors, confirm_raw[768:], buttons.values(),
                              question_overlay, clock_steps=True)
    focus_dac, focus_plane = original_vga_plane(scanout[names[3]], expected[names[3]])
    focus, _ = actor_planes(install, (72, 192), (4, 14), spawned.read_bytes(), focus_plane,
                            [(focus_plane, {})], clock_steps=True)
    held_frames = {names[2]: (confirm_dac, confirm, "confirmation", (120, 72), (10,)),
                   names[3]: (focus_dac, focus, "event-focus", (72, 192), (26, 27))}
    pages = {}
    arrow = dialogue_arrow(misc)
    for name, path in page_raw.items():
        dac, plane = original_vga_plane(path.read_bytes(), expected[name])
        pages[name] = dialogue_variants(plane, dac, arrow, ())

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="event47-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts and not any(work.is_relative_to(path) for path in protected)
    save, config, log = (work / name for name in ("FDE.SAV", "reference.cfg", "run.log"))
    initial = fixture.read_bytes()
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="app=trace,audio=debug", SDL_PREFERRED_LOCALES="zh_CN")
    command = [str(app), "--config", str(config), "--insert-disc", "2"]
    report = dict(case="arrival-event-47", fixture=fixture_identity, starting_disc=2, processes=[], keys=[],
                  series={}, checkpoints=[], passed=False)

    def seen(message, count=1, timeout=12):
        end = time.monotonic() + timeout
        while process.poll() is None and time.monotonic() < end:
            text = log.read_text(encoding="utf-8")
            if text.count(message) >= count:
                return text
            time.sleep(.025)
        raise AssertionError(f"Missing game response {message!r}")

    def check(name, folder, record, start=0, end=None):
        paths = [folder / row["file"] for row in record["frames"] if row["arrival_tick_ms"] >= start
                 and (end is None or row["arrival_tick_ms"] < end)]
        if name in held_frames or name in pages:
            output = log.read_text(encoding="utf-8")
            if name in pages:
                page = int(name.rsplit("-", 1)[1])
                matched = observed_dialogue(paths, pages[name], output.split("FDPS opening dialogue ")[page],
                                            (192, 192))
            else:
                dac, variants, kind, camera, steps = held_frames[name]
                matched = observed_field(dac, variants, executable, 29, output, paths, kind, camera,
                                         palette_steps=steps, exact_dac=True)
            assert matched, f"No matching original raster and WGC picture for {name}"
            path, expected[name], record.setdefault("phases", {})[name] = matched
            paths = [path]
        return compare_checkpoint(name, frames[name], expected[name], work / f"{name}.png", paths, report)

    def check_first_field(folder, record, before, text):
        paths = [folder / row["file"] for row in record["frames"] if row["arrival_tick_ms"] < before]
        opening = text.split("FDPS field system menu opening ", 1)[0]
        matched = observed_field(field_dac, field_variants, executable, 29, opening, paths, "free-field", (120, 72))
        name = names[1]
        if matched:
            path, expected[name], report["first_field_phases"] = matched
            paths = [path]
        checked = compare_checkpoint(name, frames[name], expected[name], work / f"{name}.png", paths, report)
        return checked and matched is not None

    def collect(name):
        record = report["series"][name] = {}
        with capture_series(controls, name, record, size=SIZE, interval_ms=8) as folder:
            wait_for_wgc_frame(folder, expected[name], 2.7)
        return check(name, folder, record)

    def pulse_at_phase(key, receipt, phase):
        deadline = time.monotonic() + 5
        while process.poll() is None and time.monotonic() < deadline:
            phases = re.findall(receipt, log.read_text(encoding="utf-8"))
            if phases and int(phases[-1]) == phase:
                controls.key(key, pulse_ms=8)
                delivery = report["keys"][-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                return delivery["down_tick_ms"]
            time.sleep(.002)
        raise AssertionError(f"Missing input checkpoint for {key}: {receipt}, phase={phase}")

    def panel_copies(text, phase):
        copies = re.findall(rf"FDPS march panel {phase} frame=(\d+) copied_us=(\d+)", text)
        assert [int(frame) for frame, _ in copies] == list(range(7)), copies
        times = [int(copy) for _, copy in copies]
        assert times == sorted(set(times)), times
        return times

    def system_menu_copies(text):
        copies = [(step, int(radius), int(start), int(copy)) for step, radius, start, copy in re.findall(
            r"FDPS field system menu copy phase=(\w+) radius=(\d+) start_us=(\d+) copied_us=(\d+)", text)]
        assert [(step, radius) for step, radius, _, _ in copies] == [
            *(("open", radius) for radius in (1, 5, 9, 13, 17, 21, 24, 25)),
            ("confirm", 24),
            *(("close", radius) for radius in (23, 19, 15, 11, 7, 3)),
        ], copies
        assert all(start < copy for _, _, start, copy in copies), copies
        assert all(previous[3] < current[2] for previous, current in zip(copies, copies[1:])), copies
        restore = re.findall(r"FDPS field system menu restore raster start_ns=(\d+) previous_copy_ns=(\d+) "
                             r"copied_ns=(\d+)", text)
        assert len(restore) == 1, restore
        start, previous, copied = map(int, restore[0])
        assert previous // 1000 == copies[-1][3] and previous < start < copied, (copies[-1], restore)
        dac = [(int(terrain), int(highlight)) for terrain, highlight in re.findall(
            r"FDPS field system menu DAC palette=\d+ terrain_us=(\d+) highlight_us=(\d+)", text)]
        assert dac and all(terrain < highlight for terrain, highlight in dac), dac
        result = {"frames": copies, "restored_us": copied // 1000,
                  "sdl_dac_wait_us": [highlight - terrain for terrain, highlight in dac]}
        if menu_timing:
            native_menu = menu_timing["menu"]
            original = [round(1000 * (native_menu[f"loop-{i}-retrace"]["guest_ms"] -
                                      native_menu[f"loop-{i}-highlight"]["guest_ms"])) for i in range(3)]
            result["original_dac_wait_us"] = original
            assert all(any(abs(wait - expected) <= 120 for expected in original) for wait in result["sdl_dac_wait_us"]), (
                result["sdl_dac_wait_us"], original
            )
            print(f"System menu palette writes: original {min(original)}–{max(original)} us apart, "
                  f"SDL {min(result['sdl_dac_wait_us'])}–{max(result['sdl_dac_wait_us'])} us", flush=True)
        return result

    try:
        with running(command, work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            report["startup_audio"] = check_fmv_audio_source(log, cd2 / "FD1.AUD")
            seen("FDPS CD source CD2/02 ")
            ok = collect("title")
            for key in ("DOWN", "DOWN"):
                controls.key(key, fast=True)
            name = "event47-march-confirm"
            record = report["series"][name] = {}
            with (controls.pulse_session(),
                  capture_series(controls, name, record, size=SIZE, interval_ms=8, max_ms=35000,
                                 frame_limit=1200) as folder):
                controls.key("ENTER", pulse_ms=8)
                # DOSBox reaches the field without cursor movement. Queue the same keys between
                # the field and menu copies, before the first rotation of the confirmation palette.
                pulse_at_phase("ENTER", r"FDPS field free painting clock=\d+ palette_before=(\d+)", 2)
                text = seen("FDPS first field ready")
                assert "FDPS disc prompt" not in text
                played = [(track, Path(path).resolve(strict=True)) for track, path in
                          re.findall(r"FDPS CD source CD2/(\d\d) (.+)", text)]
                assert played == list(audio.items()), played
                report["cd2_tracks"] = [track for track, _ in played]
                menu_dac = r"FDPS field system menu DAC palette=(\d+) "
                pulse_at_phase("LEFT", menu_dac, 4)
                march_down = pulse_at_phase("ENTER", menu_dac, 6)
                # sub_17990 reads the queued key after publishing this confirmation frame.
                answer_down = pulse_at_phase("ENTER", r"FDPS march confirmation raster palette=(\d+)", phase)
                answer = re.search(r"FDPS field end turn answered refused=0 tick=\d+ game_tick=\d+ palette=(\d+)",
                                   seen("FDPS field end turn answered refused=0"))
                assert answer and int(answer[1]) == phase, (answer and int(answer[1]), phase)
                report["accepted_palette_phase"] = phase
                arrived = "FDPS field arrival event=47 cell=(6,6) actors=23"
                seen(arrived)
                seen("FDPS opening dialogue ")
                # The map sprites and the page arrow can take more than 3 s to share the recorded pose.
                wait_for_wgc_frame(folder, expected["event47-page-1"], 4.5, after_ms=answer_down,
                                   additional=[image for image, _ in pages["event47-page-1"]])
                controls.key("ENTER", fast=True)
                next_page = report["keys"][-1]["delivery"]
                assert int(next_page["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                seen("FDPS opening dialogue ", count=2)
                wait_for_wgc_frame(folder, expected["event47-page-2"], 4.5, after_ms=next_page["down_tick_ms"],
                                   additional=[image for image, _ in pages["event47-page-2"]])
            controls.key("ENTER", fast=True)
            text = seen("FDPS field event dialogue finished")
            report["system_menu"] = system_menu_copies(text)
            assert "FDPS field system menu opening palette=3\n" in text
            assert "FDPS field menu choice=1 palette=4\n" in text
            assert re.search(r"FDPS field system menu input choice=1 confirm=1 .* palette=6$", text, re.MULTILINE)
            copies_us = panel_copies(text, "open")
            question = re.search(r"FDPS march question written_us=(\d+)", text)
            assert question and report["system_menu"]["restored_us"] < copies_us[0] < copies_us[-1] < int(question[1])
            question_us = int(question[1])
            report["march_panel"] = {"open_copies_us": copies_us, "question_us": question_us}
            if panel_timing:
                native_panel = panel_timing[0]
                native_copies = [row["guest_ms"] for row in native_panel["frames"]]
                native_copies.append(native_panel["handoff"]["full_copy"]["guest_ms"])
                assert len(native_copies) == 7
                native_question = native_panel["handoff"]["question_done"]["guest_ms"]
                native_us = [round((time_ms - native_copies[0]) * 1000)
                             for time_ms in (*native_copies, native_question)]
                sdl_us = [copy - copies_us[0] for copy in (*copies_us, question_us)]
                report["march_panel"]["opening_us"] = {"original": native_us, "sdl": sdl_us}
                assert all(abs(original - actual) <= 120 for original, actual in zip(native_us, sdl_us)), (
                    report["march_panel"]["opening_us"]
                )
            close_copies_us = panel_copies(text, "close")
            assert question_us < close_copies_us[0], close_copies_us
            report["march_panel"]["close_copies_us"] = close_copies_us
            reply = re.search(r"FDPS march reply written_us=(\d+)", text)
            close_base = re.search(r"FDPS march close base .* start_us=(\d+) map_end_us=(\d+) ready_us=(\d+)", text)
            close_blend = re.search(r"FDPS march first close blend start_us=(\d+)", text)
            assert reply and close_base and close_blend, "Missing the march close handoff timing"
            reply_us = int(reply[1])
            close_start_us, map_end_us, close_ready_us = map(int, close_base.groups())
            assert question_us < reply_us < close_start_us < map_end_us
            if reply_timing:
                handoff = reply_timing["handoff"]
                native_delay_us = round(1000 * (handoff["close"]["guest_ms"] - handoff["delay"]["guest_ms"]))
                hold_us = close_start_us - reply_us
                report["march_panel"]["reply_hold_us"] = {"original": native_delay_us, "sdl": hold_us}
                assert abs(hold_us - native_delay_us) <= 35, report["march_panel"]["reply_hold_us"]
                print(f"March reply hold: original {native_delay_us} us, SDL {hold_us} us", flush=True)
            # sub_20820 @0x20854 through @0x2092f: event 47 needs 6253 us to prepare the first blend.
            blend_us = int(close_blend[1])
            prepare_us = blend_us - map_end_us
            report["march_panel"]["close_prepare_us"] = {"original": 6253, "sdl": prepare_us}
            assert map_end_us < close_ready_us == blend_us < close_copies_us[0]
            assert abs(prepare_us - 6253) <= 35, report["march_panel"]["close_prepare_us"]
            print(f"March close preparation: original 6253 us, SDL {prepare_us} us", flush=True)
            before, after = text.split(arrived, maxsplit=1)
            if close_walk_timing:
                walk_times = close_walk_timing["sample_us_from_accept"]
                walk = before[before.index("FDPS march panel close frame=6"):]
                sdl_walk = [tuple(map(int, frame)) for frame in re.findall(
                    r"FDPS field round raster .*?start_us=(\d+) ready_us=\d+ copy_us=(\d+)", walk)]
                assert len(sdl_walk) == 6, sdl_walk
                last_close = walk_times["close-final-copied"]
                original = [(walk_times[f"walk-{i}-draw"] - last_close,
                             walk_times[f"walk-{i}-copied"] - last_close)
                            for i in range(len(sdl_walk))]
                actual = [(draw - close_copies_us[-1], copy - close_copies_us[-1]) for draw, copy in sdl_walk]
                report["march_walk_us"] = {"original": original, "sdl": actual}
                assert all(abs(draw - sdl_draw) <= 100 and abs(copy - sdl_copy) <= 100
                           for (draw, copy), (sdl_draw, sdl_copy) in zip(original, actual, strict=True)), (
                    report["march_walk_us"]
                )
                print(f"First march draw after close: original {original[0][0]:.1f} us, SDL {actual[0][0]} us; "
                      f"{len(actual)} walk copies checked", flush=True)
            ok &= check_first_field(folder, record, march_down, text)
            # The key is queued during the raster. Its confirmation copy is still visible before the reply and close.
            ok &= check(name, folder, record, start=march_down, end=answer_down + 100)
            for name in names[3:6]:
                ok &= check(name, folder, record, start=answer_down, end=next_page["down_tick_ms"])
            ok &= check(names[6], folder, record, start=next_page["down_tick_ms"])
            event = after[:after.index("FDPS opening dialogue ")]
            held = [int(n) for n in re.findall(r"FDPS field focus frame=(\d+)", event) if int(n) > 1]
            assert held == list(range(2, 14)) * 2, held
            focus = re.findall(r"FDPS field focus frame=\d+ clock=\d+ palette=(\d+).*?camera=\((-?\d+),(-?\d+)\)", event)
            report["focus_frames"] = [(int(p), [int(x), int(y)]) for p, x, y in focus]
            assert report["focus_frames"] == native_focus, report["focus_frames"]
            last_copy = int(re.findall(r"FDPS field round raster .*?copy_us=(\d+)", before)[-1])
            renders = [tuple(map(int, match)) for match in re.findall(
                r"FDPS field round raster .*?start_us=(\d+) ready_us=(\d+) copy_us=(\d+)", event)]
            assert len(renders) == len(native_focus), renders
            first_draw, _, first_copy = renders[0]
            reference_world = timing["world"]
            gaps = [(row["label"], 1000 * (row["begin"]["guest_ms"] - previous["ready"]["guest_ms"]),
                     start - copy) for previous, row, (_, _, copy), (start, _, _) in
                    zip(reference_world, reference_world[1:], renders, renders[1:])]
            report["focus_draw_gaps_us"] = gaps
            assert all(abs(original - actual) <= 1.5 for _, original, actual in gaps), gaps
            print(f"Event 47 camera updates: {len(gaps)} original redraw intervals matched", flush=True)
            if raster_timing:
                rasters_by_phase = {row["begin"]["palette"]: (row, ready - start)
                                    for row, (start, ready, _) in zip(reference_world, renders, strict=True)}
                duration = report["focus_raster_us"] = []
                for sample in raster_timing["world"]:
                    begin = sample["begin"]
                    row, actual = rasters_by_phase[begin["palette"]]
                    assert row["begin"]["camera"] == begin["camera"]
                    native_us = round(1000 * (sample["raster_end"]["guest_ms"] - begin["guest_ms"]))
                    duration.append((row["label"], native_us, actual))
                assert len(duration) == 6 and all(abs(original - actual) <= 120 for _, original, actual in duration), duration
                print(f"Event 47 hidden-HUD drawing: {len(duration)} original raster durations matched", flush=True)
            report["spawn_delay_us"] = {"original": native_spawn_us, "sdl": first_draw - last_copy}
            assert native_spawn_us <= first_draw - last_copy <= native_spawn_us + 100, report["spawn_delay_us"]
            original_pan = timing["world"][0]
            native_pan_us = round((original_pan["copy"]["guest_ms"] - original_pan["begin"]["guest_ms"]) * 1000)
            report["first_pan_copy_us"] = {"original": native_pan_us, "sdl": first_copy - first_draw}
            # The first panorama reaches the retrace after the one that starts while sprites are still drawing.
            assert abs(native_pan_us - (first_copy - first_draw)) <= 500, report["first_pan_copy_us"]
            colors = [int(p) for p in re.findall(r"FDPS opening dialogue \S+ palette=(\d+)", text)]
            assert colors == [row["palette"] for row in timing["dialogue"]], colors
            if dialogue_timing:
                from_native = dialogue_timing["dialogue_entry"]["guest_ms"]
                to_native = next(row["guest_ms"] for row in dialogue_timing["preamble"] if row["label"] == "map-entry")
                first_dialogue = re.search(r"FDPS dialogue raster .*?start=(\d+)", after)
                assert first_dialogue
                last_focus = int(re.findall(r"FDPS field round raster .*?copy_us=(\d+)", event)[-1])
                native_us = round(1000 * (to_native - from_native))
                sdl_us = round(int(first_dialogue[1]) / 1000) - last_focus
                report["first_dialogue_start_us"] = {"original": native_us, "sdl": sdl_us}
                assert abs(native_us - sdl_us) <= 250, report["first_dialogue_start_us"]
                print(f"Event 47 first dialogue redraw: original {native_us} us, SDL {sdl_us} us", flush=True)
            assert text.count(arrived) == 1 and save.read_bytes() == initial
            assert ok, "Event 47 has Windows pixel differences"
        verify(sources)
        report["passed"] = True
    finally:
        if save.is_file() and save.read_bytes() == initial:
            save.unlink()
        if report["passed"]:
            for name, record in report["series"].items():
                folder = (work / f"{name}-series").resolve(strict=True)
                assert folder.parent == work
                for row in record["frames"]:
                    (folder / row["file"]).unlink()
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)
    print("Event 47: seven pixel-exact checkpoints, 37 focus frames, CD2 tracks 02 and 14", flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve(strict=index != 2) for index, arg in enumerate(sys.argv[1:])))
