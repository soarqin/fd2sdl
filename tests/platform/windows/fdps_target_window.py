"""Verify target selection, action preview and round handoff on owned FDPS windows."""
import json
import os
from pathlib import Path
import sys
import tempfile
import time

from PIL import Image

from fdps_intro_window import expect_desktop
from fdps_snapshot_window import capture_series
from launcher_windows_test import ROOT, check_glyphs, setup_glyphs
from fd2_app_mix_capture import fact
from run_original_comparison import Capture, driver_call, running

sys.path.insert(0, str(ROOT / "tests/fdps"))
from disc_fixture import pack
from fdps_resume_fixture import (
    COUNTER_PREVIEW_PIXELS, TARGET_PREVIEW_PIXELS,
    check_item_discard, check_weapon_change, make_install, make_inventory_config, make_phase_saf, make_target_install,
    target_plain, target_snapshot,
)
from fdps_save_fixture import encrypted_save


def background_click(driver, process, report, x, y):
    receipt = json.loads(driver_call(driver, "click", process, (x, y)))
    assert receipt["pid"] == process.pid and (receipt["x"], receipt["y"]) == (x, y)
    assert all(receipt[key] for key in ("hwnd", "down", "up", "background"))
    report["clicks"].append(receipt)
    return receipt


def check_round(app, driver, work, env, report, font):
    install = work / "round-install"
    install.mkdir()
    make_install(install, extra_misc={"PLYPHASE.SAF": make_phase_saf()})
    config = work / "round.cfg"
    config.write_text("[paths]\ngame_dir=round-install\ncd1_dir=cd1\ncd2_dir=cd2\n", encoding="utf-8")
    sources = (config, *sorted(install.iterdir()), work / "cd1/PACK.VFS", work / "cd2/PACK.VFS")
    before = [fact(path) for path in sources]
    plain = target_plain()
    slots = [0x12A8 + 0x50 * i for i in range(plain[0x30C4])]
    for offset in slots[1:]:
        plain[offset] |= 0x80
    save = work / "round.sav"
    initial = encrypted_save(plain)[0]
    save.write_bytes(initial)

    record = report["round"] = {"sources": before}
    with running([str(app), "--config", str(config)], work, dict(env, FDPSSDL_SAVE_PATH=str(save)),
                 work / "round.log", driver, report["processes"]) as process:
        controls = Capture(driver, process, work, startup_skip=False)

        def expect(name, *labels):
            expect_desktop(driver, process, work / (name + ".bmp"), font, report["checkpoints"], *labels)

        def click(x, y):
            return background_click(driver, process, report, x, y)

        expect("round-menu", (37, 248, "继续"))
        click(74, 253)
        expect("round-before", (184, 148, "回合 5"), (171, 482, "返回"), (610, 169, "HP 600"))
        click(489, 486)
        expect("round-pending-player", (184, 148, "回合 5"), (171, 482, "返回"))
        controls.key("SPACE")
        click(336, 486)
        expect("round-ready", (44, 94, "已待机"), (439, 482, "F8 下一回合"))
        with capture_series(controls, "round-handoff", record) as series:
            delivery = click(489, 486)
            assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
            assert click(489, 486)["hwnd"] == delivery["hwnd"]
            time.sleep(2.15)
        # The second sample lies over unit 0's cyan icon. Its blend with yellow maps to green.
        phase_pixels = (((268, 232, (0, 255, 0)), (381, 284, (0, 255, 255))),
                        ((268, 232, (16, 32, 48)), (381, 284, (0, 255, 0))))
        matches = [[], []]
        for frame in record["frames"]:
            with Image.open(series / frame["file"]) as image:
                assert image.size == (840, 532)
                if frame["index"] == 0:
                    check_glyphs(font, image, 184, 148, "回合 5")
                    check_glyphs(font, image, 439, 482, "F8 下一回合")
                for indices, pixels in zip(matches, phase_pixels):
                    if all(image.getpixel((x, y))[:3] == rgb for x, y, rgb in pixels):
                        check_glyphs(font, image, 184, 148, "回合 6")
                        check_glyphs(font, image, 171, 482, "Esc 完成")
                        indices.append(frame["index"])
        assert all(matches) and 0 < matches[0][0] <= matches[0][-1] < matches[1][0], matches
        record["matching"] = matches
        click(489, 486)
        expect("round-completed", (184, 148, "回合 6"), (171, 482, "返回"), (610, 169, "HP 600"))
        assert save.read_bytes() == initial
        controls.key("ENTER")
        click(207, 489)
        expect("round-saved", (184, 148, "回合 6"), (44, 350, "已保存活动快照"))

        plain[0x30C3] += 1
        for offset in slots:
            plain[offset] &= 0x7f
        assert save.read_bytes() == encrypted_save(plain)[0]
        assert save.with_suffix(".sav.lock").read_bytes() == b""
        record["save"] = fact(save)
        for _ in range(4):
            controls.key("ESC")
        assert process.wait(timeout=5) == 0
    assert before == [fact(path) for path in sources]


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="target-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts
    install, cd1, cd2 = (work / name for name in ("install", "cd1", "cd2"))
    for directory in (install, cd1, cd2):
        directory.mkdir()
    make_target_install(install)
    for directory, tag in ((cd1, b"1"), (cd2, b"2")):
        (directory / "PACK.VFS").write_bytes(pack(tag))
    save = work / "targets.sav"
    save.write_bytes(target_snapshot())
    config = work / "fdpssdl.cfg"
    config.write_text("[paths]\ngame_dir=install\ncd1_dir=cd1\ncd2_dir=cd2\n", encoding="utf-8")
    sources = (save, config, *sorted(install.iterdir()), cd1 / "PACK.VFS", cd2 / "PACK.VFS")
    before = [fact(path) for path in sources]
    report = {"exe": fact(app), "sources": before, "processes": [], "checkpoints": [], "clicks": [],
              "series": {}, "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_PREFERRED_LOCALES="zh_CN")
    font = setup_glyphs()
    try:
        with running([str(app), "--config", str(config)], work, env, work / "fdpssdl.log",
                     driver, report["processes"]) as process:
            controls = Capture(driver, process, work, startup_skip=False)

            def click(x, y):
                return background_click(driver, process, report, x, y)

            def expect(name, *labels):
                frame = work / (name + ".bmp")
                expect_desktop(driver, process, frame, font, report["checkpoints"], *labels)
                return frame

            expect("menu", (37, 248, "继续"))
            click(74, 253)
            expect("origin", (44, 190, "光标 (0, 0)"), (610, 169, "HP 600"))
            controls.key("SPACE")
            click(489, 486)
            expect("out-of-range", (44, 94, "无法选定目标"))
            controls.key("DOWN")
            click(489, 486)
            first = expect("targets", (44, 102, "攻击目标 2"), (44, 190, "光标 (2, 1)"), (439, 482, "F7 播放演出"),
                           (610, 169, "HP 360"))
            with Image.open(first) as shot:
                assert shot.getpixel((51 + 22, 227 + 44))[:3] == (238, 195, 118)
            click(489, 486)
            expect("invalid-counter", (44, 94, "无法播放攻击预览"), (44, 114, "Cannot load ACT008.SAF"),
                   (44, 190, "光标 (2, 1)"), (610, 169, "HP 360"))
            click(72, 272)
            expect("selected", (44, 190, "光标 (1, 2)"), (610, 169, "HP 510"))
            record = report["series"]
            with capture_series(controls, "target-preview", record) as series:
                delivery = click(489, 486)
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                assert click(489, 486)["hwnd"] == delivery["hwnd"]
                time.sleep(3.4)
            matching = {"attack": [], "counter": []}
            expected = (("attack", TARGET_PREVIEW_PIXELS, "攻击预览"), ("counter", COUNTER_PREVIEW_PIXELS, "反击预览"))
            for frame in record["frames"]:
                with Image.open(series / frame["file"]) as shot:
                    assert shot.size == (840, 532)
                    for name, pixels, label in expected:
                        if all(shot.getpixel((x, y))[:3] == rgb for x, y, rgb in pixels):
                            check_glyphs(font, shot, 305, 482, label)
                            matching[name].append(frame["index"])
            assert matching["attack"] and matching["counter"]
            assert 0 < matching["attack"][0] <= matching["attack"][-1] < matching["counter"][0], matching
            record["matching"] = matching
            expect("finished", (44, 102, "攻击目标 2"), (44, 190, "光标 (1, 2)"), (610, 169, "HP 510"))
            controls.key("ESC")
            expect("canceled", (44, 190, "光标 (0, 1)"), (439, 482, "F7 选目标"))
            for _ in range(4):
                controls.key("ESC")
            assert process.wait(timeout=5) == 0
        assert before == [fact(path) for path in sources]
        target_checkpoints = len(report["checkpoints"])
        check_round(app, driver, work, env, report, font)
        round_checkpoints = len(report["checkpoints"]) - target_checkpoints
        save = work / "inventory.sav"
        inventory_config = make_inventory_config(config, save)
        with running([str(app), "--config", str(inventory_config)], work, dict(env, FDPSSDL_SAVE_PATH=str(save)),
                     work / "inventory.log", driver, report["processes"]) as process:
            controls = Capture(driver, process, work, startup_skip=False)

            def key(*keys):
                for name in keys:
                    if name in ("F7", "F8"):
                        background_click(driver, process, report, 489, 486)
                    else:
                        controls.key(name)

            def inventory_expect(name, *labels):
                expect_desktop(driver, process, work / (name + ".bmp"), font, report["checkpoints"], *labels)

            def click(x, y):
                return background_click(driver, process, report, x, y)

            equipped = check_weapon_change(key, click, inventory_expect, save)
            equip_checkpoints = len(report["checkpoints"]) - target_checkpoints - round_checkpoints
            equip_save = work / "equipped.sav"
            equip_save.write_bytes(save.read_bytes())
            check_item_discard(key, click, inventory_expect, save, equipped)
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        report["equip_save"] = fact(equip_save)
        report["discard_save"] = fact(save)
        assert before == [fact(path) for path in sources]
        report["passed"] = True
        print(f"battlefield targets: {target_checkpoints} WGC checkpoints, "
              f"{len(matching['attack'])} attack and {len(matching['counter'])} counter frames, {len(sources)} unchanged inputs")
        print(f"round handoff: {round_checkpoints} WGC checkpoints, "
              f"{sum(map(len, report['round']['matching']))} matching SAF frames, byte-exact save")
        print(f"weapon change: {equip_checkpoints} WGC checkpoints, byte-exact save and range after reload")
        print(f"item discard: {len(report['checkpoints']) - target_checkpoints - round_checkpoints - equip_checkpoints} "
              "WGC checkpoints, discard removes the equipped copy and preserves the spare after reload")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
