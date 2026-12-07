"""Verify ordered battle SAF playback, app-mix output and cleanup on the owned HWND."""
import json
import os
from pathlib import Path
import sys
import tempfile

from PIL import Image, ImageDraw

from fdps_fmv_window import wait_finished
from fdps_snapshot_window import capture_series
from fd2_app_mix_capture import AppMixCapture, fact
from run_original_comparison import Capture, normalize, running

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tests/fdps"))
from fdps_resume_fixture import BATTLE_BACKGROUND, BATTLE_MEMBERS, BATTLE_POSITIONS, BATTLE_STRIPE, BATTLE_Y
from fdps_resume_fixture import check_battle_pcm, make_battle_install


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="battle-saf-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts
    install, capture = work / "install", work / "mix"
    install.mkdir()
    capture.mkdir()
    make_battle_install(install)
    config = work / "fdpssdl.cfg"
    config.write_text("[paths]\ngame_dir=install\n", encoding="utf-8")
    sources = (config, *sorted(install.glob("*.VFS")))
    before = [fact(source) for source in sources]
    report = {"exe": fact(app), "sources": before, "processes": [], "series": {}, "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1")
    mix_env = dict(env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(capture), FDPSSDL_APP_PCM_CAPTURE_MAX_MS="20000")
    command = [str(app), "--battle-saf", *BATTLE_MEMBERS]

    frames = []
    for x, rgb in BATTLE_POSITIONS:
        image = Image.new("RGB", (320, 200), BATTLE_BACKGROUND)
        ImageDraw.Draw(image).rectangle((x, BATTLE_Y, x + 23, BATTLE_Y + 23), fill=rgb)
        for pixel, stripe in enumerate(BATTLE_STRIPE):
            image.putpixel((x + pixel % 24, BATTLE_Y + 22 + pixel // 24), stripe)
        frames.append(image)
    frame_index = {image.tobytes(): i for i, image in enumerate(frames)}

    try:
        with running(command, work, mix_env, work / "natural.log", driver, report["processes"],
                     settings=config) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            controls.wait(frames[0], startup=True, timeout=8)
            mix = AppMixCapture(capture, process.pid, 20000)
            mix.start(process)
            record = report["series"]
            with capture_series(controls, "battle-saf", record, size=(640, 400)) as series:
                controls.key("ENTER")
                delivery = controls.trace[-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                record["delivery"] = delivery
                record["end_title"] = wait_finished(process, delivery, "FDPS-SDL SAF - Finished, Esc to close")
            order = []
            for frame in record["frames"]:
                with Image.open(series / frame["file"]) as image:
                    assert image.size == (640, 400)
                    order.append(frame_index[normalize(image).tobytes()])
            assert sorted(set(order)) == list(range(4)) and order == sorted(order), order
            record["image_order"] = order
            report["capture"] = mix.finish(process)
            report["pcm_runs"] = check_battle_pcm(mix.wav)
            controls.key("ESC")
            assert process.wait(timeout=5) == 0

        with running(command, work, env, work / "skip.log", driver, report["processes"],
                     settings=config) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            controls.wait(frames[0], startup=True, timeout=8)
            controls.key("ENTER")
            controls.wait(frames[1], timeout=2)
            controls.key("ESC")
            assert process.wait(timeout=5) == 0

        invalid = [*command[:-1], "FIGHT.VFS/BROKEN.SAF"]
        with running(invalid, work, env, work / "malformed.log", driver, report["processes"],
                     settings=config, expected_exit=1) as process:
            assert process.wait(timeout=5) == 1
        log = (work / "malformed.log").read_text(encoding="utf-8")
        assert "Missing or invalid battle SAF: FIGHT.VFS/BROKEN.SAF" in log
        assert before == [fact(source) for source in sources]
        report["passed"] = True
        print(f"battle SAF: {len(order)} WGC frames across 4 exact images, 2 PCM cues, {len(before)} unchanged inputs")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
