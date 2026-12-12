"""Trigger recorded original turn events through the Windows battlefield menu."""
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time
from zlib import crc32

from PIL import Image, ImageChops

from launcher_windows_test import ROOT
from fdps.index_inputs import archived_entries
from fd2_app_mix_capture import fact
from fd2_windows_job import owned_job_required
from fdps_window_support import capture_series, check_fmv_audio_source, skip_opening, wait_for_wgc_frame
from fdps_reference_art_phases import (
    DIALOGUE_COPY, confirmation_buttons, confirmation_indices, confirmation_rgb_poses, dialogue_arrow,
    dialogue_rgb_variants, dialogue_variants,
    loss_frame_planes, map02_dialogue_palette, map21_focus_planes, map21_last_reinforcement_page, match_phase_images,
    observed_dialogue, observed_field, phase_planes, stationary_shadows, type_two_art,
    type_two_cells,
)
from fdps_reference_cd2_field_window import SIZE, indexed_pixels
from fdps_reference_defeat_window import reference_entries
from fdps_reference_first_victory_window import compare_checkpoint, reference_frames, reference_rgb
from fdps_reference_palette import indexed_frame, original_vga_plane, terrain_palette
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


CASES = {
    0: (2, "0x36bb0", ((3, 10, 14),)),
    3: (1, "0x36d00", ((10, 29, 29),)),
    5: (2, "0x36f10", ((22, 10, 54),)),
    6: (3, "0x36f70", ((3, 26, 26), (5, 26, 33))),
    9: (6, "0x37250", ((2, 9, 9),)),
    10: (7, "0x372d0", ((1, 19, 19), (3, 19, 20), (4, 20, 20), (10, 19, 23), (12, 19, 28))),
    14: (8, "0x37730", ((15, 32, 38),)),
    17: (10, "0x378f0", ((4, 26, 42), (7, 42, 58))),
    19: (13, "0x37a50", ((6, 29, 46),)),
    23: (15, "0x38020", ((5, 35, 35), (15, 35, 35))),
    24: (16, "0x38110", ((8, 33, 39), (9, 33, 34))),
    25: (17, "0x38150", ((4, 28, 32), (13, 60, 75))),
    26: (18, "0x38180", ((6, 54, 55),)),
    36: (23, "0x38cc0", ((5, 21, 30), (7, 21, 22), (8, 21, 21), (10, 21, 48), (13, 21, 30), (15, 21, 36))),
    40: (25, "0x39190", ((4, 80, 80),)),
}
ORDERED_CASES = {15: (9, "0x37780"), 31: (21, "0x384e0"), 34: (22, "0x38a30")}
MAP22_CAMERA = (120, 288)
MAP23_CAMERA = (384, 48)
MAP02_DIALOGUE_CAMERA = {"cell-fragment-18-page-1": (96, 72), "cell-fragment-18-page-2": (96, 72),
                         "cell-fragment-18-page-3": (360, 264), "fragment-19-page-1": (96, 72),
                         "fragment-19-page-2": (96, 72), "fragment-20-page-1": (408, 216),
                         "fragment-20-page-2": (408, 216), "fragment-23-page-1": (96, 72)}
MAP21_FOCUS_CAMERA = {(0, 96): (0, 72), (432, 96): (216, 72), (432, 504): (216, 360)}


def run(app, driver, artifacts, install, cd1, cd2, recording, event, only_turn=None):
    ordered = event in ORDERED_CASES
    if ordered:
        assert only_turn is not None
        stage, handler = ORDERED_CASES[event]
        evidence = (recording / f"turn{only_turn}").resolve(strict=True)
        assert evidence.parent == recording
        original = json.loads((evidence / "report.json").read_bytes())["event"]
        cases = ((only_turn, *original["records"]),)
    else:
        stage, handler, cases = CASES[event]
    disc = 2 if stage >= 18 else 1
    map02 = stage == 2
    map07 = stage == 7
    protected = (install, cd1, cd2, recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    sources = [(install / name, entry) for name, entry in identity["installation"].items()
               if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    sources.append((cd1 / "PACK.VFS", identity["disc"]["1"]["pack"]))
    inserted = cd2 if disc == 2 else cd1
    if disc == 2:
        sources.append((cd2 / "PACK.VFS", identity["disc"]["2"]["pack"]))
        sources.extend((path, fact(path)) for path in (cd2 / "FD1.VID", cd2 / "FD1.AUD", cd2 / "audio/track02.ogg"))
    verify(sources)
    executable = (install / "FDPS.EXE").read_bytes() if map02 or event in (31, 34, 36) else b""
    buttons, button_dac, arrow, tiles = [], None, None, []
    if map02 or event in (6, 10, 24, 25, 31, 34, 36):
        data = (install / "MISC.VFS").read_bytes()
        misc = dict(archived_entries(data, "MISC.VFS", ".CEL"))
        arrow = dialogue_arrow(misc)
        if map02:
            map02_dac = dict(archived_entries(data, "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
        if event in (6, 24, 25, 31, 34, 36):
            buttons = confirmation_buttons(misc)
        if event == 24:
            button_dac = dict(archived_entries(data, "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
        if stage == 22:
            tiles = type_two_cells(install, stage, MAP22_CAMERA, ((10, 19), (11, 19), (12, 19)))
        elif stage == 23:
            tiles = type_two_cells(install, stage, MAP23_CAMERA, ((16, 2),))
    focus_art = type_two_art(install, stage) if event == 31 else None
    artifacts.mkdir(parents=True, exist_ok=True)

    assert only_turn is None or any(case[0] == only_turn for case in cases)
    mismatches = {}
    for index, (turn, before, count) in enumerate(cases):
        if only_turn is not None and turn != only_turn:
            continue
        reference = recording / f"turn{turn}" if index or ordered or event in (6, 10, 36) else recording
        reference = reference.resolve(strict=True)
        assert reference.is_relative_to(recording)
        receipt = reference / "report.json"
        native = json.loads(receipt.read_bytes())
        dual_focus = event == 19 or (event == 17 and turn == 7)
        side = 2 if event in (19, 26) or (event in (34, 36) and turn == 7) else 0
        expected_event = dict(turn=turn, side=side, code=event)
        if map07:
            assert native["fixture"]["stage"] == stage and native["fixture"]["turn_fixture"] == turn
        else:
            expected_event["stage"] = stage
        if event not in (10, 36):
            expected_event["handler"] = handler
        assert native["passed"] and all(native["event"][key] == value for key, value in expected_event.items())
        effect_records = native["event"]["actors" if map02 else "counts" if map07 else "records"]
        assert effect_records[0] == before and effect_records[-1] == count
        assert len(effect_records) == (3 if event in (17, 19, 36) else 2)
        during = effect_records[1]
        script = turn - 2 if map07 and turn in (3, 4) else 0
        if script:
            during = before
        page_count = native["event"].get("dialogue_pages", 0) if event == 36 else native["event"].get("pages", 0)
        group_after = native["event"]["groups"][1] if event == 36 else 0
        event_focus = event == 6 and turn == 5
        if event == 3:
            assert page_count == 0 and native["event"]["changed_record_bytes"] == [
                [slot, 52, 2, 0] for slot in (8, 9, 13, 17, 19, 20, 21)]
        if event == 6:
            assert (native["event"]["dialogue_fragment"], page_count) == ((24, 1) if event_focus else (23, 3))
        if event == 14:
            assert page_count == 1 and native["event"]["dialogue_fragment"] == 23
        if event == 17:
            assert page_count == 1 and native["event"]["dialogue_fragment"] == 15
            assert native["event"]["group"] == (5 if turn == 4 else 4)
        if event == 26:
            assert page_count == 4 and native["event"]["changed_record_bytes"] == []
        focus_frames = {}
        if dual_focus:
            if event == 19:
                assert page_count == 1 and native["event"]["dialogue_fragment"] == 17
                assert native["event"]["group"] == 4
            focus = native["event"]["focuses"]
            slots = [52, 44] if event == 17 else [36, 42]
            assert [step["slot"] for step in focus] == slots and all(len(step["hold"]) == 12 for step in focus)
            for index in range(2):
                for frame in (0, 6, 11):
                    name = f"focus-{index}-{frame:02d}"
                    focus_frames[name] = reference / "event-focus-series" / native["focus_matches"][name]
        if event == 40:
            assert page_count == 1 and native["event"]["dialogue_fragment"] == 22
            assert native["event"]["changed_record_bytes"] == [[slot, 52, 2, 0] for slot in range(26, 46)]
        cell_frames = {}
        if map02:
            event_sequence = native["event"]["fragments"]
            expected_sequence = ([{"fragment": 19, "pages": 2, "actors": before},
                                  {"fragment": 20, "pages": 4, "actors": count}] if event == 0 else
                                 [{"fragment": 23, "pages": 1, "actors": before}])
            assert event_sequence == expected_sequence
            assert native["event"]["result"] == int(event == 5)
            during, group_after = before, native["event"]["group"]
            page_count = sum(step["pages"] for step in event_sequence)
            cell_path = reference / "arrival"
            cell_receipt = cell_path / "report.json"
            cell = json.loads(cell_receipt.read_bytes())
            assert cell["passed"] and cell["fixture"] == native["fixture"]
            assert cell["cell"] == {"entry": "0x36c70", "caller": "0x14d2e", "actor": 0,
                                   "count": 5, "flags": [0, 0], "landing": [26, 16],
                                   "pages": 3, "spawned": before}
            cell_frames = {name: path for name, path in reference_frames(cell_path, cell).items()
                           if name.startswith("cell-fragment-18-page-")}
            assert list(cell_frames) == [f"cell-fragment-18-page-{i}" for i in range(1, 4)]
        expected_keys = ["ESC", "ENTER", "DOWN", "DOWN", "ENTER"]
        cursor_keys = ["RIGHT"] if map07 and turn == 4 else []
        if ordered:
            cursor_keys = native["event"].get("cursor_inputs", [])
            assert all(key in {"LEFT", "RIGHT", "UP", "DOWN"} for key in cursor_keys), cursor_keys
        expected_keys += cursor_keys + ["ENTER", "LEFT", "ENTER", "ENTER"]
        assert [row["key"] for row in native["inputs"]] == expected_keys + ["ENTER"] * page_count
        frames = reference_frames(reference, native)
        prefix = "event-trigger" if event in (3, 25, 26) else "trigger"
        field_frame, confirm_frame = f"{prefix}-field", f"{prefix}-confirm"
        page_prefix = "event-dialogue" if event in (26, 36) else "event-page"
        page_frames = [f"{page_prefix}-{page}" for page in range(1, page_count + 1)]
        if map07:
            field_frame, confirm_frame = "trigger-event-field", "trigger-event-confirm"
            page_frames = [f"turn-{turn}-first-page"]
            assert page_count == {1: 1, 3: 2, 4: 2, 10: 3, 12: 3}[turn]
        if map02:
            page_frames = [f"fragment-{step['fragment']}-page-{page}" for step in event_sequence
                           for page in range(1, step["pages"] + 1)]
        ordered_focus, focus_cameras = {}, {}
        if ordered:
            preceding_pages = 0
            for i, step in enumerate(native["event"]["steps"]):
                if step["call"] == "0x2d7c0":
                    name = f"event-focus-{i}"
                    focus_frames[name] = frames[name]
                    ordered_focus.setdefault(preceding_pages, []).append(name)
                    if focus_art:
                        focus_cameras[name] = MAP21_FOCUS_CAMERA[tuple(step["args"])]
                preceding_pages += step.get("pages", 0)
            assert preceding_pages == page_count
            first_step = native["event"]["steps"][0] if native["event"]["steps"] else None
            if first_step and first_step["call"] == "0x23830":
                during = native["event"]["steps"][1]["actors"] if len(native["event"]["steps"]) > 1 else count
            else:
                during = before if page_frames else count
        assert set(frames) == {"title", field_frame, confirm_frame, *page_frames, *(focus_frames if ordered else ())}
        sums_root = recording if map07 else reference
        sums = {}
        for line in (sums_root / "SHA256SUMS").read_text(encoding="ascii").splitlines():
            digest, name = line.split("  ", 1)
            path = sums_root / name
            if path.is_relative_to(reference):
                sums[path.relative_to(reference).as_posix()] = digest
        fixture = reference / "dos/FDE.SAV"
        cd_trace = reference / ("dosbox.log" if ordered or event in (3, 10, 26, 36) else "cd-tracks.txt")
        files = [receipt, fixture, *frames.values()]
        indexed_pages = {}
        if event == 36:
            indexed_pages = {name: reference / "indexed" / f"{name}.vga" for name in page_frames}
        elif event in (31, 34) or (event == 6 and turn == 3):
            indexed_pages = {row["name"]: reference / f"{row['name']}-{row['guest_sample']}.vga"
                             for row in native["checkpoints"] if row.get("name") in page_frames}
            assert set(indexed_pages) == set(page_frames)
        map07_shadows = None
        if map07 and turn == 12:
            indexed_pages[page_frames[0]] = reference / "turn-12-first-page-0.vga"
            map07_shadows = reference / "EVENT-BEFORE-ACTORS.BIN"
            files.append(map07_shadows)
        map21_actors = None
        if event == 31 and turn == 5:
            step = native["event"]["steps"][4]
            assert (step["call"], step["args"], step["actors"], step["pages"]) == ("0x1ff60", [15], 40, 9)
            map21_actors = reference / "EVENT-STEP-4-ACTORS.BIN"
            files.append(map21_actors)
        files.extend(indexed_pages.values())
        indexed_confirm = None
        indexed_field = None
        indexed_focus = {}
        if buttons and button_dac is None:
            sample = next(row["guest_sample"] for row in native["checkpoints"] if row.get("name") == confirm_frame)
            indexed_confirm = (reference / "indexed" / f"{confirm_frame}.vga" if event == 36
                               else reference / f"{confirm_frame}-{sample}.vga")
            files.append(indexed_confirm)
        if stage == 22:
            sample = next(row["guest_sample"] for row in native["checkpoints"] if row.get("name") == field_frame)
            indexed_field = reference / f"{field_frame}-{sample}.vga"
            files.append(indexed_field)
        if event == 31:
            indexed_focus = {row["name"]: reference / f"{row['name']}-{row['guest_sample']}.vga"
                             for row in native["checkpoints"] if row.get("name") in focus_frames}
            files.extend(indexed_focus.values())
        if focus_frames and not ordered:
            files.extend(focus_frames.values())
            frames.update(focus_frames)
        if cell_frames:
            files += [cell_receipt, *cell_frames.values()]
            sums.update({f"arrival/{name}": digest for digest, name in
                         (line.split("  ", 1) for line in (cell_path / "SHA256SUMS").read_text("ascii").splitlines())})
            frames.update(cell_frames)
            page_frames = [*cell_frames, *page_frames]
            page_count += len(cell_frames)
        check_dispatch = ordered or event in (3, 6, 10, 17, 19, 26, 36, 40)
        if check_dispatch:
            dispatch = reference / "EVENT-HANDLER.BIN"
            files.append(dispatch)
        if event != 25:
            files.append(cd_trace)
        initial_frame = event == 23 and index == 0
        if initial_frame:
            proof = reference / "field-workspace"
            frames["initial-resume"] = proof / "initial-wgc.png"
            initial_receipt = proof / "initial-receipt.json"
            initial_vga = proof / "initial-vga.bin"
            sums.update({f"field-workspace/{name}": digest for digest, name in
                         (line.split("  ", 1) for line in (proof / "SHA256SUMS").read_text(encoding="ascii").splitlines())})
            files += [frames["initial-resume"], initial_receipt, initial_vga]
        witnessed = [(file, {"size": file.stat().st_size, "sha256": sums[file.relative_to(reference).as_posix()]})
                     for file in files]
        assert all(file.resolve(strict=True).is_relative_to(reference) for file, _ in witnessed)
        loss_variants = None
        if event == 5:
            loss_path = (reference / "defeat-handoff").resolve(strict=True)
            assert loss_path.parent == reference
            loss_receipt = loss_path / "report.json"
            loss = json.loads(loss_receipt.read_bytes())
            assert loss["passed"] and loss["fixture"] == native["fixture"]
            assert loss["result_handoff"] == {"first_site": "0x29389", "eax": 1, "result": 1, "stage": 2,
                                              "next_site": "0x2938e", "replay_audio": "CD1/FD1.AUD"}
            latches = reference / "render-latches"
            actors_path = loss_path / "LOSS-ENTRY-ACTORS.BIN"
            backdrop, first_frame = (latches / name for name in ("loss-backdrop.vga", "game-over-first.vga"))
            frames["game-over"] = latches / "game-over-first-1-wgc.png"
            frames["loss-wait"] = loss_path / "loss-wait-wgc.png"
            frames["returned-title"] = frames["title"]
            witnessed.extend(reference_entries(loss_path, (loss_receipt, actors_path, frames["loss-wait"])))
            witnessed.extend(reference_entries(latches, (backdrop, first_frame, frames["game-over"])))
        verify(witnessed)
        if event == 5:
            loss_dac, plane = original_vga_plane(first_frame.read_bytes(), reference_rgb(frames["game-over"]))
            raw = backdrop.read_bytes()
            assert len(raw) == 768 + 320 * 200 and raw[:768] == loss_dac
            loss_variants = {crc32(pixels): (pixels, phases)
                             for pixels, phases in loss_frame_planes(install, raw[768:], plane, actors_path.read_bytes())}
        if map07_shadows:
            actors = map07_shadows.read_bytes()
            assert len(actors) >= 9 * 80
            for slot, cell in ((5, (3, 12)), (8, (2, 12))):
                record = actors[slot * 80:(slot + 1) * 80]
                assert tuple(record[:2]) == cell and record[3:8] == bytes((0, 0, 0, 0, 93))
                assert not any(record[0x22:0x28])
        if check_dispatch:
            offset = int(handler, 16) - 0x10000
            assert int.from_bytes(dispatch.read_bytes(), "little") == native["object_bases"]["1"] + offset
        if initial_frame:
            original = json.loads(initial_receipt.read_bytes())
            assert original["passed"] and (original["stage"], original["turn"]) == (stage, turn)
            assert original["fixture_sha256"] == sums["dos/FDE.SAV"] and original["wgc"]["resume"]["cleaned"]
            assert [row["key"] for row in original["inputs"]] == ["ESC", "ENTER", "DOWN", "DOWN", "ENTER"]
            with Image.open(frames["initial-resume"]) as shot:
                initial_pixels = shot.convert("RGB")
            assert initial_pixels.size == SIZE and initial_pixels.tobytes() == indexed_pixels(initial_vga)
        tracks = [2]
        battle_tracks = []
        if event != 25:
            tracks = [int(track) for track in re.findall(r"^CDROM: Playing track # (\d+)\b",
                                                       cd_trace.read_text(encoding="utf-8", errors="replace"),
                                                       re.MULTILINE)]
            assert len(tracks) >= 2 and tracks[0] == 2, tracks
            if disc == 2:
                battle_tracks = tracks[1:]
                if not ordered:
                    expected_tracks = [2, 13] if event == 40 else [7, 8, 7] if side == 2 else [7, 8]
                    assert battle_tracks == expected_tracks, tracks
            elif not ordered and not map02 and event not in (3, 6, 10, 19):
                tracks = tracks[:2]
        if event == 3:
            assert tracks == [2, 14, 7]
        if map02 or event == 6:
            assert tracks == ([2, 14, 7] if event in (0, 6) else [2, 14])
        if map07:
            assert tracks == [2, 15, 19]
        check_audio = ordered or event in (3, 6, 10, 19, 26, 40)
        if check_audio or map02 or event == 17:
            audio_paths = (inserted / "FD1.AUD", *(inserted / f"audio/track{n:02d}.ogg" for n in dict.fromkeys(tracks)))
            audio_sources = [(path, fact(path)) for path in audio_paths]
            verify(audio_sources)
            sources.extend(audio_sources)

        work = Path(tempfile.mkdtemp(prefix=f"turn-{turn}-", dir=artifacts)).resolve(strict=True)
        assert work.parent == artifacts and not any(work.is_relative_to(path) for path in protected)
        save, config, log = (work / name for name in ("FDE.SAV", "reference.cfg", "run.log"))
        initial = fixture.read_bytes()
        save.write_bytes(initial)
        config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                          encoding="utf-8")
        env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
        env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
                   SDL_LOGGING="app=trace,audio=debug", SDL_PREFERRED_LOCALES="zh_CN")
        report = {"turn": turn, "fixture": fact(fixture), "starting_disc": disc, "passed": False,
                  "processes": [], "keys": [], "checkpoints": [], "series": {}}
        captures = []
        page_palettes = {}
        complete = f"FDPS field turn event={event} completed actors={count}"
        command = [str(app), "--config", str(config)]
        if disc == 2:
            command += ["--insert-disc", "2"]

        def seen(message, timeout=12, count=1):
            deadline = time.monotonic() + timeout
            while process.poll() is None and time.monotonic() < deadline:
                occurrences = log.read_text(encoding="utf-8").count(message)
                if occurrences >= count:
                    return occurrences
                time.sleep(.025)
            raise AssertionError(f"Missing game response {message!r}")

        def dialogue_pixels(name, number):
            original = reference_rgb(frames[name])
            camera = MAP02_DIALOGUE_CAMERA.get(name) if map02 else None
            if name not in indexed_pages and camera is None:
                return original, dialogue_rgb_variants(original, map02_dac, arrow) if map02 else ()
            phases = re.findall(r"^FDPS opening dialogue 0x[0-9a-f]+ palette=(\d+)$",
                                log.read_text(encoding="utf-8"), re.MULTILINE)
            assert len(phases) == number, phases
            if camera is not None:
                image, page_palettes[name] = map02_dialogue_palette(install, executable, original, camera, int(phases[-1]))
                return image, dialogue_rgb_variants(image, map02_dac, arrow)
            # sub_203D0 draws these pages with the terrain DAC left by the field.
            dac, plane = original_vga_plane(indexed_pages[name].read_bytes(), original)
            colors, palette = terrain_palette(executable, dac, stage, int(phases[-1]))
            page_palettes[name] = palette
            patches = tiles if stage == 23 else ()
            if event == 36 and turn == 15 and name == "event-dialogue-2":
                # 第 2 页上沿同时保留 MAP23 相邻两格的二型地形动画。
                patches = type_two_cells(install, stage, MAP23_CAMERA, ((16, 2), (17, 2)))
            backdrops = ()
            if map07_shadows:
                shadows = stationary_shadows(install, misc, dac, plane, 7, (0, 288), ((3, 12, 1117), (2, 12, 1117)))
                backdrops = [(pixels, dict(shadow=phase)) for phase, pixels in phase_planes(plane, shadows)]
            elif map21_actors and name == "event-page-14":
                backdrops = map21_last_reinforcement_page(install, plane, map21_actors.read_bytes())
            return indexed_frame(plane, colors), dialogue_variants(plane, colors, arrow, patches, backdrops)

        def wait_dialogue(folder, expected, after, timeout, variants):
            if not indexed_pages:
                return wait_for_wgc_frame(folder, expected, timeout, after_ms=after,
                                          additional=tuple(image for image, _ in variants))

            begin = log.read_text(encoding="utf-8").rindex("FDPS opening dialogue ")
            next_check = 0.0

            def page_ending():
                nonlocal next_check
                now = time.monotonic()
                if now < next_check:
                    return False
                next_check = now + .075
                page = log.read_text(encoding="utf-8")[begin:]
                # Each sub_203D0 copy counts toward the 100-draw auto-advance limit.
                # Leave eight draws for WGC shutdown and the next background key.
                return page.count("FDPS dialogue raster ") >= 92 or page.count("FDPS opening dialogue ") > 1

            return wait_for_wgc_frame(folder, expected, 7.25, after_ms=after, stop=page_ending,
                                      additional=tuple(image for image, _ in variants))

        def dialogue_check(name, number, image, variants, paths):
            if variants:
                page_log = log.read_text(encoding="utf-8").split("FDPS opening dialogue ")[number]
                if map02:
                    camera = MAP02_DIALOGUE_CAMERA.get(name)
                    phases = {(int(used) // 3) & 3 for used, x, y, _ in DIALOGUE_COPY.findall(page_log)
                              if camera is None or (int(x), int(y)) == camera}
                    assert phases, camera
                    matched = match_phase_images(paths, [(pixels, art) for pixels, art in variants if art["arrow"] in phases])
                else:
                    camera = (0, 288) if map07_shadows else MAP23_CAMERA if stage == 23 else None
                    if map21_actors and name == "event-page-14":
                        camera = (144, 168)
                    matched = observed_dialogue(paths, variants, page_log, camera)
                if matched:
                    path, image, phases = matched
                    page_palettes.setdefault(name, {}).update(phases)
                    paths = [path]
            return name, image, paths

        def focus_check(name, image, paths):
            if name in indexed_focus:
                dac, plane = original_vga_plane(indexed_focus[name].read_bytes(), image)
                camera = focus_cameras[name]
                variants = {crc32(variant): (variant, art) for variant, art in map21_focus_planes(focus_art, camera, plane)}
                matched = observed_field(dac, variants, executable, stage,
                                         log.read_text(encoding="utf-8"), paths, "event-focus", camera)
                if matched:
                    path, image, phases = matched
                    page_palettes[name] = phases
                    paths = [path]
            return name, image, paths

        def compare(name, enter=False, dialogue_page=0):
            expected = initial_pixels if enter else None if dialogue_page else reference_rgb(frames[name])
            field_planes, alternatives = None, ()
            if name == field_frame and indexed_field:
                field_dac, plane = original_vga_plane(indexed_field.read_bytes(), expected)
                field_planes = phase_planes(plane, tiles)
                alternatives = tuple(indexed_frame(plane, field_dac) for _, plane in field_planes)
            record = report["series"][name] = {}
            after = 0
            # 空闲画面最多等一个完整叠加周期，找到像素一致的帧便立即进入下一步。
            timeout = 2.55
            if name == field_frame:
                if map02:
                    timeout = 9.75
                elif event == 36:
                    timeout = 7.25
            elif event == 26 and dialogue_page:
                # sub_203D0 读取上次等待时钟画翻页箭头，sub_2CDA0 独立推进场上单位步态。
                # 等待两种相位同时到达参考帧，像素一致即可提前结束采集。
                timeout = 7.25
            with capture_series(controls, name, record, size=SIZE, interval_ms=8, max_ms=45000 if map02 else 18000,
                                frame_limit=2500 if map02 else 600) as folder:
                if enter or dialogue_page:
                    if dialogue_page:
                        assert log.read_text(encoding="utf-8").count("FDPS opening dialogue ") == dialogue_page - 1
                    controls.key("ENTER", fast=True)
                    record["delivery"] = delivery = report["keys"][-1]["delivery"]
                    assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                    after = delivery["down_tick_ms"]
                if dialogue_page:
                    assert seen("FDPS opening dialogue ", timeout=35 if map02 else 12,
                                count=dialogue_page) == dialogue_page
                    expected, variants = dialogue_pixels(name, dialogue_page)
                if dialogue_page:
                    wait_dialogue(folder, expected, after, timeout, variants)
                else:
                    wait_for_wgc_frame(folder, expected, timeout, after_ms=after, additional=alternatives)
            paths = [folder / row["file"] for row in record["frames"] if row["arrival_tick_ms"] >= after]
            if dialogue_page:
                checks = [dialogue_check(name, dialogue_page, expected, variants, paths)]
                checks.extend(focus_check(focus, reference_rgb(frames[focus]), paths)
                              for focus in ordered_focus.get(dialogue_page - 1, ()))
            else:
                if field_planes:
                    match = observed_field(field_dac, {crc32(plane): (plane, dict(tile=phase))
                                                       for phase, plane in field_planes}, executable, stage,
                                           log.read_text(encoding="utf-8"), paths, "free-field", MAP22_CAMERA)
                    if match:
                        path, expected, phases = match
                        page_palettes[name] = phases
                        paths = [path]
                checks = [(name, expected, paths)]
            captures.append((folder, record, checks))

        def confirm_march(effect):
            expected = reference_rgb(frames[confirm_frame])
            first_page = page_frames[0] if page_frames else None
            confirmation = confirmation_indices(indexed_confirm.read_bytes(), expected, buttons,
                                                tiles if stage == 22 else ()) if indexed_confirm else None
            alternatives = () if confirmation is None or event == 36 else tuple(
                indexed_frame(plane, confirmation[0]) for plane, _ in confirmation[1].values())
            button_images = confirmation_rgb_poses(expected, button_dac, buttons) if button_dac else ()
            if button_images:
                alternatives = tuple(image for image, _ in button_images)
            focus_pixels = {}
            for name, path in focus_frames.items():
                if ordered:
                    if name in ordered_focus.get(0, ()):
                        focus_pixels[name] = reference_rgb(path)
                    continue
                with Image.open(path) as frame:
                    assert frame.size == SIZE
                    focus_pixels[name] = frame.convert("RGB")
            record = report["series"][confirm_frame] = {}
            # 确认前就绪，连续保留至首个对白。不能在看到对白日志后才启动 WGC。
            long_round = event == 26 or (ordered and stage >= 21)
            with capture_series(controls, confirm_frame, record, size=SIZE, interval_ms=8,
                                max_ms=100000 if long_round else 57000, frame_limit=3500 if long_round else 2500) as folder:
                confirm_timeout = 7.25 if event == 36 else 3.5 if alternatives else 2.55
                record["confirmation_input_frame"] = wait_for_wgc_frame(
                    folder, expected, confirm_timeout, additional=alternatives)
                controls.key("ENTER", fast=True)
                record["delivery"] = delivery = report["keys"][-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                assert seen(effect, timeout=90 if long_round else 50 if dual_focus else 35) == 1
                if first_page:
                    assert seen("FDPS opening dialogue ") == 1
                    page_pixels, variants = dialogue_pixels(first_page, 1)
                    wait_dialogue(folder, page_pixels, delivery["down_tick_ms"], 2.55, variants)
                elif ordered:
                    seen(complete)
            before, after = [], []
            for row in record["frames"]:
                paths = before if row["arrival_tick_ms"] < delivery["down_tick_ms"] else after
                paths.append(folder / row["file"])
            if confirmation:
                matched = observed_field(*confirmation, executable, stage, log.read_text(encoding="utf-8"),
                                         before, "confirmation")
                if matched:
                    path, expected, phases = matched
                    before = [path]
                    record["confirmation_phases"] = phases
            elif button_images:
                output = log.read_text(encoding="utf-8")
                clocks = re.findall(r"^FDPS march confirmation copy .* choice_clock=(\d+)$", output, re.MULTILINE)
                poses = {(int(clock) // 3) & 3 for clock in clocks}
                matched = match_phase_images(before, [(image, art) for image, art in button_images if art["button"] in poses])
                if matched:
                    path, expected, record["confirmation_phases"] = matched
                    before = [path]
            checks = [(confirm_frame, expected, before)]
            checks.extend(focus_check(name, pixels, after) for name, pixels in focus_pixels.items())
            if first_page:
                checks.append(dialogue_check(first_page, 1, page_pixels, variants, after))
            captures.append((folder, record, checks))

        def finish_ordered():
            record = report["series"]["event-tail"] = {}
            with capture_series(controls, "event-tail", record, size=SIZE, interval_ms=8, max_ms=18000) as folder:
                controls.key("ENTER", fast=True)
                record["delivery"] = delivery = report["keys"][-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                seen(complete)
            paths = [folder / row["file"] for row in record["frames"]
                     if row["arrival_tick_ms"] >= delivery["down_tick_ms"]]
            captures.append((folder, record, [focus_check(name, reference_rgb(frames[name]), paths)
                                               for name in ordered_focus[page_count]]))

        def confirm_loss():
            record = report["series"]["game-over"] = {}
            names = ("game-over", "loss-wait")
            expected = [reference_rgb(frames[name]) for name in names]
            with capture_series(controls, "game-over", record, size=SIZE, interval_ms=8, max_ms=18000) as folder:
                controls.key("ENTER", fast=True)
                record["delivery"] = delivery = report["keys"][-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                seen("FDPS field defeat waits for key")
                wait_for_wgc_frame(folder, expected[-1], 1.0, after_ms=delivery["down_tick_ms"])
            paths = [folder / row["file"] for row in record["frames"] if row["arrival_tick_ms"] >= delivery["down_tick_ms"]]
            first = observed_field(loss_dac, loss_variants, executable, stage, log.read_text(encoding="utf-8"),
                                   paths, "loss-first", (96, 72))
            if first:
                path, expected[0], page_palettes[names[0]] = first
                first_paths = [path]
            else:
                first_paths = paths
            captures.append((folder, record, [(names[0], expected[0], first_paths), (names[1], expected[1], paths)]))

        try:
            with running(command, work, env, log, driver, report["processes"]) as process:
                controls = Capture(driver, process, work, report["keys"], startup_skip=False)
                skip_opening(controls, log)
                seen(f"FDPS CD source CD{disc}/02 {(inserted / 'audio/track02.ogg').as_posix()}")
                if check_audio or disc == 2 or map02 or event == 17:
                    report["opening_audio"] = check_fmv_audio_source(log, inserted / "FD1.AUD")
                compare("title")
                for key in ("DOWN", "DOWN"):
                    controls.key(key, fast=True)
                if initial_frame:
                    compare("initial-resume", enter=True)
                else:
                    controls.key("ENTER", fast=True)
                seen("FDPS first field ready")
                startup = log.read_text(encoding="utf-8")
                assert "FDPS disc prompt" not in startup
                entered_tracks = tracks[:2] if disc == 1 else [2, battle_tracks[0]]
                requested = re.findall(rf"FDPS CD source CD{disc}/(\d\d) ", startup)
                assert [int(track) for track in requested[:len(entered_tracks)]] == entered_tracks, requested
                report[f"cd{disc}_tracks"] = entered_tracks
                for key in cursor_keys:
                    controls.key(key, fast=True)
                compare(field_frame)
                for key, receipt in (("ENTER", "FDPS field system menu ready"), ("LEFT", "FDPS field menu choice=1"),
                                     ("ENTER", "FDPS field end turn asks")):
                    controls.key(key, fast=True)
                    seen(receipt)
                effect = f"FDPS field turn event={event} stage={stage} turn={turn} side={side} actors={during}"
                confirm_march("FDPS field arrival event=1 cell=(26,16) actors=5" if map02 else effect)
                report["event"] = effect
                if event_focus:
                    output = log.read_text(encoding="utf-8")
                    target = native["states"]["event-joined"]["units"][31]["cell"]
                    cursor = f"cursor=({24 * target[0]},{24 * target[1]})"
                    complete = next(line for line in output.splitlines()
                                    if "FDPS field turn event=6 finished camera=" in line)
                    held = [int(tick) for tick in re.findall(r"FDPS field focus frame=(\d+) ", output)]
                    assert complete.endswith(cursor) and held[-12:] == list(range(2, 14)), (complete, held)
                    assert output.index(effect) < output.index(complete) < output.index("FDPS opening dialogue ")
                    report["focus"] = {"target_slot": 31, "cell": target, "hold_frames": 12}
                if dual_focus:
                    output = log.read_text(encoding="utf-8")
                    focus_log = output.split(effect, 1)[1].split("FDPS opening dialogue ", 1)[0]
                    holds = re.findall(r"FDPS field focus frame=(\d+).*?camera=\((-?\d+),(-?\d+)\)", focus_log)
                    actual = [(int(tick), [int(x), int(y)]) for tick, x, y in holds if int(tick) > 1]
                    expected = [(tick, row["camera"]) for focus in native["event"]["focuses"]
                                for tick, row in enumerate(focus["hold"], 2)]
                    assert actual == expected, (actual, expected)
                for page, frame in enumerate(page_frames[1:], 2):
                    compare(frame, dialogue_page=page)
                for page in range(len(page_frames) + 1, page_count + 1):
                    controls.key("ENTER", fast=True)
                    assert seen("FDPS opening dialogue ", count=page) == page
                if page_frames:
                    assert log.read_text(encoding="utf-8").count("FDPS opening dialogue ") == page_count
                    if event == 5:
                        confirm_loss()
                    elif ordered and page_count in ordered_focus:
                        finish_ordered()
                    else:
                        controls.key("ENTER", fast=True)
                    seen("FDPS field event dialogue finished", count=len(event_sequence) + 1 if map02 else 1)
                    assert log.read_text(encoding="utf-8").count("FDPS opening dialogue ") == page_count
                assert log.read_text(encoding="utf-8").count(effect) == 1
                if ordered:
                    seen(complete)
                    if event == 31:
                        # sub_2D7C0 receives cursor coordinates. The frame separately verifies the viewport.
                        output = log.read_text(encoding="utf-8")
                        focus = re.findall(r"^FDPS field turn event=31 finished camera=\(-?\d+,-?\d+\)"
                                           r" cursor=\((\d+),(\d+)\)$", output, re.MULTILINE)
                        targets = [list(map(int, point)) for point in focus]
                        assert targets == [
                            step["args"] for step in native["event"]["steps"] if step["call"] == "0x2d7c0"]
                        event_log = output.split(effect, 1)[1].split(complete, 1)[0]
                        held = [int(tick) for tick in re.findall(r"FDPS field focus frame=(\d+) ", event_log)
                                if int(tick) > 1]
                        # sub_384E0 holds each target for twelve sub_2BEB0 calls.
                        assert held == list(range(2, 14)) * len(targets), held
                        report["focus_targets"] = targets
                        report["focus_hold_frames"] = len(held)
                if event == 26:
                    seen(f"FDPS field round ready turn={turn} ")
                if group_after:
                    seen(f"FDPS field event reinforcement group={group_after} actors={count}")
                if script:
                    seen(f"FDPS field event script={script} finished actors={count}")
                if map02:
                    if event == 0:
                        seen("FDPS CD source CD1/07 ")
                    output = log.read_text(encoding="utf-8")
                    arrival_group = "FDPS field event reinforcement group=1 actors=10"
                    turn_group = f"FDPS field event reinforcement group={group_after} actors={count}"
                    assert output.count(arrival_group) == output.count(turn_group) == 1
                    assert output.index(arrival_group) < output.index(effect) < output.index(turn_group)
                    assert [int(track) for track in re.findall(r"FDPS CD source CD1/(\d\d) ", output)] == tracks
                    report["cd1_tracks"] = tracks
                if check_audio:
                    seen(f"FDPS CD source CD{disc}/{tracks[-1]:02d} ")
                    output = log.read_text(encoding="utf-8")
                    requested = re.findall(rf"FDPS CD source CD{disc}/(\d\d) ([^\r\n]+)", output)
                    expected = [(f"{n:02d}", (inserted / f"audio/track{n:02d}.ogg").as_posix()) for n in tracks]
                    observed = requested[:len(expected)] if ordered else requested
                    assert observed == expected, requested
                    report[f"cd{disc}_tracks"] = tracks
                if event == 5:
                    replay_start = log.stat().st_size
                    controls.key("ENTER", fast=True)
                    skip_opening(controls, log, log_start=replay_start)
                    seen("FDPS CD source CD1/02 ", count=2)
                    report["replay_audio"] = check_fmv_audio_source(log, cd1 / "FD1.AUD", count=2)
                    compare("returned-title")
                if disc == 2:
                    seen(f"FDPS CD source CD2/{battle_tracks[-1]:02d} ", count=battle_tracks.count(battle_tracks[-1]))
                    requested = re.findall(r"FDPS CD source CD2/(\d\d) ", log.read_text(encoding="utf-8"))
                    assert [int(track) for track in requested[:len(tracks)]] == tracks, requested
                    report["cd2_tracks"] = tracks
            # 结束输入后再逐帧计算差异，避免扫描帧序列时触发对白的自动翻页。
            for folder, record, checks in captures:
                matched = []
                for name, expected, paths in checks:
                    target = work / f"{name}.png"
                    matched.append(compare_checkpoint(name, frames[name], expected, target, paths, report))
                    if name in page_palettes:
                        with Image.open(target) as shot:
                            red, green, blue = ImageChops.difference(reference_rgb(frames[name]), shot.convert("RGB")).split()
                        delta = ImageChops.lighter(ImageChops.lighter(red, green), blue)
                        report["checkpoints"][-1].update(
                            palette_phases=page_palettes[name], archived_rgb_differences=SIZE[0] * SIZE[1] - delta.histogram()[0])
                if all(matched):
                    for row in record["frames"]:
                        (folder / row["file"]).unlink()
            verify(witnessed)
            assert save.read_bytes() == initial
            checked = {row["name"] for row in report["checkpoints"]}
            assert checked == set(frames), (set(frames) - checked, checked - set(frames))
            report["passed"] = all(row["different_pixels"] == 0 for row in report["checkpoints"])
        finally:
            if save.is_file() and save.read_bytes() == initial:
                save.unlink()
            (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        failed = [row["name"] for row in report["checkpoints"] if row["different_pixels"]]
        if failed:
            mismatches[turn] = failed
        checkpoints = len(report["checkpoints"])
        print(f"Stage {stage} turn {turn}: {checkpoints-len(failed)}/{checkpoints} exact WGC checkpoints, event {event}, "
              f"actors {before} -> {count}.",
              flush=True)
        print(work, flush=True)
    verify(sources)
    assert not mismatches, mismatches


if __name__ == "__main__":
    owned_job_required()
    app, driver, artifacts, install, cd1, cd2, recording, event, *turns = sys.argv[1:]
    assert len(turns) <= 1
    run(*(Path(arg).resolve() for arg in (app, driver, artifacts, install, cd1, cd2, recording)),
        int(event), int(turns[0]) if turns else None)
