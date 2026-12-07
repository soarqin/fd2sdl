"""Check a portable campaign handoff with real window input and save readback."""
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
from fdps_campaign_fixture import PRESET, STAGE17, STAGE18
from fdps_campaign_handoff_fixture import FINAL_FUNDS, NEXT, START, make_handoff_fixture


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="handoff-", dir=artifacts))
    bundle = work / "campaign bundle"
    config, save, expected = make_handoff_fixture(bundle)
    pack1, pack2 = (bundle / f"install/cd{number}/PACK.VFS" for number in (1, 2))
    exchange = work / "exchange/PACK.VFS"
    exchange.parent.mkdir()
    exchange.write_bytes(pack1.read_bytes())
    settings = config.read_text(encoding="utf-8")
    config.write_text(settings.replace("[paths]\n", f"[paths]\ncd2_dir = {exchange.parent.as_posix()}\n", 1),
                      encoding="utf-8")
    sources = [config, bundle / PRESET, bundle / START, bundle / NEXT, pack1, pack2]
    before = list(map(fact, sources))
    original_save = save.read_bytes()
    report = {"exe": fact(app), "sources": before, "processes": [], "checkpoints": [], "clicks": [], "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1", SDL_PREFERRED_LOCALES="zh_CN",
               FDPSSDL_SAVE_PATH=str(save))
    font = setup_glyphs()

    try:
        with running([str(app), "--config", str(config)], work, env, work / "handoff.log",
                     driver, report["processes"]) as process:
            controls = Capture(driver, process, work, startup_skip=False)

            def expect(name, *labels):
                expect_desktop(driver, process, work / f"{name}.bmp", font, report["checkpoints"], *labels)

            def click(x, y):
                background_click(driver, process, report, x, y)

            expect("menu", (37, 248, "新游戏"))
            click(74, 253)
            expect("start", *STAGE17, (305, 482, "路线预览"), (610, 169, "HP 357"))
            controls.key("SPACE")
            controls.key("DOWN")
            expect("route", *STAGE17, (44, 190, "光标 (0, 1)"), (305, 482, "F6 到目标待机"))
            click(352, 486)
            pending = (*STAGE17, (44, 282, "目标关卡 18  回合 1"), (44, 314, "需要 CD2"))
            expect("pending", *pending)
            controls.key("ESC")
            expect("canceled", *STAGE17, (44, 94, "已取消交接"), (44, 190, "光标 (0, 1)"),
                   (439, 482, "F8 继续过关"), (610, 169, "HP 357"))
            assert save.read_bytes() == original_save
            click(489, 486)
            expect("reopened", *pending)
            controls.key("ENTER")
            expect("wrong-disc", *pending, (44, 350, "无法进入下一关"),
                   (44, 380, "CD2 PACK.VFS disc number does not match"))
            assert save.read_bytes() == original_save
            exchange.write_bytes(pack2.read_bytes())
            controls.key("ENTER")
            expect("preparation", (44, 106, "关卡 18"), (240, 106, "CD2"), (552, 106, f"资金 {FINAL_FUNDS}"))
            controls.key("ESC")
            arrival = (*STAGE18, (184, 148, "回合 1"), (44, 190, "光标 (2, 2)"), (610, 169, "HP 357"),
                       (520, 207, "等级 9   EXP 35"), (520, 448, "单位 2  SIDE 2  ICON 7"))
            expect("arrival", *arrival, (305, 482, "路线预览"))
            assert save.read_bytes() == original_save
            controls.key("ENTER")
            click(207, 489)
            expect("saved", *STAGE18, (44, 350, "已保存活动快照"))
            assert save.read_bytes() == expected
            click(74, 489)
            expect("reload", *STAGE18, (44, 282, "目标关卡 18  回合 1"), (37, 482, "确认读取"))
            controls.key("ENTER")
            expect("restored", *arrival, (305, 482, "路线预览"))
            assert save.read_bytes() == expected
            report["save"] = fact(save)
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        assert list(map(fact, sources)) == before
        report["passed"] = True
        print(f"fdps campaign handoff: {len(report['checkpoints'])} WGC checkpoints, "
              f"{len(expected)} save bytes match, {len(before)} input hashes match")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
