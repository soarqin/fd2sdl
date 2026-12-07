"""Check immunity markers and commit feedback on an owned FDPS window."""
import json
import os
from pathlib import Path
import sys
import tempfile

from fdps_intro_window import expect_desktop
from fdps_target_window import background_click
from launcher_windows_test import ROOT, setup_glyphs
from run_original_comparison import Capture, driver_call, running

from fdps_spell_immunity_fixture import make_fixture
from fd2_app_mix_capture import fact


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="immunity-", dir=artifacts))
    config, save, _ = make_fixture(work)
    inputs = (config, save, *(p for p in sorted((work / "target-install").rglob("*")) if p.is_file()))
    before = [fact(p) for p in inputs]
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
                return background_click(driver, process, report, x, y)

            def expect(name, *labels, pixels=()):
                expect_desktop(driver, process, work / f"{name}.bmp", font, report["checkpoints"], *labels, pixels=pixels)

            expect("menu", (37, 248, "继续"))
            click(74, 253)
            expect("battle", stage, (610, 190, "MP 6"))
            keys.key("SPACE")
            click(628, 486)
            expect("list", stage, (205, 260, "法术 1   限制   MP 4   射程 4"))
            keys.key("ENTER")
            preview = (44, 102, "法术目标 3   影响 1   本回合无法行动   免疫 2")
            expect("immunity-preview", stage, preview, (520, 448, "单位 1  SIDE 0  ICON 8"),
                   pixels=((70, 265, (128, 199, 169)),))
            keys.key("ESC")
            expect("canceled", stage, (205, 230, "法术列表 1/1"), (610, 190, "MP 6"))
            keys.key("ENTER")
            expect("immunity-reopened", stage, preview)
            click(628, 486)
            expect("immunity-committed", stage, (44, 94, "有目标免疫"), (520, 169, "已行动"), (610, 190, "MP 2"))
            click(74, 252)
            expect("susceptible-target", stage, (520, 169, "已行动"), (520, 448, "单位 3  SIDE 0  ICON 10"))
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        assert [fact(p) for p in inputs] == before
        report["passed"] = True
        print(f"fdps spell immunity: {len(report['checkpoints'])} WGC checkpoints; {len(before)} unchanged sources")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
