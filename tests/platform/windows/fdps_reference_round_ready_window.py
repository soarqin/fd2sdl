"""Compare the resumed event 44 battlefield and re-save the original snapshot."""
from hashlib import sha256
import json
import os
from pathlib import Path
import re
from struct import unpack_from
import subprocess
import sys
import tempfile
import time

from PIL import Image, ImageChops

from fdps_intro_window import expect_desktop, skip_opening
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_reference_cel import blit_frame, cel_frame
from fdps_reference_cd2_field_window import SIZE, indexed_pixels
from fdps_reference_defeat_window import reference_entries
from fdps_reference_palette import indexed_frame
from fdps_reference_resume_window import check_music_source
from fdps_snapshot_window import capture_series
from launcher_windows_test import ROOT, setup_glyphs
from fdps.index_inputs import archived_entries
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, driver_call, running


HUD_CELL = (14, 155, 38, 179)
HUD_POSES = (0, 1, 2, 1)


def round_ready_hud(install, actors):
    field = (install / "FIELD1.VFS").read_bytes()
    archive = dict(archived_entries(field, "FIELD1.VFS", ".MPL"))
    grid = archive["FIELD1.VFS/M270.MPL"]
    width, height = unpack_from("<2H", grid, 7)
    assert bytes(grid[:7]) == b"MPL\0\1\x0b\0" and (width, height) == (22, 25)
    tile = unpack_from("<H", grid, 11 + 2 * (18 * width + 12))[0]
    ground = dict(archived_entries(field, "FIELD1.VFS", ".CEL"))["FIELD1.VFS/M270.CEL"]
    misc = dict(archived_entries((install / "MISC.VFS").read_bytes(), "MISC.VFS", ".CEL"))
    icon = (install / "ICON.CEL").read_bytes()

    assert len(actors) == 52 * 80
    unit, = (actors[i:i + 80] for i in range(0, len(actors), 80)
             if actors[i:i + 2] == bytes((12, 18)) and not actors[i + 5] & 5)
    hp, maximum = unpack_from("<2H", unit, 0x40)
    assert hp == maximum == 784

    # sub_2DCF0 draws the HUD cell and the icon from its own clock at @0x2deaf.
    # The original ADWIN and tile completely cover this cell.
    base = Image.new("I", (24, 24), -1)
    blit_frame(base, cel_frame(misc["MISC.VFS/ADWIN.CEL"], 0), -9, -15)
    blit_frame(base, cel_frame(ground, tile), 0, 0)
    assert base.getextrema()[0] >= 0
    digits = [cel_frame(misc["MISC.VFS/NUMBER.CEL"], int(digit)) for digit in f"{hp:04d}"]
    result = []
    for phase in range(3):
        cell = base.copy()
        blit_frame(cell, cel_frame(icon, 12 * unit[7] + phase), 0, 0)
        for i, digit in enumerate(digits):
            blit_frame(cell, digit, 6 * i, 15)
        result.append(cell.convert("P"))
    return result


def run(app, driver, artifacts, install, cd1, cd2, recording, clock_checker):
    receipt = recording / "report.json"
    original = json.loads(receipt.read_bytes())
    assert original["passed"] and original["case"] == "event44-ready-draw"
    assert original.get("pass_reads") == [dict(name="start-cd1", marker="1\r\n"),
                                          dict(name="ready-cd2", marker="2\r\n")], (
        f"Expected an original CD1 to CD2 reload recording: {receipt}")
    assert original["delay_argument"] == 20000 and original["cd_track"] == [2, 5] and original["save_unchanged"]
    bundled_fixture = recording / "fixture.sav"
    if bundled_fixture.exists():
        fixture = bundled_fixture.resolve(strict=True)
        assert fixture.is_relative_to(recording)
    else:
        fixture = Path(original["fixture"]["path"]).resolve(strict=True)
    protected = (install, cd1, cd2, recording, fixture.parent, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    plain = decode_save(fixture)
    assert tuple(plain[0x30c3:0x30ca]) == (3, 52, 27, 3, 12, 10, 18)
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    checks = [(install / name, entry) for name, entry in identity["installation"].items()
              if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    checks += [(root / "PACK.VFS", identity["disc"][str(disc)]["pack"])
               for disc, root in enumerate((cd1, cd2), 1)]
    program = next(row for row in original["sources"] if Path(row["path"]).name.upper() == "FDPS.EXE")
    assert program["unchanged"] and program["sha256"] == identity["installation"]["FDPS.EXE"]["sha256"]
    track = cd2 / "audio/track05.ogg"
    checks += [(path, fact(path)) for path in (receipt, track, app, driver, clock_checker, cd1 / "FD1.VID", cd1 / "FD1.AUD",
                                              cd1 / "audio/track02.ogg")]
    checks.append((fixture, {"size": 22987, "sha256": original["fixture"]["sha256"]}))
    actors = recording / "LOADED-FIELD-ACTORS.BIN"
    checks.extend(reference_entries(recording, (actors,)))
    original_window = original["wgc"]["ready"]
    assert original["wgc"]["cleaned"] and (original_window["client_width"], original_window["client_height"]) == SIZE
    assert any(process["pid"] == original_window["pid"] and process["cleaned"] for process in original["processes"])
    prompts = {}
    for name in ("disc2-prompt", "disc2-prompt-ack"):
        checkpoint = next(row for row in original["checkpoints"] if row.get("name") == name)
        assert checkpoint["capture_size"] == list(SIZE) and checkpoint["wgc"]["bad_pixels"] == 0
        path = recording / f"{name}.vga"
        prompts[name] = Image.frombytes("RGB", SIZE, indexed_pixels(path))
        checks.append((path, fact(path)))
    reference, phase_reference = {}, {}
    verify(checks)
    cells = round_ready_hud(install, actors.read_bytes())
    clock_samples = ("BEGIN-WORLD", "CLOCK-DATA", "BEGIN-TERRAIN", "FINAL-TERRAIN", "CLOCK-READS")
    for i in range(16):
        name = f"round-ready-{i:02d}"
        indexed = recording / f"{name}.vga"
        original_frame = recording / "ready-series" / original["matches"][name][0]
        pixels = indexed_pixels(indexed)
        with Image.open(original_frame) as frame:
            assert frame.size == SIZE and pixels == frame.convert("RGB").tobytes(), name
        checks += [(path, fact(path)) for path in (indexed, original_frame)]
        samples = [recording / f"{name.upper()}-{suffix}.BIN" for suffix in clock_samples]
        checks.extend(reference_entries(recording, samples))
        reads = samples[-1].read_bytes()
        assert len(reads) == (1 + 2 * 52 + 1) * 4
        hud_clock = unpack_from("<I", reads, len(reads) - 4)[0]
        original_phase = HUD_POSES[(hud_clock // 4) & 3]
        reference.setdefault(sha256(pixels).digest(), []).append(name)
        raw = indexed.read_bytes()
        plane = Image.frombytes("P", (320, 200), raw[768:])
        assert plane.crop(HUD_CELL).tobytes() == cells[original_phase].tobytes(), name
        for phase, cell in enumerate(cells):
            if phase == original_phase:
                continue
            adjusted = plane.copy()
            adjusted.paste(cell, HUD_CELL)
            digest = sha256(indexed_frame(adjusted.tobytes(), raw[:768]).tobytes()).digest()
            phase_reference.setdefault(digest, []).append((name, original_phase, phase))
    if "close_draw" in original:
        for suffix in (*clock_samples, "PIXELS"):
            path = recording / f"DISC-CLOSE-PREVIEW-{suffix}.BIN"
            checks.append((path, fact(path)))
    verify(checks)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="reference-event44-ready-", dir=artifacts)).resolve(strict=True)
    assert work.is_relative_to(artifacts) and not any(work.is_relative_to(path) for path in protected)
    save, config, log = (work / name for name in ("FDE.SAV", "reference.cfg", "run.log"))
    initial = fixture.read_bytes()
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=trace", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"reference": str(recording),
              "sources": [dict(path=str(path), sha256=entry["sha256"]) for path, entry in checks],
              "processes": [], "keys": [], "series": {}, "checkpoints": [], "passed": False}

    def seen(text, timeout=8, *, interval=.035):
        deadline = time.monotonic() + timeout
        while process.poll() is None and time.monotonic() < deadline:
            if text in log.read_text(encoding="utf-8"):
                return
            time.sleep(interval)
        raise AssertionError(f"Missing game response: {text!r}")

    def compare_prompt(name):
        path = work / f"{name}.bmp"
        driver_call(driver, "capture", process, (path, *SIZE))
        with Image.open(path) as frame:
            assert frame.size == SIZE
            difference = ImageChops.difference(prompts[name], frame.convert("RGB"))
        count = sum(color != (0, 0, 0) for color in difference.getdata())
        report["checkpoints"].append(dict(name=name, different_pixels=count, bounds=difference.getbbox()))
        if count:
            difference.save(work / f"{name}-difference.png")
        print(f"{name}: {count} differing RGB pixels in 640x400 WGC", flush=True)
        assert count == 0, (name, count, difference.getbbox())

    try:
        args = [str(clock_checker), str(install), str(cd2), "--round-ready-clock", str(fixture), str(recording)]
        if "close_draw" in original:
            args.append("--with-disc-close")
        completed = subprocess.run(args, cwd=work, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, encoding="utf-8", timeout=15)
        report["recorded_clock"] = {"exit_code": completed.returncode, "output": completed.stdout.strip()}
        print(completed.stdout.strip(), flush=True)
        assert completed.returncode == 0, report["recorded_clock"]
        with running([str(app), "--config", str(config)], work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            seen("FDPS CD source CD1/02 ")
            for key in ("DOWN", "DOWN", "ENTER"):
                controls.key(key, fast=True)
            seen("FDPS disc prompt waits for CD2")
            compare_prompt("disc2-prompt")
            controls.key("ENTER", fast=True)
            seen("FDPS disc prompt acknowledged")
            compare_prompt("disc2-prompt-ack")
            series = report["series"]["ready"] = {}
            # Bind WGC and background input during the disc delay, before the first field frame.
            with capture_series(controls, "ready", series, size=SIZE, interval_ms=9, max_ms=36000) as directory, \
                    controls.pulse_session():
                seen("FDPS first field ready", timeout=25, interval=.002)
                for x in (11, 12):
                    controls.key("RIGHT", pulse_ms=4)
                    seen(f"FDPS field cursor ({x},18) camera (3,12)", interval=.002)
                    delivery = controls.trace[-1]["delivery"]
                    assert int(delivery["hwnd"], 16) == int(series["ready"]["hwnd"], 16)
                    series.setdefault("cursor_delivery", []).append(delivery)
                report["audio"] = check_music_source(log, "turn 3 battlefield", 2, 5, track)
                # Two joint sprite and palette cycles allow for host presentation jitter.
                time.sleep(6.8)
            text = log.read_text(encoding="utf-8").split("FDPS field cursor (12,18) camera (3,12)", 1)[1]
            reads = [(int(tick), int(phase)) for tick, phase in re.findall(
                r"^FDPS field HUD \(12,18\) clock=(\d+) phase=(\d+) ", text, re.MULTILINE)]
            assert reads and all(HUD_POSES[(clock // 4) & 3] == phase for clock, phase in reads), reads
            observed_phases = {phase for _, phase in reads}
            matches, phase_matches = {}, {}
            for row in series["frames"]:
                if row["arrival_tick_ms"] < series["cursor_delivery"][-1]["down_tick_ms"]:
                    continue
                with Image.open(directory / row["file"]) as frame:
                    assert frame.size == SIZE
                    fingerprint = sha256(frame.convert("RGB").tobytes()).digest()
                for name in reference.get(fingerprint, ()):
                    matches.setdefault(name, row["file"])
                for name, native_phase, sdl_phase in phase_reference.get(fingerprint, ()):
                    if sdl_phase in observed_phases:
                        phase_matches.setdefault(name, dict(file=row["file"], original=native_phase, sdl=sdl_phase))
            series["pairs"] = matches
            series["same_phase_pairs"] = {name: pair for name, pair in phase_matches.items() if name not in matches}
            assert save.read_bytes() == initial

            # Return to the original save position before writing the current active snapshot.
            controls.key("LEFT", fast=True)
            controls.key("LEFT", fast=True)
            seen("FDPS field cursor (10,18) camera (3,12)")
            controls.key("ENTER", fast=True)
            seen("FDPS field system menu ready choice=0 disabled=0")
            controls.key("ENTER", fast=True)
            font = setup_glyphs()
            expect_desktop(driver, process, work / "save-menu.bmp", font, report["checkpoints"], (171, 482, "保存"))
            original_write = save.stat().st_mtime_ns
            controls.key("TAB", fast=True)
            controls.key("ENTER", fast=True)
            expect_desktop(driver, process, work / "saved.bmp", font, report["checkpoints"], (44, 350, "已保存活动快照"))
            assert save.stat().st_mtime_ns != original_write and save.read_bytes() == initial
            report["save"] = fact(save)
        verify(checks)
        phase_pairs = series["same_phase_pairs"]
        print(f"Event 44 original reload: {len(matches)} direct and {len(phase_pairs)} same-HUD-phase WGC matches out of 16, "
              f"{len(initial)}/{len(initial)} save bytes equal")
        missing = [name for names in reference.values() for name in names if name not in matches and name not in phase_pairs]
        assert not missing, f"Missing complete original frames: {', '.join(missing)}"
        kept = set(matches.values()) | {pair["file"] for pair in phase_pairs.values()}
        for row in series["frames"]:
            path = directory / row["file"]
            assert path.resolve(strict=True).parent == directory
            if path.name not in kept:
                path.unlink()
        report["passed"] = True
    finally:
        if save.is_file() and save.read_bytes() == initial:
            save.unlink()
        (work / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
