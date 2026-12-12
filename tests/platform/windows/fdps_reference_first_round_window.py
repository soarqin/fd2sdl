"""Check the original first-battle handoff into turn five with Windows capture."""
import argparse
import json
import os
from pathlib import Path
import re
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_window_support import capture_series, skip_opening, wait_for_wgc_frame
from fdps_reference_cd2_field_window import SIZE, indexed_pixels
from fdps_reference_defeat_window import reference_entries
from fdps_reference_first_victory_window import reference_rgb
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def run(app, driver, artifacts, install, cd1, cd2, recording, hud_recording=None, *, focus_only=False):
    protected = (install, cd1, cd2, recording, hud_recording or recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt, fixture, actors, title = (recording / name for name in
                                      ("report.json", "dos/FDE.SAV", "FOCUS-COMPLETE-ACTORS.BIN", "title-wgc.png"))
    original = json.loads(receipt.read_bytes())
    assert original["passed"] and original["case"] == "first-round-hud"
    assert original["fixture"]["turn_fixture"] == 4 and original["fixture"]["patches"] == []
    assert original["before_hud"]["hud_enabled"] == 0
    assert len(original["draws"]) == 12 and all(row["hud_clock"]["hud_enabled"] == 1 for row in original["draws"])
    names = ["last-focus", *(f"round-draw-{i:02d}" for i in range(12))]
    requested = names[:1] if focus_only else names
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    program = identity["installation"]["FDPS.EXE"]["sha256"]
    assert any(source["unchanged"] and source["sha256"] == program for source in original["sources"])
    sources = reference_entries(recording, (receipt, fixture, actors, title))
    hud_root = hud_recording or recording
    hud_receipt = hud_root / "report.json"
    sources.extend(reference_entries(hud_root, (hud_receipt, *(hud_root / f"{name}{ext}" for name in names
                                                              for ext in (".vga", "-wgc.png")))))
    timing_path = recording / "strike-timing/timing.json"
    resume_path = recording / "resume-banner-handoff/timing.json"
    reward_path = recording / "experience-raster/report.json"
    sources.extend(reference_entries(timing_path.parent, (timing_path,)))
    sources.extend(reference_entries(resume_path.parent, (resume_path,)))
    sources.extend(reference_entries(reward_path.parent, (reward_path,)))
    backdrop = recording / "resume-background"
    backdrop_receipt, backdrop_wgc, backdrop_vga = (backdrop / name for name in
        ("report.json", "resume-background-wgc.png", "resume-background.vga"))
    sources.extend(reference_entries(backdrop, (backdrop_receipt, backdrop_wgc, backdrop_vga)))
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    sources.append((cd1 / "PACK.VFS", identity["disc"]["1"]["pack"]))
    tracks = {n: cd1 / f"audio/track{n}.ogg" for n in ("02", "07", "14")}
    sources.extend((path, fact(path)) for path in (app, driver, *tracks.values(), cd1 / "FD1.VID", cd1 / "FD1.AUD"))
    if hud_recording:
        hud_actors = hud_root / "END-ROUND-ACTORS.BIN"
        sources.extend(reference_entries(hud_root, (hud_actors,)))
    verify(sources)

    timing = json.loads(timing_path.read_bytes())
    assert timing["fixture"] == original["fixture"]
    reward = json.loads(reward_path.read_bytes())
    assert reward["passed"] and reward["case"] == "first-round-experience-raster" and reward["fixture"] == original["fixture"]
    reward_timing = {row["name"]: row for row in reward["timing"]}
    hud = json.loads(hud_receipt.read_bytes())
    assert hud["passed"] and hud["fixture"] == original["fixture"] and not hud["before_hud"]["hud_enabled"]
    assert len(hud["draws"]) == 12
    checkpoints = {row["name"]: row for row in hud["checkpoints"] if row.get("name")}
    assert set(checkpoints) == {"title", *names}
    if hud_recording:
        # The same DOSBox-X run must contain the actual Wait, strikes and all thirteen frames.
        assert hud["case"].startswith("round-hud-sequence") and hud["end_round"] == {"stage": 0, "turn": 5, "count": 23}
        assert any(source["unchanged"] and source["sha256"] == program for source in hud["sources"])
        wait_input, *strikes, native_handoff = hud["timeline"]
        assert wait_input["name"] == "wait-input" and native_handoff["name"] == "before-hud"
        assert {"clock": wait_input["clock"], "seed": wait_input["rng"]} == timing["wait"]
        assert all(strike["name"] == "strike-roll" for strike in strikes)
        assert [(strike["clock"], strike["rng"]) for strike in strikes] == [
            (strike["clock"], strike["seed"]) for attack in timing["attacks"] for strike in attack["strikes"]]
        assert hud_actors.read_bytes() == actors.read_bytes()

    # Each reference is an independently checked WGC image of the original VGA scanout.
    reference = {}
    for name in names:
        row = checkpoints[name]
        assert row["capture_size"] == list(SIZE) and row["wgc"]["ok"] and row["wgc"]["bad_pixels"] == 0, name
        image = reference_rgb(hud_root / f"{name}-wgc.png").tobytes()
        assert image == indexed_pixels(hud_root / f"{name}.vga"), name
        reference[name] = image
    backdrop_run = json.loads(backdrop_receipt.read_bytes())
    assert backdrop_run["passed"] and backdrop_run["fixture"] == original["fixture"]
    expected_backdrop = reference_rgb(backdrop_wgc)
    assert expected_backdrop.tobytes() == indexed_pixels(backdrop_vga)
    initial = fixture.read_bytes()
    assert len(initial) == 22987 and fact(fixture)["sha256"] == original["fixture"]["sha256"]
    assert decode_save(fixture)[0x30c3:0x30c6] == bytes((4, 23, 0))
    resume = json.loads(resume_path.read_bytes())
    assert resume["fixture"] == original["fixture"] and resume["reference_report_sha256"] == fact(receipt)["sha256"]
    native_selection = {row["name"]: row for row in resume["samples"]}
    wait_tick = timing["wait"]["clock"]
    expected_actors = actors.read_bytes()
    assert len(expected_actors) == 23 * 80
    expected_title = reference_rgb(title)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="reference-first-round-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts and not any(work.is_relative_to(path) for path in protected)
    save, config, log = (work / name for name in ("FDE.SAV", "reference.cfg", "run.log"))
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    # The software renderer leaves time to bind WGC before the recorded title input tick.
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_RENDER_DRIVER="software", SDL_LOGGING="audio=debug,app=trace", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"passed": False, "keys": [], "processes": [], "series": {},
              "hud_reference": {"path": str(hud_receipt), "sha256": fact(hud_receipt)["sha256"]}}
    if focus_only:
        report["requested_checkpoints"] = requested
        report["candidate"] = fact(app)
    matches = {}

    def output():
        return log.read_text(encoding="utf-8", errors="replace")

    try:
        with running([str(app), "--config", str(config)], work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)

            def wait(condition, name, timeout=15, *, interval=.005):
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    assert process.poll() is None, (name, process.returncode)
                    if condition():
                        return
                    time.sleep(interval)
                raise AssertionError(f"Missing game response {name!r}: {log}")

            def press(key, response, timeout=15, *, pulse_ms=None):
                start = len(output())
                controls.key(key, fast=True, pulse_ms=pulse_ms)
                wait(lambda: response in output()[start:], response, timeout, interval=.001 if pulse_ms else .005)

            # Leave time to bind capture and select Continue before the recorded game tick.
            skip_opening(controls, log, pulse_ms=4)
            track = f"FDPS CD source CD1/02 {tracks['02'].as_posix()}"
            wait(lambda: track in output(), "title track")
            record = report["series"]["round-handoff"] = {}
            ready = "FDPS field round ready turn=5 cursor=(15,18) camera=(264,288)"
            # Have WGC ready before Continue triggers the first map and the banner.
            with capture_series(controls, "round-handoff", record, size=SIZE, interval_ms=8,
                                max_ms=50000, frame_limit=2000) as series, controls.pulse_session():
                title_frame = wait_for_wgc_frame(series, expected_title, 2)
                assert title_frame, "The title differs from the original"
                report["title_frame"] = title_frame["file"]
                for key in ("DOWN", "DOWN"):
                    controls.key(key, fast=True, pulse_ms=8)
                startup = re.search(r"FDPS title timer tick=(\d+) time_ns=\d+ counter=(\d+)/(\d+)", output())
                assert startup, output()
                boot_tick, boot_counter, boot_frequency = map(int, startup.groups())
                title_dispatch = native_selection["title-continue"]
                timer_anchor = native_selection["field-input-after-up"]
                tick_ns = 40_000_603
                # @0x2a737 waits for the last title redraw, then @0x2a7b3 waits through ten fade ticks.
                select_tick = title_dispatch["clock"] - 11
                select_phase = (round((title_dispatch["guest_ms"] - timer_anchor["guest_ms"]) * 1_000_000)
                                + (timer_anchor["clock"] - title_dispatch["clock"]) * tick_ns)
                assert 0 <= select_phase < tick_ns, select_phase
                scheduled_input = boot_counter * 10**9 // boot_frequency + (select_tick - boot_tick) * tick_ns + select_phase
                delay = (scheduled_input - time.perf_counter_ns()) / 10**9
                assert delay > 0, ("Title capture and selection missed the recorded input time", delay)
                time.sleep(delay)
                controls.key("ENTER", fast=True, pulse_ms=20)
                delivered = controls.trace[-1]["delivery"]
                assert delivered["qpc_frequency"] == boot_frequency
                lag = delivered["down_qpc"] * 10**9 // boot_frequency - scheduled_input
                report["continue_input"] = {"clock": select_tick, "phase_ns": select_phase, "delivery_lag_ns": lag}
                assert 0 <= lag < tick_ns - select_phase, report["continue_input"]
                wait(lambda: "FDPS field resume banner MISC.VFS/PLYPHASE.SAF" in output(), "resume banner")
                resume_frame = wait_for_wgc_frame(series, expected_backdrop, 1.0, after_ms=delivered["down_tick_ms"])
                assert resume_frame, "The first map before the resume banner differs from the original"
                report["resume_backdrop_frame"] = resume_frame["file"]
                print("Resume backdrop: exact 640x400 WGC frame before the banner", flush=True)
                wait(lambda: "FDPS first field ready" in output(), "loaded field", interval=.001)
                banner, first_field = output().split("FDPS field resume banner finished", 1)
                resume_map = re.search(r"FDPS field resume raster start_ns=(\d+) ready_ns=(\d+) copy_ns=(\d+)"
                                       r" clock=(\d+) palette=(\d+) actors=(\d+)", banner)
                first_fade = re.search(r"FDPS field banner fade frame=0 darkness=1 start_ns=(\d+)", banner)
                assert resume_map and first_fade, banner
                map_start, map_ready, map_copy, copy_clock, palette, actor_steps = map(int, resume_map.groups())
                dispatch = re.search(r"FDPS field resume load dispatch_ns=(\d+) draw_ns=(\d+)", banner)
                assert dispatch, banner
                dispatch_ns, scheduled_ns = map(int, dispatch.groups())
                before_fade_us = (int(first_fade[1]) - map_copy) // 1000
                report["resume_background"] = {"draw_us": (map_ready - map_start) // 1000,
                                               "load_us": (map_start - dispatch_ns) // 1000,
                                               "before_fade_us": before_fade_us, "copy_clock": copy_clock,
                                               "palette": palette, "actors": actor_steps}
                # The two original runs measured 154.82 ms from dispatch to @0x241b5's raster.
                assert scheduled_ns == map_start and 154770 <= report["resume_background"]["load_us"] <= 154870
                # In the original @0x241b5 → @0x1ebb6 the map takes 22.59 ms to draw
                # and the fade begins 42.20 ms after the first viewport copy.
                assert 22000 <= report["resume_background"]["draw_us"] <= 23200, report["resume_background"]
                assert 42150 <= before_fade_us <= 42250 and palette == 1, report["resume_background"]
                number_frames = [tuple(map(int, row)) for row in re.findall(
                    r"FDPS field banner number frame=(\d+) copy_ns=(\d+) ready_ns=(\d+)"
                    r" next_ns=(\d+) clock=(\d+)", banner)]
                assert [row[0] for row in number_frames] == list(range(24)), number_frames
                assert all(0 <= ready - copied < 40_001_000
                           for _, copied, ready, _, _ in number_frames), number_frames
                assert [start - ready for _, _, ready, start, _ in number_frames] == [
                    10_000] * 12 + [492_970_000] + [10_000] * 11, number_frames
                assert number_frames[13][1] == number_frames[13][2], number_frames[13]
                assert all(end <= copied for (_, _, _, end, _), (_, copied, *_) in
                           zip(number_frames, number_frames[1:])), number_frames
                report["resume_turn_number"] = number_frames
                saf = [tuple(map(int, row)) for row in re.findall(
                    r"FDPS field banner SAF frame=(\d+) start_ns=(\d+) copy_ns=(\d+)"
                    r" ready_ns=(\d+) clock=(\d+) wait=([01])", banner)]
                report["resume_banner_saf"] = saf
                assert [row[0] for row in saf] == [0, 34], saf
                _, number_copy, number_ready, number_next, number_clock = number_frames[-1]
                _, first_start, first_copy, first_ready, first_clock, first_wait = saf[0]
                # @0x1edd0 inherits the clock written by @0x1ea5c. The first frame must wait
                # when the copy still falls on the last number frame's completion tick.
                assert first_start == number_next < first_copy < first_ready and first_wait == 1, saf
                assert first_clock == number_clock + (number_ready > number_copy), (number_frames[-1], saf[0])
                fades = re.findall(r"FDPS field banner fade frame=\d+ darkness=1 .* copy_ns=(\d+)", banner)
                first_raster = re.search(r"FDPS field free painting .* start_ns=(\d+)", first_field)
                assert fades and first_raster
                resume_gap_us = (int(first_raster[1]) - int(fades[-1])) // 1000
                report["resume_banner_handoff_us"] = resume_gap_us
                # The CD-enabled original takes 4.567 ms from @0x1ecbc to @0x2bed0.
                assert 4520 <= resume_gap_us <= 4620, resume_gap_us
                controls_duration = 4
                for key, mode, original_input, response in (
                    ("UP", "free", "cursor-up", "FDPS field cursor (15,18)"),
                    ("ENTER", "free", "select-unit", "FDPS field movement ready at (15,18)"),
                    ("ENTER", "landing", "confirm-landing", "FDPS field unit menu ready"),
                ):
                    sample = native_selection[original_input]
                    clock = sample["clock"] - 1
                    drawing = f"FDPS field {mode} painting clock={clock} "
                    # Deliver during the raster that precedes the original keyboard read.
                    wait(lambda: drawing in output(), drawing, timeout=2, interval=.001)
                    press(key, response, pulse_ms=controls_duration)
                before_selection = output()
                sample = re.findall(r"FDPS field unit menu clock=(\d+) next_ms=(\d+) time_ns=(\d+) "
                                    r"counter=(\d+) frequency=(\d+)", before_selection)
                assert len(sample) == 1, sample
                clock, next_ms, time_ns, counter, frequency = map(int, sample[0])
                boundary = next_ms + (wait_tick - clock - 1) * 40
                # Python and SDL use QPC on this Windows target. The app confirms which tick consumed the key.
                boundary_ns = counter * 10**9 // frequency + boundary * 10**6 - time_ns
                # Queue confirm early in the recorded tick. SDL may still be composing the menu.
                controls.key("DOWN", fast=True, pulse_ms=controls_duration)
                send = boundary_ns + 2 * 10**6
                delay = (send - time.perf_counter_ns()) / 10**9
                assert -.04 < delay < .5, (clock, wait_tick, delay)
                if delay > 0:
                    time.sleep(delay)
                start = len(output())
                controls.key("ENTER", fast=True, pulse_ms=controls_duration)
                accepted = re.compile(r"FDPS field unit menu input choice=3 confirm=1 game_tick=(\d+) rng=0x([0-9a-f]+)")
                wait(lambda: accepted.search(output()[start:]), "wait accepted")
                command_output = output()[len(before_selection):]
                command = accepted.search(command_output)
                assert 0 <= command_output.find("FDPS field menu choice=3") < command.start(), command_output
                tick, seed = command.groups()
                delivery = controls.trace[-1]["delivery"]
                assert delivery["qpc_frequency"] == frequency
                report["wait_delivery_ms"] = (delivery["down_qpc"] * 10**9 // frequency - boundary_ns) / 10**6
                report["wait_input"] = {"original": timing["wait"], "sdl": {"clock": int(tick), "seed": int(seed, 16)}}
                assert 0 <= report["wait_delivery_ms"] < 40, report["wait_delivery_ms"]
                assert report["wait_input"]["sdl"] == timing["wait"], report["wait_input"]
                wait(lambda: ready in output()[start:], ready, 39)
                record["delivery"] = delivery
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                # The native evidence ends after twelve consecutive 25 Hz field draws.
                time.sleep(.65)
            handoff = output()[start:]
            expected_strikes = [dict(clock=strike["clock"], seed=strike["seed"], damage=strike["damage"])
                                for attack in timing["attacks"] for strike in attack["strikes"]]
            strikes = [dict(clock=int(tick), seed=int(seed, 16), damage=int(damage)) for tick, seed, damage in
                       re.findall(r"FDPS field attack (?:entry|counter|repeat) RNG=0x[0-9a-f]+ tick=\d+"
                                  r" game_tick=(\d+) draw_ns=\d+\n"
                                  r"FDPS field strike side=\d+ index=\d+ RNG=0x([0-9a-f]+) damage=(\d+)", handoff)]
            report["strikes"] = {"original": expected_strikes, "sdl": strikes}
            attack_holds = [int(ready_ns) - int(focus_done) for focus_done, ready_ns in
                            re.findall(r"FDPS field AI attack .* focus_done_ns=(\d+) ready_ns=(\d+)", handoff)]
            # sub_12E50 @0x12eb8 requests a 100 ms hold after focusing the target.
            assert attack_holds and all(hold == 100_000_000 for hold in attack_holds), attack_holds
            report["attack_holds_ns"] = attack_holds
            menu_frames = [(phase, int(radius), int(begin), int(copied)) for phase, radius, begin, copied in
                           re.findall(r"FDPS field unit menu copy phase=(\w+) radius=(\d+) start_us=(\d+) "
                                      r"copied_us=(\d+)", handoff)]
            # Each original sub_15860 copy draws the map before the 2 ms delay and viewport blit.
            assert [(phase, radius) for phase, radius, _, _ in menu_frames] == [
                ("confirm", 24), *(("close", radius) for radius in (23, 19, 15, 11, 7, 3))], menu_frames
            assert all(23000 <= copied - begin <= 30000 for _, _, begin, copied in menu_frames), menu_frames
            assert all(copy <= begin for (_, _, _, copy), (_, _, begin, _) in zip(menu_frames, menu_frames[1:]))
            report["unit_menu_copies"] = menu_frames
            rest_raster = re.search(r"FDPS field rest raster start_ns=(\d+) copy_ns=(\d+)", handoff)
            rest = re.search(r"FDPS field rest displayed HP=54 copied=(\d+) due=(\d+) resume_ns=(\d+)", handoff)
            commit = re.search(r"FDPS field wait committed at \(15,18\) turn=4 .*flags=0x80 hp=65 .*tick=(\d+)", handoff)
            cue = "FDPS field rest source MISC.VFS/BASEWAV.VFS/REST.WAV"
            assert rest_raster and rest and commit and handoff.count(cue) == 1, handoff
            copied, due, resume_ns = map(int, rest.groups())
            rest_start_ns, rest_copy_ns = map(int, rest_raster.groups())
            assert handoff.index(cue) < rest.start() < commit.start() and int(commit[1]) >= due
            assert rest_start_ns < rest_copy_ns and copied == rest_copy_ns // 10**6 and resume_ns - rest_copy_ns == 40_000_000
            round_start = handoff.index("FDPS field round begins turn=4", commit.end())
            assert "FDPS field HUD" not in handoff[commit.end():round_start]
            refresh = re.findall(r"FDPS field round refresh raster start_ns=(\d+) copy_ns=(\d+)", handoff)
            assert len(refresh) == 1, refresh
            refresh_start_ns, refresh_copy_ns = map(int, refresh[0])
            assert refresh_start_ns == resume_ns < refresh_copy_ns, refresh
            next_raster = re.search(r"FDPS field round raster .* start_us=(\d+)", handoff[round_start:])
            assert next_raster, handoff
            assert "FDPS field round rest units=" not in handoff[round_start:round_start + next_raster.start()]
            # sub_1E3F0 @0x1e559: native stage 0 samples without round recovery were 39,428 and 39,456 µs.
            refresh_hold_us = int(next_raster[1]) - refresh_copy_ns // 1000
            assert refresh_hold_us == 39_445, next_raster
            report["rest"] = {"copied_ms": copied, "due_ms": due, "committed_ms": int(commit[1]), "source": cue,
                              "rest_copy_ns": rest_copy_ns, "round_refresh_copy_ns": refresh_copy_ns,
                              "round_refresh_hold_us": refresh_hold_us}
            copies = [tuple(map(int, row)) for row in re.findall(
                r"FDPS field AI map copy mode=\d+ substep=(\d+) clock=(\d+) wait=([01]) next_tick=(\d+)", handoff)]
            walking = [step for step, *_ in copies if step]
            # sub_2D360 publishes six movement frames per cell, then sub_2BEB0 waits at each copy.
            assert walking and walking == [1, 2, 3, 4, 5, 6] * (len(walking) // 6), walking
            assert all(next_tick == clock + waited for _, clock, waited, next_tick in copies), copies
            report["ai_map_copies"] = {"walking": len(walking), "other": len(copies) - len(walking),
                                       "waited": sum(waited for _, _, waited, _ in copies)}
            unit_17_commit = handoff.index("FDPS field AI unit=17 side=0 landing=(13,5) ")
            unit_17_walk_rasters = [int(ready) - int(start) for start, ready in re.findall(
                r"FDPS field round raster camera=\(264,24\) start_us=(\d+) ready_us=(\d+) .*\n"
                r"FDPS field AI map copy mode=2 substep=[1-6] ", handoff[:unit_17_commit])]
            # The native @0x2bed0 to @0x2bee4 samples span 21.54–21.73 ms at this camera.
            report["unit_17_walk_raster_us"] = unit_17_walk_rasters
            assert len(unit_17_walk_rasters) == 18 and all(21_400 <= cost <= 21_900
                                                         for cost in unit_17_walk_rasters), unit_17_walk_rasters
            collapse = [tuple(map(int, row)) for row in re.findall(
                r"FDPS field collapse raster frame=(\d+) start_us=(\d+) ready_us=(\d+) copy_us=(\d+)", handoff)]
            # 原版每次倒地先画 13 帧转向，再等待 12 帧 EXPLO.SAF 各自完成显存复制。
            assert [frame for frame, *_ in collapse] == list(range(25)) * 2, collapse
            assert all(start < composed < copied for _, start, composed, copied in collapse), collapse
            assert all(copied < start for (_, _, _, copied), (_, start, _, _) in zip(collapse, collapse[1:])), collapse
            report["collapse_copies"] = collapse
            battle_returns = [tuple(map(int, row)) for row in re.findall(
                r"FDPS duel physical return start_ns=(\d+) field_ns=(\d+) clock=(\d+)", handoff)]
            report["battle_returns"] = battle_returns
            # The original clears the view in the same tick as the final wait, including after the counter.
            assert [row[2] for row in battle_returns] == [251, 515], battle_returns
            assert all(8_060_000 <= field_ns - start <= 8_100_000 for start, field_ns, _ in battle_returns)
            assert all(0 <= drawn_us - field_ns // 1000 <= 1000
                       for (_, field_ns, _), (_, drawn_us, _, _) in zip(battle_returns, collapse[::25], strict=True))
            banner_preparation = [tuple(map(int, row)) for row in re.findall(
                r"FDPS field banner prepare start_ns=(\d+) draw_ns=(\d+)\nFDPS field banner turn=\d+ MISC.VFS/\w+\.SAF"
                r"\nFDPS field banner fade frame=0 darkness=1 start_ns=(\d+)", handoff)]
            assert len(banner_preparation) == 2, banner_preparation
            assert all(42_000_000 <= draw - start <= 42_400_000 and fade == draw
                       for start, draw, fade in banner_preparation), banner_preparation
            report["round_banner_preparation"] = banner_preparation
            plans = {}
            for decision in re.finditer(r"FDPS field AI planned unit=(9|10|11|12|13) side=0 work_us=(\d+) due=(\d+)", handoff):
                unit, work_us, due = map(int, decision.groups())
                action = re.search(rf"FDPS field AI unit={unit} side=0 .*steps=0 .*tick=(\d+)", handoff[decision.end():])
                assert unit not in plans and work_us > 0 and action and int(action[1]) >= due, decision.group()
                plans[unit] = {"work_us": work_us, "due_ms": due, "committed_ms": int(action[1])}
            assert set(plans) == {9, 10, 11, 12, 13}, plans
            report["stationary_ai_planning"] = plans
            # The original counterattack awards 500 gold after the final unframed map copy.
            loot_frames = [(step, int(frame), int(copied), int(due)) for step, frame, copied, due in re.findall(
                r"FDPS field loot frame (\w+)=(\d+) copied=(\d+) due=(\d+)", handoff)]
            report["loot_frames"] = loot_frames
            assert [(step, n) for step, n, _, _ in loot_frames] == [
                ("open", n) for n in range(7)] + [("text", 0)] + [
                ("wait", n) for n in range(50)] + [("close", n) for n in range(7)], loot_frames
            assert all(copied <= due <= next_copy for (_, _, copied, due), (_, _, next_copy, _) in
                       zip(loot_frames, loot_frames[1:])), loot_frames
            copies_ms = {(step, n): copied for step, n, copied, _ in loot_frames}
            native_wait_ms = reward_timing["close-panel"]["guest_ms"] - reward_timing["wait-funds-message"]["guest_ms"]
            wait_ms = copies_ms["wait", 49] - copies_ms["text", 0]
            report["loot_wait_ms"] = {"original": round(native_wait_ms, 3), "sdl": wait_ms}
            # The text copy precedes entry to sub_203D0 by 0.51 ms. SDL logs integral milliseconds.
            assert abs(wait_ms - native_wait_ms) <= 3, report["loot_wait_ms"]
            assert handoff.index("FDPS field loot frame close=6") < handoff.index(
                "FDPS field loot finished actor=0 kind=1 value=500 funds=500") < handoff.index(
                "FDPS field experience actor=0 amount=37")
            experience = [tuple(map(int, row)) for row in re.findall(
                r"FDPS field experience raster frame=(\d+) start_ns=(\d+) ready_ns=(\d+) copy_ns=(\d+)\n"
                r"FDPS field experience frame=\1 game_tick=(\d+) ready_ns=(\d+) wait=([01])", handoff)]
            report["experience_frames"] = experience
            assert [frame for frame, *_ in experience] == list(range(15)), experience
            assert experience[0][4] == reward_timing["xp-00-copied"]["clock"], experience[0]
            previous_tick = None
            previous_release = 0
            for _, painted, composed, copied, tick, released, waited in experience:
                # FDPS.EXE @0x1df8c compares against this animation's last wait after copying.
                assert previous_release <= painted < composed < copied <= released, experience
                assert (copied < released) == waited == (tick == previous_tick), experience
                previous_tick = tick + waited
                previous_release = released
            played = re.findall(r"FDPS CD source CD1/(07|14) (.+)", handoff)
            assert [(n, Path(path).resolve(strict=True)) for n, path in played] == [
                (n, tracks[n].resolve(strict=True)) for n in ("07", "14")]
            if focus_only:
                report["tracks"] = [int(n) for n, _ in played]
            index = handoff.index(ready)
            fade = list(re.finditer(r"FDPS field banner fade frame=\d+ darkness=1 .* copy_ns=(\d+)", handoff[:index]))[-1]
            scroll = [tuple(map(int, row)) for row in re.findall(
                r"FDPS field round raster camera=\((\d+),(\d+)\) start_us=(\d+) ready_us=(\d+) copy_us=\d+ actors=(\d+)",
                handoff[fade.end():index])]
            assert [(x, y) for x, y, *_ in scroll] == [(264, y) for y in range(48, 289, 24)], scroll
            gap = scroll[0][2] - int(fade[1]) // 1000
            raster_us = [drawn - start for _, _, start, drawn, _ in scroll]
            report["player_focus_raster"] = {"after_fade_us": gap, "draw_us": raster_us,
                                            "actor_step": scroll[-1][-1], "original_actor_step": hud["before_hud"]["actor_step"]}
            # FDPS.EXE @0x1ecbc → @0x2bed0 takes 5.24 ms. The eleven map draws take 21.47–23.38 ms.
            assert 5200 <= gap <= 5280 and all(21000 <= cost <= 24000 for cost in raster_us), report["player_focus_raster"]
            focus = re.findall(r"FDPS field round focus camera=\(264,288\) cursor=\(360,432\) clock=(\d+) wait=([01])",
                               handoff[:index])
            portrait = re.search(r"FDPS field HUD \(15,18\) clock=(\d+) phase=(\d+) setup_us=(\d+)", handoff[index:])
            assert len(focus) == 1 and portrait, (focus, portrait)
            tick, waited = map(int, focus[0])
            assert int(portrait[1]) >= tick + waited
            native_draw = hud["draws"][0]
            hud_setup_us = round(1000 * (native_draw["hud_clock"]["guest_ms"] - native_draw["hud_enter"]["guest_ms"]), 2)
            report["hud_setup_us"] = {"original": hud_setup_us, "sdl": int(portrait[3])}
            assert abs(int(portrait[3]) - hud_setup_us) <= 5, report["hud_setup_us"]
            report["clock"] = {"focus_tick": tick, "wait": waited, "first_hud_tick": int(portrait[1]),
                               "original_first_hud_tick": native_draw["hud_clock"]["clock"]}

            # Search from the final scroll's viewport copy. A matching picture in a later
            # animation cycle cannot stand in for one of the first twelve published draws.
            scanout = re.findall(r"FDPS field scanout player-focus palette=\d+ camera=\(264,288\).*? counter=(\d+)",
                                 handoff[:index])
            assert len(scanout) == 1, scanout
            first = int(scanout[0]) * 10**7 // frequency
            length_ms = hud["draws"][-1]["copied"]["guest_ms"] - hud["before_hud"]["guest_ms"]
            last = first + round((length_ms + 80) * 10000)
            matches = report["checkpoints"] = dict.fromkeys(requested)
            next_checkpoint = 0
            previous_image = None
            for row in record["frames"]:
                if not first <= row["wgc_timestamp_100ns"] < last:
                    continue
                path = series / row["file"]
                with Image.open(path) as image:
                    assert image.size == SIZE, path
                    pixels = image.convert("RGB").tobytes()
                if pixels == previous_image:
                    continue
                if pixels != reference[requested[next_checkpoint]]:
                    if not next_checkpoint:
                        continue  # WGC can still deliver the preceding scroll before the final frame.
                    report["first_wrong_frame"] = {"expected": requested[next_checkpoint], "wgc": row["file"]}
                    break
                previous_image = pixels
                # WGC can coalesce successive presents when every displayed pixel stays the same.
                while next_checkpoint < len(requested) and pixels == reference[requested[next_checkpoint]]:
                    matches[requested[next_checkpoint]] = row["file"]
                    next_checkpoint += 1
                if next_checkpoint == len(requested):
                    break

            assert save.read_bytes() == initial
            press("DOWN", "FDPS field cursor (15,19)")
            press("ENTER", "FDPS field system menu ready")
            press("ENTER", "FDPS field save menu ready choice=0")
            press("LEFT", "FDPS field menu choice=1")
            press("ENTER", "FDPS field question fragment=499")
            controls.key("ENTER", fast=True)
            wait(lambda: save.read_bytes() != initial, "active save written")
            plain = decode_save(save)
            assert plain[0x30c3:0x30c6] == bytes((5, 23, 0))
            if focus_only:
                report["saved"] = fact(save)
            actual_actors = plain[0x12a3:0x12a3 + len(expected_actors)]
            differences = report["actor_differences"] = [
                {"slot": offset // 80, "offset": f"0x{offset % 80:02x}", "original": expected_byte, "sdl": actual_byte}
                for offset, (expected_byte, actual_byte) in enumerate(zip(expected_actors, actual_actors, strict=True))
                if expected_byte != actual_byte
            ]
        verify(sources)
        failed = [name for name, path in matches.items() if path is None]
        if not differences and strikes == expected_strikes:
            keep = set(matches.values()) - {None}
            keep.add(report["title_frame"])
            keep.add(report["resume_backdrop_frame"])
            if failed:
                keep.update(row["file"] for row in record["frames"]
                            if first - 800_000 <= row["wgc_timestamp_100ns"] <= last)
            for row in record["frames"]:
                if row["file"] not in keep:
                    (series / row["file"]).unlink()
            report["retained_frames"] = sorted(keep)
        print(f"Turn-five round handoff: {len(requested)-len(failed)}/{len(requested)} ordered exact 640x400 WGC frames, "
              f"{len(expected_actors)-len(differences)}/{len(expected_actors)} matching actor bytes, "
              "CD1 tracks 07 and 14.", flush=True)
        assert not (failed or differences) and strikes == expected_strikes, {
            "frames": failed, "first_wrong_frame": report.get("first_wrong_frame"),
            "player_focus_raster": report["player_focus_raster"],
            "actor_differences": differences, "strikes": report["strikes"]}
        assert all(matches["last-focus"] < matches[name] for name in requested[1:]), matches
        report["focused_passed" if focus_only else "passed"] = True
    finally:
        if save.is_file() and save.resolve(strict=True).parent == work and save.read_bytes() == initial:
            save.unlink()
        (work / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", type=Path, nargs="+")
    parser.add_argument("--focus-only", action="store_true", help="Compare only the final camera frame before the HUD")
    args = parser.parse_args()
    owned_job_required()
    run(*(path.resolve() for path in args.paths), focus_only=args.focus_only)
