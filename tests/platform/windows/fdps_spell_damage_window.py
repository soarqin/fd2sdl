"""Check damage intervals and absorption on the owned FDPS window."""
import json
import os
from pathlib import Path
import sys
import tempfile

from fdps_intro_window import expect_desktop
from fdps_target_window import background_click
from launcher_windows_test import ROOT, setup_glyphs
from run_original_comparison import Capture, driver_call, running

from fdps_spell_damage_fixture import make_fixture
from fd2_app_mix_capture import fact


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="damage-", dir=artifacts))
    config, save, _ = make_fixture(work)
    sources = (config, save, *(path for path in sorted((work / "target-install").rglob("*")) if path.is_file()))
    before = [fact(path) for path in sources]
    report = {"sources": before, "processes": [], "clicks": [], "checkpoints": [], "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_AUDIO_DRIVER="dummy", SDL_PREFERRED_LOCALES="zh_CN")
    font = setup_glyphs()
    stage = (44, 148, "关卡 17")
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
            expect("battle", stage, (610, 169, "HP 600"), (610, 190, "MP 6"))
            keys.key("SPACE")
            click(628, 486)
            expect("spell-list", stage, (205, 260, "法术 1   伤害   MP 4   射程 4   区域 2"))
            keys.key("ENTER")
            expect("first-target", stage, (44, 102, "法术目标 2   影响 2   HP -153~169   命中 100%"),
                   (520, 448, "单位 1  SIDE 0  ICON 8"))
            click(74, 274)
            expect("second-target", stage, (44, 102, "法术目标 2   影响 2   HP -405~449"),
                   (520, 448, "单位 2  SIDE 0  ICON 9"))
            keys.key("ESC")
            expect("canceled", stage, (205, 230, "法术列表 1/5"), (610, 190, "MP 6"))
            click(260, 294)
            keys.key("ENTER")
            expect("drain-preview", stage, (44, 102, "法术目标 2   HP -67~74   MP -3"))
            click(628, 486)
            expect("drain-committed", stage, (44, 94, "已施法"), (520, 169, "已行动"),
                   (610, 169, "HP 650"), (610, 190, "MP 6"))
            click(96, 252)
            expect("drained-target", stage, (520, 448, "单位 1  SIDE 0  ICON 8"), (610, 190, "MP 2"))
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        assert [fact(path) for path in sources] == before
        report["passed"] = True
        print(f"fdps spell damage: {len(report['checkpoints'])} WGC checkpoints; {len(before)} unchanged sources")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
