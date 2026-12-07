"""Check the desktop launch menu and its local CD1 sound with synthetic inputs."""
from array import array
import configparser
import hashlib
import json
import os
from pathlib import Path
from shutil import copyfile
import sys
import tempfile
import time
import wave

from PIL import Image

from fdps_fmv_window import make_fixture
from fdps_intro_window import expect_desktop, logo_fixture, skip_opening
from fdps_target_window import background_click
from launcher_windows_test import ROOT, setup_glyphs
from fd2_app_mix_capture import AppMixCapture, fact
from run_original_comparison import Capture, driver_call, running
from disc_fixture import HDD_ASSETS, pack
from cdda_vorbis_fixture import encode_track
from fdps_battle_music_fixture import (
    CD1_BATTLE_TONE, CD1_ENEMY_TONE, CD2_NEXT_TONE, MENU_TONE,
    finish_music_capture, music_capture_env, start_music_capture,
)
from fdps_entry_cues_fixture import check_entry_cues, entry_source_facts, make_entry_fixture
from fdps_resume_fixture import check_stage_outro_pcm, make_install, snapshot


def run(app, driver, artifacts, ffmpeg=None):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="menu-", dir=artifacts))
    install = work / "install"
    cd1, cd2, no_track = install / "cd1", install / "cd2", work / "no-track"
    for number, directory in ((1, cd1), (2, cd2), (1, no_track)):
        (directory / "audio").mkdir(parents=True)
        (directory / "PACK.VFS").write_bytes(pack(bytes(str(number), "ascii")))
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"menu fixture")
    make_install(install, extra_misc=logo_fixture()[0].items())
    preview = make_fixture(cd1 / "FD1.VID", cd1 / "FD1.AUD", step_seconds=3)[0]
    copyfile(cd1 / "FD1.VID", no_track / "FD1.VID")
    if ffmpeg:
        track = cd1 / "audio/track02.ogg"
        encode_track(ffmpeg, track, seconds=0.4)
        copyfile(track, cd2 / "audio/track02.ogg")
    config = work / "menu.cfg"
    config.write_text(f"[paths]\ngame_dir = {install.as_posix()}\n", encoding="utf-8")
    silent = work / "missing.cfg"
    saved_cues = ("[battle.17]\ntrack = 0\n# saved with the path settings\n"
                  "\n[round.17.6.1]\ndialogue = ROUND.TXT\nnext = 0\n")
    silent.write_text(f"[paths]\ngame_dir = {install.as_posix()}\ncd1_dir = {no_track.as_posix()}\n\n" + saved_cues,
                      encoding="utf-8")
    originals = [path for root in (install, no_track) for path in root.rglob("*") if path.is_file()]

    def identities():
        return {str(path.relative_to(work)): hashlib.sha256(path.read_bytes()).hexdigest() for path in originals}

    before = identities()
    report = {"exe": fact(app), "media_sha256": before, "processes": [], "checkpoints": [], "clicks": [], "passed": False}
    env = {key: val for key, val in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1", SDL_PREFERRED_LOCALES="zh_CN",
               SDL_LOGGING="audio=debug,app=debug")
    font = setup_glyphs()
    menu_labels = ((478, 126, "10/10 必需文件"), (478, 198, "PACK.VFS 已验证"))
    menu_audio = (350, 230, "CD1 02 播放中" if ffmpeg else "音轨缺失或无效")

    def launch(name, settings=config, environment=env):
        return running([str(app), "--config", str(settings)], work, environment, work / (name + ".log"),
                       driver, report["processes"])

    def expect(process, name, *labels, pixels=()):
        expect_desktop(driver, process, work / (name + ".bmp"), font, report["checkpoints"], *labels, pixels=pixels)

    try:
        if ffmpeg:
            mix_dir = work / "pcm"
            mix_dir.mkdir()
            save = work / "handoff.sav"
            cd1_save, cd2_save = (snapshot(stage, 1) for stage in (17, 18))
            save.write_bytes(cd1_save)
            capture_env = dict(env, FDPSSDL_SAVE_PATH=str(save), FDPSSDL_APP_PCM_CAPTURE_DIR=str(mix_dir),
                               FDPSSDL_APP_PCM_CAPTURE_MAX_MS="20000")
            with launch("loop", environment=capture_env) as process:
                controls = Capture(driver, process, work, startup_skip=False)
                skip_opening(controls, work / "loop.log")
                expect(process, "menu-playing", *menu_labels, menu_audio)
                mix = AppMixCapture(mix_dir, process.pid, 20000)
                mix.start(process)
                time.sleep(1.2)

                for _ in range(3):
                    controls.key("DOWN")
                controls.key("ENTER")
                scene17 = ((44, 148, "关卡 17"), (694, 148, "CD1"))
                scene18 = ((44, 148, "关卡 18"), (694, 148, "CD2"))
                expect(process, "handoff-initial-cd1", *scene17, (37, 482, "存档"))
                save.write_bytes(cd2_save)
                controls.key("ENTER")
                controls.key("ENTER")
                expect(process, "handoff-pending-cd2", *scene17, (44, 314, "需要 CD2"))
                controls.key("ESC")
                expect(process, "handoff-canceled", *scene17, (44, 350, "已取消读取"))
                controls.key("ENTER")
                controls.key("ENTER")
                expect(process, "handoff-in-cd2", *scene18, (37, 482, "存档"))
                assert save.read_bytes() == cd2_save

                save.write_bytes(cd1_save)
                controls.key("ENTER")
                controls.key("ENTER")
                expect(process, "handoff-pending-cd1", *scene18, (44, 314, "需要 CD1"))
                controls.key("ENTER")
                expect(process, "handoff-returned-cd1", *scene17, (37, 482, "存档"))
                controls.key("ESC")
                controls.key("ESC")
                expect(process, "handoff-menu-music", *menu_labels, menu_audio)
                time.sleep(.45)
                report["app_mix"] = mix.finish(process)
                with wave.open(str(mix.wav), "rb") as wav:
                    assert (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (2, 2, 48000)
                    frames = wav.getnframes()
                    pcm = array("h", wav.readframes(frames))
                assert frames > 48000 + 2 * 14400, frames
                left, right = pcm[0::2], pcm[1::2]
                assert left != right
                for channel in (left, right):
                    assert all(max(abs(value) for value in channel[at:at+4800]) > 3000
                               for at in range(0, 48000, 4800))
                    assert max(abs(value) for value in channel[-14400:]) > 3000
                assert any(not any(pcm[2*at:2*(at+14400)])
                           for at in range(48000, frames - 28800, 4800))
                assert save.read_bytes() == cd1_save
                report["loop_frames"] = frames
                print(f"CD1 menu music after CD1 -> CD2 -> CD1: {frames} stereo PCM frames")
                controls.key("ESC")
                assert process.wait(timeout=5) == 0
        else:
            report["app_mix"] = "ffmpeg unavailable"

        with launch("navigation") as process:
            controls = Capture(driver, process, work, startup_skip=False)
            skip_opening(controls, work / "navigation.log")
            expect(process, "menu-navigation", *menu_labels, menu_audio)
            controls.key("DOWN")
            controls.key("ENTER")
            expect(process, "paths", (172, 101, "10/10 必需文件"), (172, 203, "PACK.VFS 已验证"))
            controls.key("ESC")
            expect(process, "from-paths", *menu_labels, menu_audio)
            controls.key("ENTER")
            controls.wait(preview, startup=True, timeout=6)
            target = work / "intro.bmp"
            copyfile(work / f"window-{process.pid}-current.bmp", target)
            with Image.open(target) as shot:
                assert shot.size == (640, 400)
            report["checkpoints"].append({"frame": fact(target), "size": [640, 400]})
            controls.key("ESC")
            expect(process, "from-intro", *menu_labels, menu_audio)
            controls.key("ESC")
            assert process.wait(timeout=5) == 0

        with launch("missing", silent) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect(process, "menu-silent", *menu_labels, (350, 230, "音轨缺失或无效"),
                   (350, 252, "缺少 FD1.VID 或 FD1.AUD"))
            controls.key("ENTER")
            expect(process, "missing-opens-paths", (172, 101, "10/10 必需文件"), (172, 203, "PACK.VFS 已验证"))
            controls.key("DOWN")
            controls.key("DELETE")
            expect(process, "restore-default-disc", (178, 249, "过场 2/6"))
            for _ in range(4):
                controls.key("TAB")
            controls.key("ENTER")
            expect(process, "from-save", *menu_labels, menu_audio)
            values = configparser.ConfigParser(interpolation=None)
            saved_settings = silent.read_text(encoding="utf-8")
            assert saved_cues in saved_settings
            values.read_string(saved_settings)
            assert Path(values["paths"]["game_dir"]).resolve() == install
            assert not values["paths"]["cd1_dir"]
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0

        entry_cfg, entry_save = make_entry_fixture(work / "entry", ffmpeg)
        report["entry_sources"] = entry_source_facts(entry_cfg)
        entry_env = dict(env, FDPSSDL_SAVE_PATH=str(entry_save))
        entry_mix = work / "entry-pcm"
        entry_capture_ms = 50000
        if ffmpeg:
            entry_env.update(music_capture_env(entry_mix, entry_capture_ms))
        with launch("entry", entry_cfg, entry_env) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect(process, "entry-menu", *menu_labels, menu_audio)
            mix = start_music_capture(entry_mix, process, entry_capture_ms) if ffmpeg else None

            def press(*keys):
                for key in keys:
                    if key in ("F6", "F7", "F8"):
                        background_click(driver, process, report, 350 if key == "F6" else 489, 486)
                    else:
                        controls.key(key)

            check_entry_cues(press, lambda *args, **kwargs: expect(process, *args, **kwargs), entry_save, bool(mix))
            if mix:
                report["entry_mix"] = finish_music_capture(mix, process, [
                    MENU_TONE, CD1_BATTLE_TONE, CD1_ENEMY_TONE, CD1_BATTLE_TONE, CD2_NEXT_TONE, MENU_TONE,
                ])
                report["configured_outro_cue_frames"] = check_stage_outro_pcm(mix.wav, completed=True)
                print(f"configured stage handoff: {report['entry_mix']['summary']['frames']} PCM frames, one outro cue")
            controls.key("ESC")
            assert process.wait(timeout=5) == 0
        assert report["entry_sources"] == entry_source_facts(entry_cfg)

        assert identities() == before
        assert not list(work.rglob("FDE.SAV"))
        report["passed"] = True
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
