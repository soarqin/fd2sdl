"""Verify authored campaign transitions through the Windows desktop."""
from contextlib import contextmanager
import json
import os
from pathlib import Path
import sys
import tempfile

from fdps_battle_flow_window import matching_frames
from fdps_intro_window import expect_desktop
from fdps_snapshot_window import capture_series
from fdps_target_window import background_click
from launcher_windows_test import ROOT, setup_glyphs
from run_original_comparison import Capture, driver_call, running
from fd2_app_mix_capture import fact
from fdps_battle_music_fixture import music_capture_env, start_music_capture
from fdps_campaign_progression_fixture import check_progression
from fdps_campaign_victory_fixture import (
    VICTORY_CAPTURE_MS, check_victory_music, check_victory_window, make_victory_window_fixture,
)


def run(app, driver, artifacts, ffmpeg=None, *, progression=False):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="progression-" if progression else "victory-", dir=artifacts))
    report = {"exe": fact(app), "checkpoints": [], "clicks": [], "processes": [], "passed": False}
    env = {name: value for name, value in os.environ.items() if not name.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1", SDL_PREFERRED_LOCALES="zh_CN")
    pcm = work / "pcm"
    if ffmpeg:
        env.update(music_capture_env(pcm, VICTORY_CAPTURE_MS))
    font = setup_glyphs()

    @contextmanager
    def launch(name, config, save):
        with running([str(app), "--config", str(config)], work, dict(env, FDPSSDL_SAVE_PATH=str(save)), work / f"{name}.log",
                     driver, report["processes"]) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            capture_ready = None

            def expect(name, *labels, pixels=()):
                expect_desktop(driver, process, work / f"{name}.bmp", font, report["checkpoints"], *labels, pixels=pixels)

            def click(x, y):
                delivery = background_click(driver, process, report, x, y)
                if capture_ready:
                    assert int(delivery["hwnd"], 16) == int(capture_ready["hwnd"], 16)

            @contextmanager
            def capture(name, *, label=None, pixels=()):
                nonlocal capture_ready
                record = report[name] = {}
                with capture_series(controls, name, record) as series:
                    capture_ready = record["ready"]
                    try:
                        yield
                    finally:
                        capture_ready = None
                if label:
                    record["matches"] = matching_frames(series, record, font, pixels, label)

            yield process, controls.key, click, expect, capture
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0

    try:
        if progression:
            @contextmanager
            def progression_window(name, config, save):
                with launch(name, config, save) as (_, *controls):
                    yield controls

            check_progression(app, work, progression_window, report)
        else:
            config, save, expected, sources = make_victory_window_fixture(work / "campaign bundle", ffmpeg)
            before = report["sources"] = list(map(fact, sources))
            with launch("victory", config, save) as (process, key, click, expect, capture):
                start_music = (lambda: start_music_capture(pcm, process, VICTORY_CAPTURE_MS)) if ffmpeg else None
                mix = check_victory_window(key, click, expect, capture, save, expected, report, start_music=start_music)
                if mix:
                    report["music"] = check_victory_music(mix, process)
                    print(f"fdps victory audio: {report['music']['summary']['frames']} frames, {report['music']['ending_frames']}")
                else:
                    report["music"] = "FFmpeg unavailable"
                    print("fdps victory audio skipped: FFmpeg unavailable")
            assert list(map(fact, sources)) == before
            print(f"fdps victory flow: {len(report['checkpoints'])} WGC checkpoints, {len(expected)} save bytes match, "
                  "reward item, both readback directions and both endings verified")
        report["passed"] = True
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    progression = sys.argv[1:2] == ["--progression"]
    run(*(Path(arg).resolve() for arg in sys.argv[2 if progression else 1:]), progression=progression)
