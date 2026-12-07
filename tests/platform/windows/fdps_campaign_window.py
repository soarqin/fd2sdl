"""Verify the configured campaign with WGC and owned background input."""
import json
import os
from pathlib import Path
import sys
import tempfile
import time

from fdps_intro_window import expect_desktop
from fdps_target_window import background_click
from launcher_windows_test import ROOT, setup_glyphs
from run_original_comparison import Capture, driver_call, running
from fd2_app_mix_capture import AppMixCapture, fact
from fdps_battle_music_fixture import music_capture_env
from fdps_campaign_fixture import (
    CAPTURE_MS, MISSING_SPELL_CONFIG, TAVERN_ONLY_CONFIG, TAVERN_SAVE, campaign_sources, check_campaign, check_campaign_pcm,
    check_campaign_start_alias, check_tavern_only, make_campaign_fixture,
)


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="campaign-", dir=artifacts))
    config, save = make_campaign_fixture(work / "release bundle", external_preset=True)
    before = campaign_sources(config)
    report = {"exe": fact(app), "sources": before, "processes": [], "checkpoints": [], "clicks": [], "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1", SDL_PREFERRED_LOCALES="zh_CN")
    font = setup_glyphs()
    command = [str(app), "--config", str(config)]

    def controls(process):
        capture = Capture(driver, process, work, startup_skip=False)

        def press(*keys):
            buttons = {"F6": (350, 486), "F7": (489, 486), "F8": (489, 486),
                       "F9": (628, 486), "F10": (759, 486), "F11": (759, 518)}
            for key in keys:
                if key in buttons:
                    background_click(driver, process, report, *buttons[key])
                else:
                    capture.key(key)

        def expect(name, *labels, pixels=()):
            expect_desktop(driver, process, work / (name + ".bmp"), font, report["checkpoints"], *labels, pixels=pixels)

        return press, expect

    try:
        pcm = work / "pcm"
        capture_env = dict(env, FDPSSDL_SAVE_PATH=str(save), **music_capture_env(pcm, CAPTURE_MS))
        with running(command, work, capture_env, work / "campaign.log", driver, report["processes"]) as process:
            key, expect = controls(process)
            expect("campaign-menu", (37, 248, "新游戏"))
            mix = AppMixCapture(pcm, process.pid, CAPTURE_MS)
            check_campaign(key, lambda x, y: background_click(driver, process, report, x, y), expect, save,
                           lambda: mix.start(process))
            time.sleep(0.15)
            report["mix"] = mix.finish(process)
            report["ending_pcm"] = check_campaign_pcm(mix.wav)
            key("ESC")
            assert process.wait(timeout=5) == 0
        start = config.with_name("start.sav")
        alias_command = [str(app), "--config", str(config.with_name(MISSING_SPELL_CONFIG))]
        with running(alias_command, work, dict(env, FDPSSDL_SAVE_PATH=str(start)), work / "alias.log",
                     driver, report["processes"]) as process:
            key, expect = controls(process)
            expect("campaign-alias-menu", (37, 248, "新游戏"))
            check_campaign_start_alias(key, expect, start)
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        tavern_command = [str(app), "--config", str(config.with_name(TAVERN_ONLY_CONFIG))]
        tavern_save = config.with_name(TAVERN_SAVE)
        with running(tavern_command, work, dict(env, FDPSSDL_SAVE_PATH=str(tavern_save)), work / "tavern.log",
                     driver, report["processes"]) as process:
            key, expect = controls(process)
            expect("tavern-only-menu", (37, 248, "新游戏"))
            check_tavern_only(key, lambda x, y: background_click(driver, process, report, x, y), expect, tavern_save)
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        assert campaign_sources(config) == before
        report["passed"] = True
        print(f"fdps campaign: {len(report['checkpoints'])} WGC checkpoints, {report['ending_pcm']}")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
