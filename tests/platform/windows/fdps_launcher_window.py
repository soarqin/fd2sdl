"""Check FDPS setup and audio preview with synthetic media, owned HWND input and WGC."""
from array import array
import configparser
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import time
import wave

from PIL import Image

from launcher_windows_test import ROOT, check_glyphs, select_path, setup_glyphs
from fd2_app_mix_capture import AppMixCapture
from run_original_comparison import Capture, driver_call, running

sys.path.insert(0, str(ROOT / "tests/fdps"))
from cdda_vorbis_fixture import encode_track
from disc_fixture import HDD_ASSETS, pack, vfs
from wav_preview_fixture import check_wav_preview_pcm, effect_entries


def run(app, driver, artifacts, ffmpeg=None):
    if artifacts.resolve().is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="setup-", dir=artifacts))
    install, second = work / "install", work / "second-disc"
    (install / "CD1/audio").mkdir(parents=True)
    (install / "cd2").mkdir()
    second.mkdir()
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"" if name == "FACE.CEL" else b"fixture")

    installation_wav = install / "MISC.VFS"
    cd1_pack, cd2_pack = install / "CD1/PACK.VFS", second / "PACK.VFS"
    installation_wav.write_bytes(vfs(effect_entries(160)))
    cd1_pack.write_bytes(vfs({"PASS.DAT": b"1", "MISC.VFS": vfs(effect_entries(64))}))
    track = install / "CD1/audio/track02.ogg"
    if ffmpeg:
        encode_track(ffmpeg, track, seconds=12)
    else:
        track.write_bytes(b"presence")
    (install / "cd2/PACK.VFS").write_bytes(pack(b"1"))
    cd2_pack.write_bytes(vfs({"PASS.DAT": b"2", "MISC.VFS": vfs(effect_entries(144))}))
    (second / "FD2.VID").write_bytes(b"presence")
    config = work / "fdpssdl.cfg"
    media = [p for root in (install, second) for p in root.rglob("*") if p.is_file()]
    before = {str(p.relative_to(work)): hashlib.sha256(p.read_bytes()).hexdigest() for p in media}
    report = {"exe_sha256": hashlib.sha256(app.read_bytes()).hexdigest(),
              "processes": [], "checkpoints": [], "picker_input": [], "media_sha256": before}
    env = dict(os.environ, SDL_PREFERRED_LOCALES="zh_CN", FDPSSDL_CONFIG="none", FDPSSDL_SAVE_PATH="",
               FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_AUDIO_DRIVER="dummy")
    font = setup_glyphs()

    def expect(process, name, *labels, selected=None):
        target = work / (name + ".bmp")
        deadline = time.monotonic() + 8
        while True:
            try:
                driver_call(driver, "capture", process, target)
                with Image.open(target) as bmp:
                    image = bmp.convert("RGB")
                assert image.size == (840, 532), (name, image.size)
                for x, y, label in labels:
                    check_glyphs(font, image, x, y, label)
                if selected:
                    assert image.getpixel(selected) == (238, 195, 118), (name, selected)
                report["checkpoints"].append({"frame": target.name, "size": image.size, "labels": labels,
                                              "selected": selected})
                return
            except RuntimeError as error:
                if not any(reason in str(error) for reason in
                           ("no visible window", "blank or nearly uniform", "geometry changed")):
                    raise
                if time.monotonic() >= deadline:
                    raise
            except AssertionError:
                if time.monotonic() >= deadline:
                    raise
            time.sleep(.15)

    def launch(name, *args):
        return running([str(app), "--setup", *args], work, env, work / (name + ".log"), driver,
                       report["processes"], settings=config)

    try:
        with launch("first") as process:
            controls = Capture(driver, process, work)
            expect(process, "empty", (172, 101, "0/10 必需文件"), (89, 147, "BACKGRND.VFS"),
                   (172, 203, "PACK.VFS 无法读取"), (172, 305, "PACK.VFS 无法读取"))
            controls.key("ENTER")
            select_path(process, report["picker_input"], install)
            expect(process, "fixed-layout", (172, 101, "9/10 必需文件"), (89, 147, "FACE.CEL"),
                   (172, 203, "PACK.VFS 已验证"), (42, 249, "音轨 1/21"), (172, 305, "PACK.VFS 盘号不符"))
            controls.key("DOWN")
            controls.key("DOWN")
            controls.key("ENTER")
            select_path(process, report["picker_input"], second)
            expect(process, "override", (172, 305, "PACK.VFS 已验证"), (42, 351, "音轨 0/15"),
                   (178, 351, "过场 1/6"), (300, 351, "缺失的音轨将静音播放"))
            controls.key("ENTER")
            select_path(process, report["picker_input"])
            expect(process, "picker-cancel", (172, 305, "PACK.VFS 已验证"), (178, 351, "过场 1/6"))
            assert not config.exists()
            for _ in range(3):
                controls.key("TAB")
            expect(process, "setup-save-selected", selected=(700, 502))
            controls.key("ENTER")
            assert process.wait(timeout=5) == 0

        saved = config.read_bytes()
        values = configparser.ConfigParser(interpolation=None)
        values.read_string(saved.decode("utf-8"))
        assert Path(values["paths"]["game_dir"]).resolve() == install
        assert values["paths"]["cd1_dir"] == ""
        assert Path(values["paths"]["cd2_dir"]).resolve() == second
        assert values["paths"]["save_path"] == "FDE.SAV"

        with launch("reopened") as process:
            controls = Capture(driver, process, work)
            expect(process, "reopened", (172, 305, "PACK.VFS 已验证"), (178, 351, "过场 1/6"))
            controls.key("F2")
            expect(process, "traditional", (172, 305, "PACK.VFS 已驗證"), (42, 249, "音軌 1/21"))
            controls.key("DOWN")
            controls.key("DOWN")
            controls.key("DELETE")
            expect(process, "reset-to-fixed-layout", (172, 305, "PACK.VFS 光碟編號不符"))
            controls.key("ESC")
            assert process.wait(timeout=5) == 0

        with launch("read-only", "--no-config") as process:
            controls = Capture(driver, process, work)
            expect(process, "without-config", (28, 436, "未启用配置文件"), (172, 101, "0/10 必需文件"))
            for _ in range(5):
                controls.key("TAB", fast=True)
            controls.key("ENTER")
            expect(process, "save-disabled", (28, 436, "未启用配置文件"))
            controls.key("ESC")
            assert process.wait(timeout=5) == 0

        if ffmpeg:
            mix_dir = work / "cd-audio-pcm"
            mix_dir.mkdir()
            preview_env = dict(env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(mix_dir),
                               FDPSSDL_APP_PCM_CAPTURE_MAX_MS="45000",
                               FDPSSDL_APP_PCM_CAPTURE_QUIET="1")
            with running([str(app), "--cd-audio"], work, preview_env, work / "cd-audio.log", driver,
                         report["processes"], settings=config) as process:
                controls = Capture(driver, process, work)
                expect(process, "cd1-mounted", (667, 104, "当前光盘"), (172, 319, "已停止"))
                mix = AppMixCapture(mix_dir, process.pid, 45000)
                mix.start(process)
                controls.key("ENTER")
                expect(process, "cd1-playing", (172, 319, "播放中"))
                controls.key("SPACE")
                expect(process, "cd1-paused", (172, 319, "已暂停"))
                controls.key("SPACE")
                expect(process, "cd1-resumed", (172, 319, "播放中"))
                controls.key("PAGEDOWN")
                expect(process, "cd2-mounted", (667, 206, "当前光盘"), (172, 319, "已停止"))
                controls.key("ENTER")
                expect(process, "cd2-missing", (172, 319, "已停止"), (42, 352, "音轨缺失或无效"))
                controls.key("PAGEUP")
                expect(process, "cd1-remounted", (667, 104, "当前光盘"), (172, 319, "已停止"))
                report["app_mix"] = mix.finish(process)
                with wave.open(str(mix.wav), "rb") as pcm:
                    assert (pcm.getnchannels(), pcm.getsampwidth(), pcm.getframerate()) == (2, 2, 48000)
                    samples = array("h", pcm.readframes(pcm.getnframes()))
                assert len(samples) == 2 * report["app_mix"]["summary"]["frames"]
                assert len(samples) > 1024 and not any(samples[:512]) and not any(samples[-512:])
                peaks = [max(map(abs, samples[channel::2])) for channel in range(2)]
                assert peaks[0] > 2048 and peaks[1] > 2048 and peaks[0] != peaks[1], peaks
                report["pcm_peak_s16"] = peaks
                controls.key("ESC")
                assert process.wait(timeout=5) == 0
            report["cd_audio_preview"] = "passed"
        else:
            report["cd_audio_preview"] = "skipped: ffmpeg not found"

        mix_dir = work / "wav-preview-pcm"
        mix_dir.mkdir()
        preview_env = dict(env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(mix_dir),
                           FDPSSDL_APP_PCM_CAPTURE_MAX_MS="45000", FDPSSDL_APP_PCM_CAPTURE_QUIET="1")
        saved_cd1 = cd1_pack.read_bytes()
        cd1_pack.write_bytes(pack(b"2"))
        try:
            with running([str(app), "--cd-audio"], work, preview_env, work / "wav-preview.log", driver,
                         report["processes"], settings=config) as process:
                controls = Capture(driver, process, work)
                expect(process, "wav-no-disc", (42, 352, "换盘失败，盘号不符"), (440, 319, "BEEP.WAV"),
                       (563, 316, "F3 安装音效"), (695, 316, "F4 光盘音效"))
                mix = AppMixCapture(mix_dir, process.pid, 45000)
                mix.start(process)
                controls.key("F4")
                expect(process, "wav-select-disc", (42, 352, "请选择可用的光盘"))
                controls.key("F3")
                expect(process, "wav-installed", (42, 352, "已播放安装音效"))
                controls.key("DELETE")
                expect(process, "wav-stopped-without-disc", (42, 352, "已停止试听"))

                cd1_pack.write_bytes(saved_cd1)
                controls.key("PAGEUP")
                expect(process, "wav-cd1-mounted", (667, 104, "当前光盘"))
                delivery = json.loads(driver_call(driver, "click", process, (740, 324)))
                report["wav_click"] = delivery
                assert delivery["pid"] == process.pid and (delivery["x"], delivery["y"]) == (740, 324)
                assert all(delivery[key] for key in ("hwnd", "move", "down", "up", "background"))
                expect(process, "wav-cd1-playing", (42, 352, "已播放光盘音效"))
                saved_cd2 = cd2_pack.read_bytes()
                try:
                    cd2_pack.write_bytes(pack(b"1"))
                    controls.key("PAGEDOWN")
                    expect(process, "wav-wrong-disc", (667, 104, "当前光盘"), (42, 352, "换盘失败，盘号不符"))
                finally:
                    cd2_pack.write_bytes(saved_cd2)
                controls.key("PAGEDOWN")
                expect(process, "wav-cd2-mounted", (667, 206, "当前光盘"))
                controls.key("F4")
                expect(process, "wav-cd2-playing", (42, 352, "已播放光盘音效"))
                controls.key("DELETE")
                expect(process, "wav-stopped-after-swap", (42, 352, "已停止试听"))

                saved_wav = installation_wav.read_bytes()
                try:
                    installation_wav.write_bytes(vfs({"BASEWAV.VFS": vfs({"BEEP.WAV": b"broken RIFF"})}))
                    controls.key("F3")
                    expect(process, "wav-invalid-sample", (42, 352, "无法播放音效"))
                finally:
                    installation_wav.write_bytes(saved_wav)
                receipt = mix.finish(process)
                report["wav_mix"] = receipt
                report["wav_pcm_runs"] = check_wav_preview_pcm(mix, receipt)
                controls.key("ESC")
                assert process.wait(timeout=5) == 0
        finally:
            cd1_pack.write_bytes(saved_cd1)
        report["wav_preview"] = "passed"

        assert config.read_bytes() == saved
        assert not (work / "FDE.SAV").exists()
        assert {str(p.relative_to(work)): hashlib.sha256(p.read_bytes()).hexdigest() for p in media} == before
        report["passed"] = True
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
