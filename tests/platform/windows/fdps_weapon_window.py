"""Check chained attacks and timed statuses through the Windows battle window."""
import json
import os
from pathlib import Path
import sys
import tempfile
import time

from PIL import Image

from fdps_intro_window import expect_desktop
from fdps_snapshot_window import capture_series
from fdps_target_window import background_click
from launcher_windows_test import ROOT, check_glyphs, setup_glyphs
from run_original_comparison import Capture, driver_call, running

from fd2_app_mix_capture import fact
from fdps_weapon_fixture import completed_weapon_save, make_weapon_fixture


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="weapon-effects-", dir=artifacts)).resolve(strict=True)
    config, source, plain = make_weapon_fixture(work)
    save = work / "current.sav"
    initial = source.read_bytes()
    save.write_bytes(initial)
    inputs = (config, source, *(path for path in sorted((work / "target-install").rglob("*")) if path.is_file()))
    before = [fact(path) for path in inputs]
    report = {"sources": before, "processes": [], "clicks": [], "checkpoints": [], "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_AUDIO_DRIVER="dummy", SDL_PREFERRED_LOCALES="zh_CN")
    font = setup_glyphs()
    round5 = (184, 148, "回合 5")
    round6 = (184, 148, "回合 6")
    try:
        with running([str(app), "--config", str(config)], work, env, work / "run.log",
                     driver, report["processes"]) as process:
            keys = Capture(driver, process, work, startup_skip=False)

            def click(x, y):
                return background_click(driver, process, report, x, y)

            def expect(name, *labels):
                expect_desktop(driver, process, work / f"{name}.bmp", font, report["checkpoints"], *labels)

            def exchange(name):
                labels = ("攻击 1/2", "攻击 2/2", "反击 1/2", "反击 2/2")
                record = report[name] = {}
                with capture_series(keys, name, record) as series:
                    delivery = click(489, 486)
                    assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                    time.sleep(4.3)

                matching = {label: [] for label in labels}
                for frame in record["frames"]:
                    with Image.open(series / frame["file"]) as image:
                        assert image.size == (840, 532)
                        if image.getpixel((294, 258))[:3] != (0, 255, 0):
                            continue
                        for label in labels:
                            try:
                                check_glyphs(font, image, 305, 482, label)
                            except AssertionError:
                                continue
                            check_glyphs(font, image, *round5)
                            matching[label].append(frame["index"])
                            break
                record["matching"] = matching
                runs = list(matching.values())
                assert all(runs) and all(a[-1] < b[0] for a, b in zip(runs, runs[1:])), matching

            expect("menu", (37, 248, "继续"))
            click(74, 253)
            expect("battle", (44, 148, "关卡 17"), round5, (690, 207, "中毒 2"))
            for key in ("SPACE", "RIGHT", "DOWN"):
                keys.key(key)
            click(489, 486)
            forecast = (44, 102, "攻击目标 2   命中 100%   暴击 20%   HP -8   连击 2 次")
            expect("forecast", forecast)
            click(74, 274)
            expect("locked-target", (520, 448, "单位 2  SIDE 0  ICON 9"), (520, 190, "限制 2"))
            keys.key("TAB")
            expect("forecast-returned", forecast)
            assert save.read_bytes() == initial

            exchange("player")
            expect("committed", round5, (610, 169, "HP 588"), (439, 482, "F8 下一回合"))
            exchange("enemy")
            expect("round-tick", round6, (610, 169, "HP 516"), (690, 207, "中毒 1"))
            for key in ("ENTER", "TAB", "ENTER"):
                keys.key(key)
            expect("saved", round6, (44, 350, "已保存活动快照"))
            expected = completed_weapon_save(plain)
            assert save.read_bytes() == expected
            report["save"] = fact(save)

            click(74, 489)
            expect("load-pending", (44, 282, "目标关卡 17  回合 6"), (44, 314, "需要 CD1"))
            click(74, 489)
            expect("reloaded", round6, (610, 169, "HP 516"), (690, 207, "中毒 1"))
            keys.key("DOWN")
            expect("locked-reloaded", (520, 448, "单位 2  SIDE 0  ICON 9"), (520, 190, "限制 1"))
            assert save.read_bytes() == expected
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        assert [fact(path) for path in inputs] == before
        report["passed"] = True
        print(f"fdps weapon effects: 8 ordered SAF clips, {len(report['checkpoints'])} WGC checkpoints, "
              f"{len(expected)} saved bytes matched, {len(before)} unchanged sources")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
