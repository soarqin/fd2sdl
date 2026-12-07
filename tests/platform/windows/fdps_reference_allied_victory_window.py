"""Compare the allied last strike in the original first battle with the Windows port."""
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_windows_job import owned_job_required
from fdps_intro_window import skip_opening
from fdps_reference_defeat_window import reference_entries
from fdps_reference_first_victory_window import SIZE, compare_checkpoint, reference_rgb, verify_victory_wait
from fdps_snapshot_window import capture_series, wait_for_wgc_frame
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def run(app, driver, artifacts, install, cd1, cd2, recording):
    protected = (install, cd1, cd2, recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt = recording / "report.json"
    native = json.loads(receipt.read_bytes())
    assert native["passed"] and native["result_render_callers"] == ["0x1074e", "0x2be91"]
    script = "ICONANI.VFS/WIN00.DAT"
    assert native["victory"] == dict(turn=20, result=2, resource=script)
    assert native["fixture"]["turn_fixture"] == 20 and not native["fixture"]["patches"]
    fixture, title_ref = recording / "dos/FDE.SAV", recording / "title-wgc.png"
    page = next(row for row in native["checkpoints"] if row.get("name") == "victory-page-one")
    page_ref = recording / f"victory-page-one-{page['capture_sample']}-wgc.png"
    sources = reference_entries(recording, (fixture, title_ref, page_ref, receipt))
    fixture_sha = native["fixture"]["sha256"]
    assert sources[0][1]["sha256"] == fixture_sha

    water_path = recording / "water-frames"
    water_receipt = water_path / "report.json"
    water = json.loads(water_receipt.read_bytes())
    bands = water["bands"]
    assert water["schema"] == 1 and water["fixture"] == fixture_sha
    assert [band["bank"] for band in bands] == list(range(5))
    field_refs = [water_path / f"bank{band['bank']}.png" for band in bands]
    sources.extend(reference_entries(water_path, (water_receipt, *field_refs)))
    assert all(row["observed_clocks"][-1]["palette_phase"] // 4 == row["bank"] for row in bands)
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    assert water["original"]["FDPS.EXE"] == identity["installation"]["FDPS.EXE"]["sha256"]
    assert water["original"]["FDPS1.cue"] == identity["disc"]["1"]["cue"]["sha256"]
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    sources.extend((disc / "PACK.VFS", identity["disc"][str(number)]["pack"])
                   for number, disc in enumerate((cd1, cd2), 1))
    tracks = (2, 14, 4)
    music = [cd1 / "audio" / f"track{track:02d}.ogg" for track in tracks]
    sources.extend((path, fact(path)) for path in (app, driver, *music, cd1 / "FD1.VID", cd1 / "FD1.AUD"))
    verify(sources)
    initial = fixture.read_bytes()
    assert len(initial) == 22987
    title, page_pixels = reference_rgb(title_ref), reference_rgb(page_ref)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="allied-victory-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts and not any(work.is_relative_to(path) for path in protected)
    config, log, save = (work / name for name in ("reference.cfg", "run.log", "FDE.SAV"))
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    save.write_bytes(initial)
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="app=trace,audio=debug", SDL_PREFERRED_LOCALES="zh_CN")
    report = dict(reference=str(recording), fixture=fixture_sha, candidate=fact(app),
                  checkpoints=[], processes=[], keys=[], series={}, passed=False)

    def seen(response, *, start=0, timeout=12):
        deadline = time.monotonic() + timeout
        while process.poll() is None and time.monotonic() < deadline:
            output = log.read_text(encoding="utf-8")[start:]
            if response in output:
                return output
            time.sleep(.02)
        raise AssertionError(f"Missing game response {response!r}; see {log}")

    def press(key, response, timeout=12):
        start = len(log.read_text(encoding="utf-8"))
        controls.key(key, fast=True)
        return seen(response, start=start, timeout=timeout)

    try:
        with running([str(app), "--config", str(config)], work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            seen("FDPS CD source CD1/02 ")
            title_series = report["series"]["title"] = {}
            with capture_series(controls, "title", title_series, size=SIZE, interval_ms=8, max_ms=5000) as title_folder:
                assert wait_for_wgc_frame(title_folder, title, 2.0)
            for key in ("DOWN", "DOWN"):
                controls.key(key, fast=True)
            press("ENTER", "FDPS first field ready", timeout=25)
            press("UP", "FDPS field cursor (15,18)")
            press("ENTER", "FDPS field movement ready at (15,18)")
            press("ENTER", "FDPS field unit menu ready")
            press("DOWN", "FDPS field menu choice=3")
            handoff = report["series"]["handoff"] = {}
            with capture_series(controls, "victory-handoff", handoff, size=SIZE, interval_ms=8,
                                max_ms=70000, frame_limit=2300) as folder:
                output = press("ENTER", "FDPS opening dialogue ", timeout=60)
                delivery = controls.trace[-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(handoff["ready"]["hwnd"], 16)
                assert "FDPS field attack actor=2 target=22 HP=100/36->100/0 " in output
                report["wait"] = verify_victory_wait(output, f"FDPS field victory {script}")
                wait_for_wgc_frame(folder, page_pixels, 1.7, after_ms=delivery["down_tick_ms"])
            assert save.read_bytes() == initial

        markers = (r"FDPS field units removed: \d+ palette=(\d+)",
                   r"FDPS field AI final frame palette=(\d+) clock=\d+ wait=[01]",
                   r"FDPS field victory frame presented clock=\d+ palette=(\d+) wait=[01]")
        draws = [list(re.finditer(marker, output)) for marker in markers]
        assert all(len(group) == 1 for group in draws)
        assert draws[0][0].end() < draws[1][0].start() < draws[2][0].start()
        phases = report["palette_phases"] = [int(group[0][1]) for group in draws]
        # 先按 SDL 提交的 DAC 相位选择原版实拍，再用完整画面判定通过。
        field_ref = field_refs[phases[-1] // 4]
        with Image.open(field_ref) as image:
            assert image.size == SIZE
            field = image.convert("RGB")
        paths = [folder / frame["file"] for frame in handoff["frames"]
                 if frame["arrival_tick_ms"] >= delivery["down_tick_ms"]]
        exact_field = compare_checkpoint("victory-field", field_ref, field, work / "victory-field.png", paths, report)
        exact_page = compare_checkpoint("victory-first-page", page_ref, page_pixels,
                                        work / "victory-first-page.png", paths, report)
        assert [(b - a) % 20 for a, b in zip(phases, phases[1:])] == [1, 1], phases
        text = log.read_text(encoding="utf-8")
        assert re.findall(r"FDPS CD source (CD1/\d\d .+)", text) == [
            f"CD1/{track:02d} {path.as_posix()}" for track, path in zip(tracks, music)]
        assert "FDPS field attack source FIGACT.VFS/ACT012.SAF sample 0" in text
        assert "FDPS field SFX MISC.VFS/BASEANI.VFS/EXPLO.SAF frame=2" in text
        verify(sources)
        print(f"Allied victory: {int(exact_field) + int(exact_page)}/2 exact 640x400 WGC checkpoints, "
              f"terrain phases {phases}, 3 CD sources, 2 effect sources and {len(initial)} unchanged save bytes.",
              flush=True)
        assert exact_field and exact_page
        for frames_dir, series in ((title_folder, title_series), (folder, handoff)):
            for row in series["frames"]:
                (frames_dir / row["file"]).unlink()
        report["passed"] = True
    finally:
        if save.is_file() and save.resolve(strict=True).parent == work and save.read_bytes() == initial:
            save.unlink()
        (work / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
