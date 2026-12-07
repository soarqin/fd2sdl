"""Exercise the shared desktop loop with synthetic attack and enemy orders."""
import json
import os
from pathlib import Path
from shutil import copyfile
import struct
import sys
import tempfile
import time

from PIL import Image

from fdps_intro_window import expect_desktop
from fdps_snapshot_window import capture_series
from fdps_target_window import background_click
from launcher_windows_test import ROOT, check_glyphs, setup_glyphs
from fd2_app_mix_capture import fact
from run_original_comparison import Capture, driver_call, running
from disc_fixture import pack
from fdps_battle_music_fixture import (
    CD1_BATTLE_TONE, CD1_ENEMY_TONE, CD2_BATTLE_TONE, CD2_NEXT_TONE, LOOP_FRAMES, LOOP_SECONDS, MENU_TONE,
    finish_music_capture, make_battle_tracks, music_capture_env, start_music_capture,
)
from fdps_resume_fixture import (
    COUNTER_PREVIEW_PIXELS, DIALOGUE_CONTINUED_PIXELS, DIALOGUE_FIRST_PIXELS, DIALOGUE_LAST_PIXELS, DIALOGUE_WRAP_PIXELS,
    STAGE_OUTRO_FIRST_PIXELS, STAGE_OUTRO_LAST_PIXELS, TARGET_PREVIEW_PIXELS,
    check_stage_outro_pcm, make_target_install, target_plain, victory_plain, victory_save,
)
from fdps_save_fixture import encrypted_save


def matching_frames(series, record, font, pixels, label):
    matches = []
    for frame in record["frames"]:
        with Image.open(series / frame["file"]) as image:
            assert image.size == (840, 532)
            if all(image.getpixel((x, y))[:3] == rgb for x, y, rgb in pixels):
                check_glyphs(font, image, 305, 482, label)
                matches.append(frame["index"])
    assert matches and matches[0] > 0, matches
    return matches


def run_case(app, driver, work, config, env, report, font, *, damaged, with_music):
    name = "damaged" if damaged else "normal"
    plain = target_plain()
    actor0, actor1, actor2, actor3 = (0x12a3 + 0x50 * i for i in range(4))
    plain[actor3 + 5] |= 0x80  # The independent faction has completed its action.
    if damaged:
        struct.pack_into("<H", plain, actor1 + 0x40, 350)
    save = work / f"{name}.sav"
    initial = encrypted_save(plain)[0]
    save.write_bytes(initial)
    result = report[name] = {"checkpoints": [], "clicks": []}
    capture_dir = work / f"{name}-music"
    if with_music:
        env = dict(env, **music_capture_env(capture_dir))

    with running([str(app), "--config", str(config)], work, dict(env, FDPSSDL_SAVE_PATH=str(save)),
                 work / f"{name}.log", driver, report["processes"]) as process:
        controls = Capture(driver, process, work, startup_skip=False)

        def expect(checkpoint, *labels):
            expect_desktop(driver, process, work / f"{name}-{checkpoint}.bmp", font, result["checkpoints"], *labels)

        def click(x, y):
            return background_click(driver, process, result, x, y)

        def confirm(series_record):
            delivery = click(489, 486)
            assert int(delivery["hwnd"], 16) == int(series_record["ready"]["hwnd"], 16)

        expect("menu", (37, 248, "继续"))
        mix = start_music_capture(capture_dir, process) if with_music else None
        click(74, 253)
        expect("scene", (184, 148, "回合 5"), (610, 169, "HP 600"))
        click(489, 486)
        expect("round-blocked", (184, 148, "回合 5"), (610, 169, "HP 600"))
        controls.key("SPACE")
        controls.key("DOWN")
        click(489, 486)
        expect("target", (439, 482, "F7 攻击"), (610, 169, "HP 350" if damaged else "HP 360"))
        if damaged:
            click(489, 486)
            expect("attack-media-error", (44, 94, "无法播放攻击演出"), (44, 114, "Cannot load ACT008.SAF"),
                   (610, 169, "HP 600"), (520, 169, "已行动"))
        else:
            click(489, 486)
            expect("rule-rejected", (44, 94, "无法确认攻击"), (44, 114, "Fixture rule rejected target"),
                   (439, 482, "F7 攻击"), (610, 169, "HP 360"))
            controls.key("TAB")
            expect("target-reselected", (610, 169, "HP 510"), (439, 482, "F7 攻击"))
            record = result["player"] = {}
            with capture_series(controls, "player-attack", record) as series:
                confirm(record)
                click(489, 486)
                controls.key("ENTER", fast=True)
                time.sleep(3.4)
            record["attack"] = matching_frames(series, record, font, TARGET_PREVIEW_PIXELS, "攻击")
            record["counter"] = matching_frames(series, record, font, COUNTER_PREVIEW_PIXELS, "反击")
            assert record["attack"][-1] < record["counter"][0]

        expect("committed", (44, 190, "光标 (0, 1)"), (610, 169, "HP 600"), (520, 169, "已行动"),
               (439, 482, "F8 下一回合"))
        controls.key("ENTER")
        expect("save-blocked", (44, 231, "单位已行动，暂无法保存"))
        click(207, 489)
        assert save.read_bytes() == initial
        controls.key("ESC")
        if damaged:
            click(489, 486)
            expect("enemy-media-error", (44, 94, "无法播放攻击演出"), (44, 114, "Cannot load ACT008.SAF"),
                   (184, 148, "回合 5"), (610, 169, "HP 589"), (439, 482, "F8 下一回合"))
            if mix:
                time.sleep(2 * LOOP_SECONDS)

        hp = 552 if damaged else 563
        record = result["enemy"] = {}
        with capture_series(controls, f"{name}-enemy", record) as series:
            confirm(record)
            expect("enemy-attacking", (184, 148, "回合 5"), (305, 482, "攻击"), (171, 482, "Esc 完成"),
                   (610, 169, f"HP {hp}"))
            controls.key("ESC", fast=True)
        record["attack"] = matching_frames(series, record, font, COUNTER_PREVIEW_PIXELS, "攻击")
        expect("new-round", (184, 148, "回合 6"), (610, 169, f"HP {hp}"), (171, 482, "返回"))
        assert save.read_bytes() == initial
        controls.key("ENTER")
        click(207, 489)
        expect("saved", (184, 148, "回合 6"), (44, 350, "已保存活动快照"))

        plain[0x30c3] = 6
        plain[0x30c8:0x30ca] = plain[actor0:actor0+2] = bytes((0, 1))
        plain[actor3 + 5] &= 0x7f
        struct.pack_into("<H", plain, actor0 + 0x40, hp)
        if damaged:
            struct.pack_into("<H", plain, actor1 + 0x40, 343)
        else:
            plain[actor1:actor1+2] = bytes((2, 0))
            struct.pack_into("<H", plain, actor2 + 0x40, 486)
        assert save.read_bytes() == encrypted_save(plain)[0]
        assert save.with_suffix(".sav.lock").read_bytes() == b""
        result["save"] = fact(save)
        for _ in range(3):
            controls.key("ESC")
        if mix:
            expect("menu-music-restored", (350, 230, "CD1 02 播放中"))
            tones = [0, CD1_ENEMY_TONE, CD1_BATTLE_TONE] if damaged else [CD1_BATTLE_TONE]
            result["music"] = finish_music_capture(mix, process, [MENU_TONE, *tones, MENU_TONE])
            loop = result["music"]["tone_runs"][2 if damaged else 1]
            assert loop["verified_loop_frames"] >= LOOP_FRAMES, loop
        else:
            expect("menu-restored", (37, 248, "继续"))
        driver_call(driver, "close", process)
        assert process.wait(timeout=5) == 0


def run_victory_case(app, driver, work, config, env, report, font, *, stage, next_stage, with_music):
    cross_disc = stage == 17
    name = "cross-disc-victory" if cross_disc else "same-disc-victory"
    plain = victory_plain(stage)
    initial = encrypted_save(plain)[0]
    save = work / f"{name}.sav"
    save.write_bytes(initial)
    result = report[name] = {"checkpoints": [], "clicks": []}
    capture_dir = work / f"{name}-music"
    if with_music:
        env = dict(env, **music_capture_env(capture_dir))

    command = [str(app), "--config", str(config)]
    starting_disc = 1 if cross_disc else 2
    if starting_disc == 2:
        command += ["--insert-disc", "2"]
    with running(command, work, dict(env, FDPSSDL_SAVE_PATH=str(save)),
                 work / f"{name}.log", driver, report["processes"]) as process:
        controls = Capture(driver, process, work, startup_skip=False)

        def expect(checkpoint, *labels, pixels=()):
            path = work / f"{name}-{checkpoint}.bmp"
            expect_desktop(driver, process, path, font, result["checkpoints"], *labels)
            if pixels:
                with Image.open(path) as image:
                    assert all(image.getpixel((x, y))[:3] == expected for x, y, expected in pixels), (path, pixels)
                result["checkpoints"][-1]["pixels"] = pixels

        def click(x, y):
            return background_click(driver, process, result, x, y)

        current = ((44, 148, f"关卡 {stage}"), (184, 148, "回合 5"), (694, 148, "CD1" if cross_disc else "CD2"))
        successor = ((44, 148, f"关卡 {next_stage}"), (184, 148, "回合 1"), (324, 148, "单位 1"),
                     (694, 148, "CD2"), (44, 190, "光标 (2, 2)"), (610, 169, "HP 600"))
        confirmation = (*current, (44, 282, "目标关卡 18  回合 1"), (44, 314, "需要 CD2"), (37, 482, "进入下一关"))
        wrong_disc = ((44, 350, "无法进入下一关"), (44, 380, "CD2 PACK.VFS disc number does not match"))
        outro = (*current, (305, 482, "过关演出"), (171, 482, "Esc 完成"))
        dialogue = (*current, (305, 482, "过关对白"), (171, 482, "跳过"))
        same_speaker = (*dialogue, (37, 482, "下一页"), (76, 312, "说话单位 0"))
        retry = (*current, (520, 169, "已行动"), (439, 482, "F8 继续过关"))

        menu = [(37, 248, "继续")]
        if with_music:
            menu.append((350, 230, f"CD{starting_disc} 02 播放中"))
        expect("menu", *menu)
        mix = start_music_capture(capture_dir, process) if with_music else None
        click(74, 253)
        expect("battle", *current, (610, 169, "HP 600"))
        controls.key("SPACE")
        controls.key("DOWN")
        click(489, 486)
        expect("target", (439, 482, "F7 攻击"), (610, 169, "HP 24"))

        record = result["lethal"] = {}
        with capture_series(controls, f"{name}-attack", record) as series:
            delivery = click(489, 486)
            assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
            expect("last-attack", *current, (305, 482, "攻击"), (171, 482, "Esc 完成"))
            if cross_disc:
                expect("outro-playing", *outro)
                controls.key("ENTER", fast=True)
                expect("dialogue-first", *same_speaker, pixels=DIALOGUE_FIRST_PIXELS)
            else:
                controls.key("ESC", fast=True)
                expect("dialogue-invalid", *retry, (44, 94, "无法显示过关对白"),
                       (44, 114, "OUTRO.TXT fragment 1 speaker index 5 is out of range"))
        record["attack"] = matching_frames(series, record, font, TARGET_PREVIEW_PIXELS, "攻击")

        if cross_disc:
            record["outro_first"] = matching_frames(series, record, font, STAGE_OUTRO_FIRST_PIXELS, "过关演出")
            record["outro_last"] = matching_frames(series, record, font, STAGE_OUTRO_LAST_PIXELS, "过关演出")
            assert record["attack"][-1] < record["outro_first"][0] < record["outro_last"][0]
            assert save.read_bytes() == initial
            controls.key("ENTER")
            expect("dialogue-wrap", *same_speaker, pixels=DIALOGUE_WRAP_PIXELS)
            click(74, 486)
            expect("dialogue-continued", *same_speaker, pixels=DIALOGUE_CONTINUED_PIXELS)
            controls.key("ENTER")
            expect("dialogue-last", *dialogue, (37, 482, "继续过关"), (76, 312, "说话单位 3"),
                   pixels=DIALOGUE_LAST_PIXELS)
            controls.key("ENTER")
            expect("disc-required", *confirmation)
            controls.key("ENTER")
            expect("wrong-disc", *confirmation, *wrong_disc)
            controls.key("ESC")
            expect("canceled", *current, (44, 94, "已取消交接"), (44, 190, "光标 (0, 1)"),
                   (520, 169, "已行动"), (610, 169, "HP 600"), (439, 482, "F8 继续过关"))
            controls.key("SPACE")
            expect("completed-battle", *current, (520, 169, "已行动"), (439, 482, "F8 继续过关"))
            click(489, 486)
            expect("reopened", *confirmation)
            controls.key("ENTER")
            expect("retry-wrong-disc", *confirmation, *wrong_disc)
            assert save.read_bytes() == initial
            (work / "exchange/PACK.VFS").write_bytes((work / "cd2/PACK.VFS").read_bytes())
            controls.key("ENTER")
            expect("advanced", *successor, (44, 94, "已进入下一关"))
        else:
            assert save.read_bytes() == initial
            field = work / "repair-install/FIELD.VFS"
            invalid = fact(field)
            field.write_bytes((work / "install/FIELD.VFS").read_bytes())
            result["repaired_text"] = {"before": invalid, "after": fact(field)}
            click(489, 486)
            expect("outro-missing", *retry, (44, 94, "无法播放过关演出"),
                   (44, 114, "Cannot load OUTRO.SAF from MISC.VFS"))
            assert save.read_bytes() == initial
            misc = work / "repair-install/MISC.VFS"
            missing = fact(misc)
            misc.write_bytes((work / "install/MISC.VFS").read_bytes())
            result["repaired_archive"] = {"before": missing, "after": fact(misc)}
            record = result["repaired_outro"] = {}
            with capture_series(controls, f"{name}-outro", record) as series:
                delivery = click(489, 486)
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                expect("outro-repaired", *outro)
                controls.key("ESC", fast=True)
                expect("dialogue-repaired", *same_speaker, pixels=DIALOGUE_FIRST_PIXELS)
            record["outro"] = matching_frames(series, record, font, STAGE_OUTRO_FIRST_PIXELS, "过关演出")
            click(207, 489)
            expect("auto-advance", *successor, (44, 94, "已进入下一关"))

        assert save.read_bytes() == initial
        controls.key("ENTER")
        click(207, 489)
        expect("saved", *successor[:-1], (44, 350, "已保存活动快照"))
        assert save.read_bytes() == victory_save(plain, next_stage)
        result["save"] = fact(save)
        for _ in range(3):
            controls.key("ESC")
        if mix:
            expect("menu-music-restored", (350, 230, f"CD{starting_disc} 02 播放中"))
            before, after = (CD1_BATTLE_TONE, CD2_BATTLE_TONE) if cross_disc else (CD2_BATTLE_TONE, CD2_NEXT_TONE)
            result["music"] = finish_music_capture(mix, process, [MENU_TONE, before, after, MENU_TONE])
            result["outro_cue_frames"] = check_stage_outro_pcm(mix.wav, completed=cross_disc)
            if cross_disc:
                assert result["music"]["tone_runs"][1]["verified_loop_frames"] >= LOOP_FRAMES
        else:
            expect("menu-restored", (37, 248, "继续"))
        driver_call(driver, "close", process)
        assert process.wait(timeout=5) == 0


def run(app, driver, artifacts, ffmpeg=None):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="flow-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts
    install, cd1, cd2 = (work / path for path in ("install", "cd1", "cd2"))
    for path in (install, cd1, cd2):
        path.mkdir()
    make_target_install(install, with_outro=True)
    (cd1 / "PACK.VFS").write_bytes(pack(b"1"))
    (cd2 / "PACK.VFS").write_bytes(pack(b"2"))
    config = work / "battle.cfg"
    config.write_text("[paths]\ngame_dir=install\ncd1_dir=cd1\ncd2_dir=cd2\n", encoding="utf-8")
    exchange = work / "exchange"
    exchange.mkdir()
    (exchange / "PACK.VFS").write_bytes(pack(b"1"))
    swap_config = work / "swap.cfg"
    swap_config.write_text("[paths]\ngame_dir=install\ncd1_dir=cd1\ncd2_dir=exchange\n", encoding="utf-8")
    repair_install = work / "repair-install"
    repair_install.mkdir()
    make_target_install(repair_install, bad_dialogue=True)
    repair_config = work / "repair.cfg"
    repair_config.write_text(config.read_text(encoding="utf-8").replace("game_dir=install", "game_dir=repair-install"),
                             encoding="utf-8")
    tracks = make_battle_tracks(ffmpeg, cd1, cd2, exchange) if ffmpeg else []
    if ffmpeg:
        cd2_menu = cd2 / "audio/track02.ogg"
        copyfile(cd1 / "audio/track02.ogg", cd2_menu)
        tracks.append(cd2_menu)
    sources = (config, swap_config, repair_config, *sorted(install.iterdir()),
               *sorted(path for path in repair_install.iterdir() if path.name not in ("FIELD.VFS", "MISC.VFS")),
               cd1 / "PACK.VFS", cd2 / "PACK.VFS", *tracks)
    before = [fact(path) for path in sources]
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"exe": fact(app), "sources": before, "processes": [], "passed": False}
    font = setup_glyphs()
    try:
        for damaged in (False, True):
            run_case(app, driver, work, config, env, report, font, damaged=damaged, with_music=bool(ffmpeg))
        run_victory_case(app, driver, work, swap_config, env, report, font, stage=17, next_stage=18, with_music=bool(ffmpeg))
        run_victory_case(app, driver, work, repair_config, env, report, font, stage=18, next_stage=27,
                         with_music=bool(ffmpeg))
        assert before == [fact(path) for path in sources]
        cases = ("normal", "damaged", "cross-disc-victory", "same-disc-victory")
        checkpoints = sum(len(report[name]["checkpoints"]) for name in cases)
        print(f"battle flow: {checkpoints} WGC checkpoints, dialogue pagination and repair/skip, four byte-exact saves")
        if ffmpeg:
            frames = sum(report[name]["music"]["summary"]["frames"] for name in cases)
            print(f"battle music: {frames} stereo PCM frames, phase retry and same-track continuity, two stage handoffs")
            print("outro cues:", [report[case]["outro_cue_frames"] for case in cases[-2:]], "PCM frames")
        else:
            report["music"] = "FFmpeg unavailable"
            print("battle music capture skipped: FFmpeg unavailable")
        report["passed"] = True
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
