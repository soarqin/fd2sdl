"""Verify physical forecasts, both exchanges and the resulting save with WGC."""
import json
import os
from pathlib import Path
import sys
import tempfile

from fdps_intro_window import expect_desktop
from fdps_target_window import background_click
from launcher_windows_test import ROOT, setup_glyphs
from run_original_comparison import Capture, driver_call, running

from fd2_app_mix_capture import fact
from fdps_physical_fixture import completed_save, make_fixture


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="physical-", dir=artifacts))
    config, source_save, plain = make_fixture(work)
    save = work / "current.sav"
    initial = source_save.read_bytes()
    save.write_bytes(initial)
    sources = (config, source_save, *(path for path in sorted((work / "target-install").rglob("*")) if path.is_file()))
    before = [fact(path) for path in sources]
    report = {"sources": before, "processes": [], "clicks": [], "checkpoints": [], "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_AUDIO_DRIVER="dummy", SDL_PREFERRED_LOCALES="zh_CN")
    font = setup_glyphs()
    stage = (44, 148, "关卡 17")
    round5 = (184, 148, "回合 5")
    round6 = (184, 148, "回合 6")
    try:
        with running([str(app), "--config", str(config)], work, env, work / "run.log",
                     driver, report["processes"]) as process:
            keys = Capture(driver, process, work, startup_skip=False)

            def click(x, y):
                background_click(driver, process, report, x, y)

            def expect(name, *labels):
                expect_desktop(driver, process, work / f"{name}.bmp", font, report["checkpoints"], *labels)

            expect("menu", (37, 248, "继续"))
            click(74, 253)
            expect("battle", stage, round5, (610, 169, "HP 600"))
            for key in ("SPACE", "RIGHT", "DOWN"):
                keys.key(key)
            click(489, 486)
            first = (44, 102, "攻击目标 2   命中 100%   暴击 100%   HP -8")
            expect("attack-forecast", first, (520, 448, "单位 1  SIDE 0  ICON 8"), (439, 482, "F7 攻击"))
            click(74, 274)
            expect("miss-forecast", (44, 102, "攻击目标 2   命中 0%   暴击 100%   HP -0"), (520, 448, "单位 2  SIDE 0  ICON 9"))
            keys.key("ESC")
            expect("target-canceled", round5, (44, 190, "光标 (1, 1)"), (44, 102, "距离 2 格"))
            assert save.read_bytes() == initial
            click(489, 486)
            expect("forecast-restored", first)
            click(489, 486)
            expect("player-attack", (44, 94, "已暴击"), (305, 482, "攻击"))
            expect("enemy-counter", (305, 482, "反击"))
            expect("player-committed", round5, (610, 169, "HP 594"), (439, 482, "F8 下一回合"))
            click(489, 486)
            expect("enemy-attack", round5, (305, 482, "攻击"))
            expect("player-counter", round5, (305, 482, "反击"))
            expect("next-round", round6, (610, 169, "HP 588"))
            for key in ("ENTER", "TAB", "ENTER"):
                keys.key(key)
            expect("saved", round6, (44, 350, "已保存活动快照"))
            expected = completed_save(plain)
            assert save.read_bytes() == expected
            report["save"] = fact(save)
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        assert [fact(path) for path in sources] == before
        report["passed"] = True
        print(f"fdps physical attack: {len(report['checkpoints'])} WGC checkpoints; {len(expected)} saved bytes matched; {len(before)} unchanged sources")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
