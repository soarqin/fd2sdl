"""Verify FDPS audio preview and snapshot swaps on the test's private Xvfb display."""
from contextlib import contextmanager, nullcontext
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time

from PIL import ImageGrab

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / name) for name in ("tools", "tests/platform", "tests/fdps")]
from disc_fixture import pack, vfs
from fd2_app_mix_capture import AppMixCapture, fact
from fdps_battle_music_fixture import (
    CD1_BATTLE_TONE, CD1_ENEMY_TONE, CD2_BATTLE_TONE, CD2_NEXT_TONE, LOOP_FRAMES, LOOP_SECONDS, MENU_TONE,
    finish_music_capture, make_battle_tracks, music_capture_env, start_music_capture,
)
from fdps_campaign_fixture import (
    CAPTURE_MS as CAMPAIGN_CAPTURE_MS,
    MISSING_SPELL_CONFIG, TAVERN_ONLY_CONFIG, TAVERN_SAVE, campaign_sources, check_campaign, check_campaign_pcm,
    check_campaign_start_alias, check_tavern_only, make_campaign_fixture,
)
from fdps_campaign_progression_fixture import check_progression
from fdps_campaign_victory_fixture import (
    VICTORY_CAPTURE_MS, check_victory_music, check_victory_window, make_victory_window_fixture,
)
from fdps_entry_cues_fixture import check_entry_cues, entry_source_facts, make_entry_fixture
from fdps_resume_fixture import (
    BATTLE_BACKGROUND, BATTLE_MEMBERS, BATTLE_POSITIONS, BATTLE_Y, PHASE_BLEND_PIXELS, PHASE_NORMAL_PIXELS,
    COUNTER_PREVIEW_PIXELS, DIALOGUE_CONTINUED_PIXELS, DIALOGUE_FIRST_PIXELS, DIALOGUE_LAST_PIXELS,
    DIALOGUE_WRAP_PIXELS, STAGE_OUTRO_FIRST_PIXELS,
    TARGET_PREVIEW_PIXELS, active_bytes, check_battle_pcm, check_item_discard, check_phase_pcm, check_stage_outro_pcm,
    check_weapon_change, make_battle_install, make_install, make_inventory_config, make_phase_saf, make_target_install,
    saf_pcm_runs, target_plain, target_snapshot,
    victory_plain, victory_save,
)
from fdps_save_fixture import encrypted_save
from field_play_scenarios import cleanup_process
from setup_glyphs import check_glyphs, setup_glyphs
from wav_preview_fixture import check_wav_preview_pcm, effect_entries


def snapshot(stage, turn, cell):
    plain = active_bytes(stage, 1, 1)
    plain[0x30C3] = turn
    plain[0x30C8:0x30CA] = bytes(cell)
    actor = 0x12A3
    plain[actor:actor + 2] = bytes(cell)
    plain[actor + 5:actor + 8] = bytes((0, 2, 7))
    plain[actor + 0x20] = 0
    plain[actor + 0x26] = 0
    plain[actor + 0x3B] = 3
    return plain


def run(app, artifacts, xdotool, battle_app, ffmpeg=None, *, victory=False, progression=False):
    display = os.environ["DISPLAY"]
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    prefix = "progression-" if progression else "victory-" if victory else "desktop-"
    work = Path(tempfile.mkdtemp(prefix=prefix, dir=artifacts))
    config = work / "fdpssdl.cfg"
    report = {"exe": fact(app), "display": display, "input": [],
              "checkpoints": [], "cleanup": [], "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(SDL_VIDEO_DRIVER="x11", SDL_AUDIO_DRIVER="dummy", SDL_RENDER_DRIVER="software",
               SDL_PREFERRED_LOCALES="zh_CN", FDPSSDL_TEST_AUDIO_QUIET="1")
    font = setup_glyphs()

    def xdo(*args, check=True):
        return subprocess.run([xdotool, *map(str, args)], timeout=4, check=check, text=True,
                              capture_output=True).stdout.strip()

    def owned(process, wid):
        return process.poll() is None and xdo("getwindowpid", wid, check=False) == str(process.pid)

    def wait_window(process):
        deadline = time.monotonic() + 8
        while process.poll() is None and time.monotonic() < deadline:
            ids = xdo("search", "--onlyvisible", "--all", "--pid", process.pid, "--name", "^FDPS-SDL", check=False)
            for wid in ids.splitlines():
                if owned(process, wid):
                    return wid
            time.sleep(.05)
        raise AssertionError(("missing FDPS window", process.pid, process.poll()))

    def send(process, wid, *args):
        assert owned(process, wid), (process.pid, wid)
        xdo("windowfocus", "--sync", wid)
        assert xdo("getwindowfocus") == wid
        xdo(*args)
        report["input"].append({"pid": process.pid, "window": wid, "command": args})

    def expect(process, wid, name, *labels, pixels=(), size=(840, 532), title=None):
        deadline = time.monotonic() + 5
        while True:
            assert owned(process, wid)
            geometry = dict(line.split("=", 1) for line in xdo("getwindowgeometry", "--shell", wid).splitlines())
            x, y, width, height = (int(geometry[key]) for key in ("X", "Y", "WIDTH", "HEIGHT"))
            frame = ImageGrab.grab((x, y, x + width, y + height), xdisplay=display).convert("RGB")
            try:
                assert frame.size == size, (name, frame.size)
                if title:
                    assert xdo("getwindowname", wid) == title, name
                for label in labels:
                    check_glyphs(font, frame, *label)
                for x, y, color in pixels:
                    assert frame.getpixel((x, y)) == color, (name, x, y, frame.getpixel((x, y)), color)
                break
            except AssertionError:
                if time.monotonic() >= deadline:
                    frame.save(work / f"{name}-unexpected.png")
                    raise
            time.sleep(.05)
        frame.save(work / f"{name}.png")
        report["checkpoints"].append({"name": name, "size": frame.size, "labels": labels, "pixels": pixels, "title": title})

    @contextmanager
    def launch(name, environment, *args, config_path=config, executable=app):
        with (work / f"{name}.log").open("wb") as log:
            process = subprocess.Popen([executable, "--config", config_path, *args], cwd=work, env=environment,
                                       stdout=log, stderr=subprocess.STDOUT)
            try:
                wid = wait_window(process)
                yield process, wid
            finally:
                receipt = cleanup_process(process, lambda _: process.send_signal(signal.SIGINT))
                report["cleanup"].append(receipt)
                assert receipt["cleaned"], receipt

    if progression:
        @contextmanager
        def progression_window(name, config, save):
            with launch(name, dict(env, FDPSSDL_SAVE_PATH=str(save)), config_path=config) as (process, wid):
                def key(name):
                    keys = {"ENTER": "Return", "ESC": "Escape", "SPACE": "space"}
                    send(process, wid, "key", keys.get(name, name.capitalize()))

                yield (key, lambda x, y: send(process, wid, "mousemove", "--window", wid, x, y, "click", 1),
                       lambda *args, **kwargs: expect(process, wid, *args, **kwargs), lambda _name: nullcontext())
                key("ESC")
                assert process.wait(timeout=5) == 0

        try:
            check_progression(app, work, progression_window, report)
            assert all(entry["ok"] for entry in report["cleanup"]), report["cleanup"]
            report["passed"] = True
        finally:
            (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
            print(work)
        return

    if victory:
        try:
            campaign, save, expected, inputs = make_victory_window_fixture(work / "campaign bundle", ffmpeg)
            before = report["sources"] = list(map(fact, inputs))
            pcm = work / "pcm"
            env["FDPSSDL_SAVE_PATH"] = str(save)
            if ffmpeg:
                env.update(music_capture_env(pcm, VICTORY_CAPTURE_MS))
            with launch("victory", env, config_path=campaign) as (process, wid):
                start_music = (lambda: start_music_capture(pcm, process, VICTORY_CAPTURE_MS)) if ffmpeg else None

                def key(name, *, fast=False):
                    keys = {"ENTER": "Return", "ESC": "Escape", "UP": "Up", "DOWN": "Down", "SPACE": "space"}
                    send(process, wid, "key", keys.get(name, name))

                mix = check_victory_window(
                    key, lambda x, y: send(process, wid, "mousemove", "--window", wid, x, y, "click", 1),
                    lambda *args, **kwargs: expect(process, wid, *args, **kwargs),
                    lambda _name, **_checks: nullcontext(), save, expected, report, start_music=start_music,
                )
                if mix:
                    report["music"] = check_victory_music(mix, process)
                    print(f"fdps victory audio: {report['music']['summary']['frames']} frames, "
                          f"{report['music']['ending_frames']}")
                else:
                    report["music"] = "FFmpeg unavailable"
                    print("fdps victory audio skipped: FFmpeg unavailable")
                key("ESC")
                assert process.wait(timeout=5) == 0
            assert list(map(fact, inputs)) == before and all(entry["ok"] for entry in report["cleanup"])
            report["passed"] = True
            print(f"fdps victory flow: {len(report['checkpoints'])} X11 checkpoints, {len(expected)} save bytes match, "
                  "reward item, both readback directions and both endings verified")
        finally:
            (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
            print(work)
        return

    install, cd1, cd2 = (work / name for name in ("install", "cd1", "cd2"))
    for directory in (install, cd1, cd2):
        directory.mkdir()
    make_install(install, movement_costs=True, extra_misc=effect_entries(160))
    for root, marker, value in ((cd1, b"1", 64), (cd2, b"2", 144)):
        (root / "PACK.VFS").write_bytes(vfs({"PASS.DAT": marker, "MISC.VFS": vfs(effect_entries(value))}))
    cd2_path = cd2 / "PACK.VFS"
    cd2_pack = cd2_path.read_bytes()
    config.write_text("[paths]\ngame_dir=install\ncd1_dir=cd1\ncd2_dir=cd2\nsave_path=working.sav\n", encoding="utf-8")
    save = work / "working.sav"
    stage17 = snapshot(17, 5, (4, 1))
    stage18 = snapshot(18, 6, (2, 2))
    save.write_bytes(encrypted_save(stage17)[0])
    env["FDPSSDL_SAVE_PATH"] = str(save)

    def sources():
        paths = (config, *install.glob("*"), cd1 / "PACK.VFS", cd2_path)
        return {path.relative_to(work).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}

    before = report["sources"] = sources()

    try:
        mix_dir = work / "wav-preview-pcm"
        mix_dir.mkdir()
        preview_env = dict(env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(mix_dir),
                           FDPSSDL_APP_PCM_CAPTURE_MAX_MS="20000", FDPSSDL_APP_PCM_CAPTURE_QUIET="1")
        with launch("wav-preview", preview_env, "--cd-audio") as (process, wid):
            expect(process, wid, "audio-cd1", (667, 104, "当前光盘"), (440, 319, "BEEP.WAV"))
            mix = AppMixCapture(mix_dir, process.pid, 20000)
            mix.start(process)
            send(process, wid, "key", "F3")
            expect(process, wid, "audio-install", (42, 352, "已播放安装音效"))
            send(process, wid, "key", "Delete")
            expect(process, wid, "audio-stop-install", (42, 352, "已停止试听"))
            send(process, wid, "mousemove", "--window", wid, 740, 324, "click", 1)
            expect(process, wid, "audio-play-cd1", (42, 352, "已播放光盘音效"))
            send(process, wid, "key", "Next")
            expect(process, wid, "audio-cd2", (667, 206, "当前光盘"))
            send(process, wid, "key", "F4")
            expect(process, wid, "audio-play-cd2", (42, 352, "已播放光盘音效"))
            send(process, wid, "key", "Delete")
            expect(process, wid, "audio-stop-cd2", (42, 352, "已停止试听"))
            receipt = mix.finish(process)
            report["wav_mix"] = receipt
            report["wav_pcm_runs"] = check_wav_preview_pcm(mix, receipt)
            send(process, wid, "key", "Escape")
            assert process.wait(timeout=5) == 0

        cd2_path.write_bytes(pack(b"1"))
        try:
            with launch("snapshot", env) as (process, wid):
                scene17 = ((44, 148, "关卡 17"), (184, 148, "回合 5"), (694, 148, "CD1"))
                expect(process, wid, "menu", (37, 248, "继续"))
                send(process, wid, "mousemove", "--window", wid, 74, 253, "click", 1)
                expect(process, wid, "scene-cd1", *scene17, (44, 190, "光标 (4, 1)"), (37, 482, "存档"))
                send(process, wid, "key", "Left", "Return")
                expect(process, wid, "save-screen", *scene17, (44, 190, "光标 (3, 1)"), (171, 482, "保存"))
                send(process, wid, "mousemove", "--window", wid, 205, 490, "click", 1)
                expect(process, wid, "saved", (44, 350, "已保存活动快照"))
                stage17[0x30C8] = 3
                written = save.read_bytes()
                assert written == encrypted_save(stage17)[0]
                saved_copy = work / "cd1-saved.sav"
                saved_copy.write_bytes(written)
                report["cursor_save"] = fact(saved_copy)

                candidate = encrypted_save(stage18)[0]
                save.write_bytes(candidate)
                send(process, wid, "key", "Tab", "Tab", "Return")
                target = (44, 282, "目标关卡 18  回合 6")
                expect(process, wid, "load-pending", *scene17, target, (44, 314, "需要 CD2"))
                send(process, wid, "key", "Escape", "Escape")
                expect(process, wid, "load-canceled", *scene17, (44, 190, "光标 (3, 1)"), (37, 482, "存档"))
                assert save.read_bytes() == candidate
                report["canceled_load_save"] = fact(save)
                send(process, wid, "key", "Return", "Return", "Return")
                expect(process, wid, "wrong-disc", *scene17, target, (44, 350, "无法读取存档"),
                       (44, 380, "CD2 PACK.VFS disc number does not match"))
                cd2_path.write_bytes(cd2_pack)
                stage18[0x30C8] = 1
                changed_save = encrypted_save(stage18)[0]
                save.write_bytes(changed_save)
                send(process, wid, "key", "Return")
                expect(process, wid, "scene-cd2", (44, 148, "关卡 18"), (184, 148, "回合 6"),
                       (694, 148, "CD2"), (44, 190, "光标 (2, 2)"), (44, 94, "已读取活动快照"))
                assert save.read_bytes() == changed_save
                report["retried_load_save"] = fact(save)
                send(process, wid, "key", "space", "Left", "Up")
                expect(process, wid, "wait-target", (44, 102, "距离 2 格   MOV 2/3"),
                       (305, 482, "F6 到目标待机"))
                send(process, wid, "mousemove", "--window", wid, 336, 490, "click", 1)
                expect(process, wid, "wait-in-motion", (44, 94, "行动中"), (171, 482, "Esc 完成"))
                send(process, wid, "key", "Return", "Escape")
                expect(process, wid, "wait-skipped", (44, 190, "光标 (1, 1)"), (44, 94, "已待机"),
                       (520, 169, "已行动"), (520, 448, "单位 0  SIDE 2  ICON 7"))
                send(process, wid, "key", "Return")
                expect(process, wid, "wait-save-disabled", (44, 231, "单位已行动，暂无法保存"))
                send(process, wid, "mousemove", "--window", wid, 205, 490, "click", 1)
                assert save.read_bytes() == changed_save
                send(process, wid, "key", "Escape")
                expect(process, wid, "round-ready", (184, 148, "回合 6"), (439, 482, "F8 下一回合"))
                send(process, wid, "key", "F8", "F8")
                expect(process, wid, "round-completed", (184, 148, "回合 7"), (44, 190, "光标 (1, 1)"))
                assert save.read_bytes() == changed_save
                send(process, wid, "key", "Return")
                expect(process, wid, "round-save-enabled", (184, 148, "回合 7"), (171, 482, "保存"))
                send(process, wid, "mousemove", "--window", wid, 205, 490, "click", 1)
                expect(process, wid, "round-saved", (184, 148, "回合 7"), (44, 350, "已保存活动快照"))
                after_round = bytearray(stage18)
                after_round[0x30C3] = 7
                after_round[0x30C8:0x30CA] = after_round[0x12A3:0x12A5] = bytes((1, 1))
                assert save.read_bytes() == encrypted_save(after_round)[0]
                (work / "round-saved.sav").write_bytes(save.read_bytes())
                report["round_save"] = fact(work / "round-saved.sav")
                send(process, wid, "key", "Escape")
                send(process, wid, "key", "Escape", "Escape")
                expect(process, wid, "back-to-menu", (37, 248, "继续"))
                send(process, wid, "key", "Escape")
                assert process.wait(timeout=5) == 0
        finally:
            cd2_path.write_bytes(cd2_pack)

        close_save = encrypted_save(snapshot(17, 5, (0, 2)))[0]
        save.write_bytes(close_save)
        with launch("close-during-movement", env) as (process, wid):
            expect(process, wid, "close-menu", (37, 248, "继续"))
            send(process, wid, "mousemove", "--window", wid, 74, 253, "click", 1)
            expect(process, wid, "close-scene", (44, 190, "光标 (0, 2)"))
            send(process, wid, "key", "space", "Right", "Right", "F6")
            expect(process, wid, "close-in-motion", (44, 94, "行动中"), (171, 482, "Esc 完成"))
            process.send_signal(signal.SIGINT)
            assert process.wait(timeout=5) == 0
        assert save.read_bytes() == close_save

        phase_config = work / "phase.cfg"
        phase_config.write_text(config.read_text(encoding="utf-8").replace("game_dir=install", "game_dir=phase"),
                                encoding="utf-8")
        phase_install = work / "phase"
        phase_install.mkdir()
        make_install(phase_install, extra_misc={"PLYPHASE.SAF": make_phase_saf()})
        phase_archive = phase_install / "MISC.VFS"
        report["phase_archive"] = fact(phase_archive)
        scene17 = ((44, 148, "关卡 17"), (184, 148, "回合 5"), (44, 190, "光标 (0, 2)"), (694, 148, "CD1"))
        report["phase_pcm"] = {}
        for name, skip in (("phase-natural", False), ("phase-skipped", True)):
            pcm_dir = work / (name + "-pcm")
            pcm_dir.mkdir()
            phase_env = dict(preview_env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(pcm_dir))
            with launch(name, phase_env, config_path=phase_config) as (process, wid):
                expect(process, wid, name + "-menu", (37, 248, "继续"))
                mix = AppMixCapture(pcm_dir, process.pid, 20000)
                mix.start(process)
                send(process, wid, "mousemove", "--window", wid, 74, 253, "click", 1)
                expect(process, wid, name + "-normal", *scene17, (171, 482, "Esc 完成"), pixels=PHASE_NORMAL_PIXELS)
                if skip:
                    send(process, wid, "key", "Return", "Left", "Escape")
                else:
                    expect(process, wid, name + "-blend", *scene17, (171, 482, "Esc 完成"), pixels=PHASE_BLEND_PIXELS)
                expect(process, wid, name + "-scene", *scene17, (171, 482, "返回"))
                receipt = mix.finish(process)
                report["phase_pcm"][name] = {"receipt": receipt, "runs": check_phase_pcm(mix.wav)}
                send(process, wid, "key", "Escape", "F4")
                expect(process, wid, name + "-reopened", *scene17, (171, 482, "返回"))
                if skip:
                    send(process, wid, "key", "space", "F6", "F8")
                    expect(process, wid, "round-phase", (184, 148, "回合 6"), (171, 482, "Esc 完成"),
                           pixels=PHASE_NORMAL_PIXELS)
                    send(process, wid, "key", "Return", "F8", "Escape")
                    expect(process, wid, "round-phase-skipped", (184, 148, "回合 6"), (171, 482, "返回"))
                send(process, wid, "key", "Escape", "Escape", "Escape")
                assert process.wait(timeout=5) == 0
            assert save.read_bytes() == close_save
        assert fact(phase_archive) == report["phase_archive"]

        with launch("phase-close", env, config_path=phase_config) as (process, wid):
            expect(process, wid, "phase-close-menu", (37, 248, "继续"))
            send(process, wid, "mousemove", "--window", wid, 74, 253, "click", 1)
            expect(process, wid, "phase-before-close", *scene17, (171, 482, "Esc 完成"), pixels=PHASE_NORMAL_PIXELS)
            process.send_signal(signal.SIGINT)
            assert process.wait(timeout=5) == 0
        assert save.read_bytes() == close_save

        damaged = work / "phase-damaged"
        damaged.mkdir()
        make_install(damaged, extra_misc={"PLYPHASE.SAF": make_phase_saf()[:-1]})
        damaged_config = work / "phase-damaged.cfg"
        damaged_config.write_text(phase_config.read_text(encoding="utf-8").replace("game_dir=phase", "game_dir=phase-damaged"),
                                  encoding="utf-8")
        with launch("phase-damaged", env, config_path=damaged_config) as (process, wid):
            expect(process, wid, "phase-damaged-menu", (37, 248, "继续"))
            send(process, wid, "mousemove", "--window", wid, 74, 253, "click", 1)
            expect(process, wid, "phase-damaged-scene", *scene17, (44, 94, "无法播放过场"), (171, 482, "返回"))
            send(process, wid, "key", "Right")
            expect(process, wid, "phase-damaged-cursor", (44, 190, "光标 (1, 2)"))
            send(process, wid, "key", "Left", "space", "F6", "F8")
            expect(process, wid, "round-damaged-phase", (184, 148, "回合 6"), (44, 94, "无法播放过场"),
                   (305, 482, "路线预览"))
            send(process, wid, "key", "Escape", "Escape", "Escape")
            assert process.wait(timeout=5) == 0
        assert save.read_bytes() == close_save

        battle = work / "battle"
        battle.mkdir()
        make_battle_install(battle)
        battle_config = work / "battle.cfg"
        battle_config.write_text("[paths]\ngame_dir=battle\n", encoding="utf-8")
        battle_sources = [fact(path) for path in (battle_config, *sorted(battle.glob("*.VFS")))]
        pcm_dir = work / "battle-pcm"
        pcm_dir.mkdir()
        battle_env = dict(preview_env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(pcm_dir))

        def battle_pixels(selected):
            return tuple((2 * x + 2, 2 * BATTLE_Y + 2, color if i == selected else BATTLE_BACKGROUND)
                         for i, (x, color) in enumerate(BATTLE_POSITIONS))

        with launch("battle-saf", battle_env, "--battle-saf", *BATTLE_MEMBERS,
                    config_path=battle_config) as (process, wid):
            expect(process, wid, "battle-ready", pixels=battle_pixels(0), size=(640, 400))
            mix = AppMixCapture(pcm_dir, process.pid, 20000)
            mix.start(process)
            send(process, wid, "key", "Return")
            for i in range(1, 4):
                expect(process, wid, f"battle-frame-{i}", pixels=battle_pixels(i), size=(640, 400))
            expect(process, wid, "battle-finished", pixels=battle_pixels(3), size=(640, 400),
                   title="FDPS-SDL SAF - Finished, Esc to close")
            # The finished title appears before the next silent audio submission.
            time.sleep(0.15)
            receipt = mix.finish(process)
            report["battle_mix"] = {"receipt": receipt, "runs": check_battle_pcm(mix.wav)}
            send(process, wid, "key", "Escape")
            assert process.wait(timeout=5) == 0
        assert battle_sources == [fact(path) for path in (battle_config, *sorted(battle.glob("*.VFS")))]

        target_install = work / "targets"
        target_install.mkdir()
        make_target_install(target_install, with_outro=True)
        target_config = work / "targets.cfg"
        target_config.write_text(config.read_text(encoding="utf-8").replace("game_dir=install", "game_dir=targets"),
                                 encoding="utf-8")
        target_save = work / "targets.sav"
        target_save.write_bytes(target_snapshot())
        target_sources = [fact(path) for path in (target_config, target_save, *sorted(target_install.iterdir()))]
        target_pcm = work / "target-preview-pcm"
        target_pcm.mkdir()
        target_env = dict(preview_env, FDPSSDL_SAVE_PATH=str(target_save), FDPSSDL_APP_PCM_CAPTURE_DIR=str(target_pcm))
        with launch("targets", target_env, config_path=target_config) as (process, wid):
            expect(process, wid, "targets-menu", (37, 248, "继续"))
            send(process, wid, "mousemove", "--window", wid, 74, 253, "click", 1)
            expect(process, wid, "targets-origin", (44, 190, "光标 (0, 0)"), (305, 482, "路线预览"), (610, 169, "HP 600"))
            send(process, wid, "key", "space", "F7")
            expect(process, wid, "targets-out-of-range", (44, 94, "无法选定目标"))
            send(process, wid, "key", "Down", "F7")
            expect(process, wid, "targets-first", (44, 102, "攻击目标 2"), (44, 190, "光标 (2, 1)"),
                   (439, 482, "F7 播放演出"), (610, 169, "HP 360"), pixels=((51 + 22, 227 + 44, (238, 195, 118)),))
            mix = AppMixCapture(target_pcm, process.pid, 20000)
            mix.start(process)
            send(process, wid, "key", "F7")
            expect(process, wid, "targets-bad-counter", (44, 94, "无法播放攻击预览"), (610, 169, "HP 360"))
            send(process, wid, "mousemove", "--window", wid, 72, 272, "click", 1)
            expect(process, wid, "targets-second", (44, 102, "攻击目标 2"), (44, 190, "光标 (1, 2)"))
            send(process, wid, "key", "F7")
            expect(process, wid, "targets-saf", (305, 482, "攻击预览"), pixels=TARGET_PREVIEW_PIXELS)
            send(process, wid, "key", "F7")
            expect(process, wid, "targets-counter", (305, 482, "反击预览"), pixels=COUNTER_PREVIEW_PIXELS)
            send(process, wid, "key", "Escape")
            expect(process, wid, "targets-retained", (44, 102, "攻击目标 2"), (44, 190, "光标 (1, 2)"), (610, 169, "HP 510"))
            receipt = mix.finish(process)
            runs = saf_pcm_runs(mix.wav)
            assert runs[0][0] == runs[-1][0] == 0 and [value for value, _ in runs if value] == [8192, 16384], runs
            report["target_mix"] = {"receipt": receipt, "runs": runs}
            send(process, wid, "key", "Escape")
            expect(process, wid, "targets-canceled", (44, 190, "光标 (0, 1)"), (439, 482, "F7 选目标"))
            send(process, wid, "key", "Escape", "Escape", "Escape", "Escape")
            assert process.wait(timeout=5) == 0

        def press(*keys):
            xkeys = {"ENTER": "Return", "ESC": "Escape", "SPACE": "space", "PAGEUP": "Prior", "PAGEDOWN": "Next"}
            send(process, wid, "key", *(xkeys.get(key, key.title()) for key in keys))

        inventory_save = work / "inventory.sav"
        inventory_config = make_inventory_config(target_config, inventory_save)
        with launch("inventory", dict(env, FDPSSDL_SAVE_PATH=str(inventory_save)), config_path=inventory_config) as (process, wid):
            def click(x, y):
                send(process, wid, "mousemove", "--window", wid, x, y, "click", 1)

            def inventory_expect(*labels):
                expect(process, wid, *labels)

            equipped = check_weapon_change(press, click, inventory_expect, inventory_save)
            equip_save = work / "equipped.sav"
            equip_save.write_bytes(inventory_save.read_bytes())
            check_item_discard(press, click, inventory_expect, inventory_save, equipped)
            send(process, wid, "key", "Escape")
            assert process.wait(timeout=5) == 0
        report["equip_save"] = fact(equip_save)
        report["discard_save"] = fact(inventory_save)
        exchange = work / "exchange"
        exchange.mkdir()
        tracks = make_battle_tracks(ffmpeg, cd1, exchange) if ffmpeg else []
        track_sources = [fact(path) for path in tracks]
        resolved = work / "resolved.sav"
        plain = target_plain()
        plain[0x12f3 + 0x40:0x12f3 + 0x42] = (350).to_bytes(2, "little")
        plain[0x1393 + 5] |= 0x80
        initial = encrypted_save(plain)[0]
        resolved.write_bytes(initial)
        resolved_env = dict(env, FDPSSDL_SAVE_PATH=str(resolved))
        resolved_music = work / "resolved-music"
        if ffmpeg:
            resolved_env.update(music_capture_env(resolved_music))
        with launch("resolved", resolved_env, config_path=target_config, executable=battle_app) as (process, wid):
            expect(process, wid, "resolved-menu", (37, 248, "继续"))
            mix = start_music_capture(resolved_music, process) if ffmpeg else None
            send(process, wid, "mousemove", "--window", wid, 74, 253, "click", 1)
            expect(process, wid, "resolved-ready", (184, 148, "回合 5"))
            send(process, wid, "key", "space", "Down", "F7", "F7")
            expect(process, wid, "resolved-media-error", (44, 94, "无法播放攻击演出"),
                   (610, 169, "HP 600"), (520, 169, "已行动"))
            if mix:
                time.sleep(LOOP_SECONDS)
            send(process, wid, "key", "F8")
            expect(process, wid, "resolved-enemy-error", (44, 94, "无法播放攻击演出"),
                   (610, 169, "HP 589"), (184, 148, "回合 5"))
            if mix:
                time.sleep(2 * LOOP_SECONDS)
            send(process, wid, "key", "F8")
            expect(process, wid, "resolved-enemy-retry", (305, 482, "攻击"), (610, 169, "HP 552"),
                   pixels=COUNTER_PREVIEW_PIXELS)
            if mix:
                time.sleep(LOOP_SECONDS)
            send(process, wid, "key", "Escape")
            expect(process, wid, "resolved-new-round", (184, 148, "回合 6"), (610, 169, "HP 552"))
            if mix:
                time.sleep(LOOP_SECONDS)
            assert resolved.read_bytes() == initial
            send(process, wid, "key", "Return")
            send(process, wid, "mousemove", "--window", wid, 207, 489, "click", 1)
            expect(process, wid, "resolved-saved", (44, 350, "已保存活动快照"))
            plain[0x30c3] = 6
            plain[0x30c8:0x30ca] = plain[0x12a3:0x12a5] = bytes((0, 1))
            plain[0x1393 + 5] &= 0x7f
            plain[0x12a3 + 0x40:0x12a3 + 0x42] = (552).to_bytes(2, "little")
            plain[0x12f3 + 0x40:0x12f3 + 0x42] = (343).to_bytes(2, "little")
            assert resolved.read_bytes() == encrypted_save(plain)[0]
            report["resolved_save"] = fact(resolved)
            send(process, wid, "key", "Escape", "Escape", "Escape")
            if mix:
                expect(process, wid, "resolved-menu-music-restored", (350, 230, "CD1 02 播放中"))
                music = report["resolved_music"] = finish_music_capture(
                    mix, process, [MENU_TONE, 0, CD1_ENEMY_TONE, CD1_BATTLE_TONE, MENU_TONE],
                )
                enemy_loop = music["tone_runs"][2]
                assert enemy_loop["verified_loop_frames"] >= LOOP_FRAMES, enemy_loop
                print(f"phase music: {music['summary']['frames']} stereo PCM frames, continued through retry")
            send(process, wid, "key", "Escape")
            assert process.wait(timeout=5) == 0

        swap_disc = exchange / "PACK.VFS"
        swap_disc.write_bytes(pack(b"1"))
        swap_config = work / "swap.cfg"
        swap_config.write_text(target_config.read_text(encoding="utf-8").replace("cd2_dir=cd2", "cd2_dir=exchange"),
                               encoding="utf-8")
        handoff = work / "victory.sav"
        plain = victory_plain(17)
        initial = encrypted_save(plain)[0]
        handoff.write_bytes(initial)
        victory_env = dict(env, FDPSSDL_SAVE_PATH=str(handoff))
        music_dir = work / "victory-music"
        if ffmpeg:
            victory_env.update(music_capture_env(music_dir))
        with launch("victory", victory_env, config_path=swap_config, executable=battle_app) as (process, wid):
            expect(process, wid, "victory-menu", (37, 248, "继续"))
            mix = start_music_capture(music_dir, process) if ffmpeg else None
            send(process, wid, "mousemove", "--window", wid, 74, 253, "click", 1)
            current = ((44, 148, "关卡 17"), (184, 148, "回合 5"), (694, 148, "CD1"))
            successor = ((44, 148, "关卡 18"), (184, 148, "回合 1"), (324, 148, "单位 1"),
                         (694, 148, "CD2"), (44, 190, "光标 (2, 2)"))
            confirmation = (*current, (44, 282, "目标关卡 18  回合 1"), (44, 314, "需要 CD2"))
            expect(process, wid, "victory-battle", *current)
            send(process, wid, "key", "space", "Down", "F7")
            expect(process, wid, "victory-target", (439, 482, "F7 攻击"), (610, 169, "HP 24"))
            send(process, wid, "key", "F7")
            expect(process, wid, "victory-attack", *current, (305, 482, "攻击"), pixels=TARGET_PREVIEW_PIXELS)
            send(process, wid, "key", "Escape")
            outro = (*current, (305, 482, "过关演出"), (171, 482, "Esc 完成"))
            expect(process, wid, "victory-outro", *outro, pixels=STAGE_OUTRO_FIRST_PIXELS)
            send(process, wid, "key", "Return")
            expect(process, wid, "victory-outro-ignores-save", *outro)
            assert handoff.read_bytes() == initial
            send(process, wid, "key", "Escape")
            dialogue = (*current, (305, 482, "过关对白"), (171, 482, "跳过"))
            same_speaker = (*dialogue, (37, 482, "下一页"), (76, 312, "说话单位 0"))
            expect(process, wid, "victory-dialogue-first", *same_speaker, pixels=DIALOGUE_FIRST_PIXELS)
            send(process, wid, "key", "Return")
            expect(process, wid, "victory-dialogue-wrap", *same_speaker, pixels=DIALOGUE_WRAP_PIXELS)
            send(process, wid, "key", "Return")
            expect(process, wid, "victory-dialogue-continued", *same_speaker, pixels=DIALOGUE_CONTINUED_PIXELS)
            send(process, wid, "key", "Return")
            expect(process, wid, "victory-dialogue-last", *dialogue, (37, 482, "继续过关"), (76, 312, "说话单位 3"),
                   pixels=DIALOGUE_LAST_PIXELS)
            assert handoff.read_bytes() == initial
            send(process, wid, "key", "Escape")
            expect(process, wid, "victory-needs-disc", *confirmation, (37, 482, "进入下一关"))
            send(process, wid, "key", "Return")
            expect(process, wid, "victory-wrong-disc", *confirmation, (44, 350, "无法进入下一关"))
            if mix:
                time.sleep(LOOP_SECONDS)
            send(process, wid, "key", "Escape")
            expect(process, wid, "victory-canceled", *current, (44, 94, "已取消交接"), (520, 169, "已行动"),
                   (439, 482, "F8 继续过关"))
            if mix:
                time.sleep(LOOP_SECONDS)
            send(process, wid, "key", "F8", "Return")
            expect(process, wid, "victory-reopened", *confirmation)
            swap_disc.write_bytes(cd2_pack)
            send(process, wid, "key", "Return")
            expect(process, wid, "victory-next-stage", *successor, (44, 94, "已进入下一关"), (610, 169, "HP 600"))
            if mix:
                time.sleep(LOOP_SECONDS)
            assert handoff.read_bytes() == initial
            send(process, wid, "key", "Return")
            send(process, wid, "mousemove", "--window", wid, 207, 489, "click", 1)
            expect(process, wid, "victory-saved", *successor, (44, 350, "已保存活动快照"))
            assert handoff.read_bytes() == victory_save(plain, 18)
            report["victory_save"] = fact(handoff)
            send(process, wid, "key", "Escape", "Escape", "Escape")
            if mix:
                expect(process, wid, "victory-menu-music-restored", (350, 230, "CD1 02 播放中"))
                music = report["victory_music"] = finish_music_capture(
                    mix, process, [MENU_TONE, CD1_BATTLE_TONE, CD2_BATTLE_TONE, MENU_TONE],
                )
                assert music["tone_runs"][1]["verified_loop_frames"] >= LOOP_FRAMES, music["tone_runs"]
                report["victory_outro_cue_frames"] = check_stage_outro_pcm(mix.wav, completed=False)
                print(f"outro cue: {report['victory_outro_cue_frames']} PCM frames before skip")
                print(f"battle music: {music['summary']['frames']} stereo PCM frames, cross-disc cues and continuous loop")
            else:
                report["victory_music"] = "FFmpeg unavailable"
                print("battle music capture skipped: FFmpeg unavailable")
            send(process, wid, "key", "Escape")
            assert process.wait(timeout=5) == 0
        assert track_sources == [fact(path) for path in tracks]

        entry_config, entry_save = make_entry_fixture(work / "entry", ffmpeg)
        report["entry_sources"] = entry_source_facts(entry_config)
        entry_env = dict(env, FDPSSDL_SAVE_PATH=str(entry_save))
        entry_mix = work / "entry-pcm"
        entry_capture_ms = 50000
        if ffmpeg:
            entry_env.update(music_capture_env(entry_mix, entry_capture_ms))

        with launch("entry", entry_env, config_path=entry_config) as (process, wid):
            expect(process, wid, "entry-menu", (37, 248, "继续"))
            mix = start_music_capture(entry_mix, process, entry_capture_ms) if ffmpeg else None

            check_entry_cues(press, lambda *args, **kwargs: expect(process, wid, *args, **kwargs), entry_save, bool(mix))
            if mix:
                report["entry_mix"] = finish_music_capture(mix, process, [
                    MENU_TONE, CD1_BATTLE_TONE, CD1_ENEMY_TONE, CD1_BATTLE_TONE, CD2_NEXT_TONE, MENU_TONE,
                ])
                report["configured_outro_cue_frames"] = check_stage_outro_pcm(mix.wav, completed=True)
                print(f"configured stage handoff: {report['entry_mix']['summary']['frames']} PCM frames, one outro cue")
            send(process, wid, "key", "Escape")
            assert process.wait(timeout=5) == 0
        assert report["entry_sources"] == entry_source_facts(entry_config)

        campaign_config, campaign_save = make_campaign_fixture(work / "campaign")
        report["campaign_sources"] = campaign_sources(campaign_config)
        campaign_pcm = work / "campaign-pcm"
        campaign_env = dict(env, FDPSSDL_SAVE_PATH=str(campaign_save),
                            **music_capture_env(campaign_pcm, CAMPAIGN_CAPTURE_MS))
        with launch("campaign", campaign_env, config_path=campaign_config) as (process, wid):
            expect(process, wid, "campaign-menu", (37, 248, "新游戏"))
            mix = AppMixCapture(campaign_pcm, process.pid, CAMPAIGN_CAPTURE_MS)
            check_campaign(press, lambda x, y: send(process, wid, "mousemove", "--window", wid, x, y, "click", 1),
                           lambda *args, **kwargs: expect(process, wid, *args, **kwargs), campaign_save,
                           lambda: mix.start(process))
            time.sleep(0.15)
            report["campaign_mix"] = mix.finish(process)
            report["campaign_pcm"] = check_campaign_pcm(mix.wav)
            send(process, wid, "key", "Escape")
            assert process.wait(timeout=5) == 0
        campaign_start = campaign_config.with_name("start.sav")
        alias_env = dict(env, FDPSSDL_SAVE_PATH=str(campaign_start))
        with launch("campaign-alias", alias_env, config_path=campaign_config.with_name(MISSING_SPELL_CONFIG)) as (process, wid):
            expect(process, wid, "campaign-alias-menu", (37, 248, "新游戏"))
            check_campaign_start_alias(press, lambda *args, **kwargs: expect(process, wid, *args, **kwargs), campaign_start)
            send(process, wid, "key", "Escape")
            assert process.wait(timeout=5) == 0
        tavern_save = campaign_config.with_name(TAVERN_SAVE)
        tavern_env = dict(env, FDPSSDL_SAVE_PATH=str(tavern_save))
        with launch("tavern-only", tavern_env, config_path=campaign_config.with_name(TAVERN_ONLY_CONFIG)) as (process, wid):
            expect(process, wid, "tavern-only-menu", (37, 248, "新游戏"))
            check_tavern_only(press, lambda x, y: send(process, wid, "mousemove", "--window", wid, x, y, "click", 1),
                              lambda *args, **kwargs: expect(process, wid, *args, **kwargs), tavern_save)
            send(process, wid, "key", "Escape")
            assert process.wait(timeout=5) == 0
        assert campaign_sources(campaign_config) == report["campaign_sources"]
        print(f"fdps campaign PCM: {report['campaign_pcm']}")

        assert target_sources == [fact(path) for path in (target_config, target_save, *sorted(target_install.iterdir()))]

        assert sources() == before
        assert all(entry["ok"] for entry in report["cleanup"]), report["cleanup"]
        report["passed"] = True
        print(f"fdps desktop: {len(report['checkpoints'])} X11 checkpoints, "
              f"{report['wav_mix']['summary']['frames']} stereo PCM frames, "
              f"{len(before)} unchanged sources")
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


def interrupted(signum, _frame):
    raise SystemExit(128 + signum)


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, interrupted)
    if sys.argv[1:2] in (["--victory"], ["--progression"]):
        app, artifacts, xdotool, *optional = (Path(arg).resolve() for arg in sys.argv[2:])
        run(app, artifacts, xdotool, None, *optional, victory=sys.argv[1] == "--victory",
            progression=sys.argv[1] == "--progression")
    else:
        run(*(Path(arg).resolve() for arg in sys.argv[1:]))
