"""Exercise FDPS setup, config round trip, and the original title over owned WGC."""
import configparser
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from PIL import Image, ImageChops

from launcher_windows_test import ROOT, check_glyphs, select_path, setup_glyphs
from fd2_app_mix_capture import fact
from fd2_windows_job import owned_job_required
from fdps_window_support import background_click, capture_series, check_fmv_audio_source, skip_opening
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, driver_call, running


def read_title_frame(series, deadline, process=None):
    with (series / "frames.jsonl").open("rb") as index:
        while time.monotonic() < deadline:
            if process is not None and process.poll() is not None:
                return None
            start = index.tell()
            line = index.readline()
            if not line.endswith(b"\n"):
                index.seek(start)
                time.sleep(.02)
                continue
            row = json.loads(line)
            with Image.open(series / row["file"]) as source:
                image = source.convert("RGB")
            assert image.size == (960, 720), image.size
            if image.getextrema()[0] == (255, 255) and image.getcolors(7) is None:
                return row, image
    return None


def run(app, driver, artifacts, install, cd1, cd2):
    if any(artifacts.is_relative_to(root) for root in (install, cd1, cd2, (ROOT / "original_game").resolve())):
        raise ValueError("Artifact directory overlaps the source media")
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    sources = [(install / name, entry) for name, entry in identity["installation"].items()
               if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    sources += [(cd / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, cd in enumerate((cd1, cd2), 1)]
    sources += [(path, fact(path)) for path in (cd1 / "FD1.VID", cd1 / "FD1.AUD", cd1 / "audio/track02.ogg")]
    verify(sources)
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="setup-", dir=artifacts))
    config = work / "fdpssdl.cfg"
    save = work / "FDE.SAV"
    font = setup_glyphs()
    report = {"candidate": fact(app), "checkpoints": [], "keys": [], "clicks": [], "picker": [],
              "processes": [], "title_captures": {}, "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), FDPSSDL_TEST_AUDIO_QUIET="1", SDL_AUDIO_DRIVER="dummy",
               SDL_LOGGING="audio=debug,app=trace", SDL_PREFERRED_LOCALES="zh_CN")
    shader = work / "red-channel.glsl"
    shader.write_text("""#version 130
#ifdef VERTEX
in vec4 VertexCoord;
in vec2 TexCoord;
uniform mat4 MVPMatrix;
out vec2 uv;
void main() { gl_Position = MVPMatrix * VertexCoord; uv = TexCoord; }
#else
in vec2 uv;
uniform sampler2D Texture;
out vec4 pixel;
void main() { pixel = vec4(1, texture(Texture, uv).gb, 1); }
#endif
""", encoding="ascii")

    def frame(process, name, *labels, size=(800, 540)):
        target = work / (name + ".bmp")
        deadline = time.monotonic() + 12
        while True:
            try:
                driver_call(driver, "capture", process, (target, *size))
                with Image.open(target) as source:
                    image = source.convert("RGB")
                assert image.size == size and len(image.getcolors(image.width * image.height)) > 5
                for x, y, label in labels:
                    check_glyphs(font, image, x, y, label)
                report["checkpoints"].append({"file": target.name, "size": size, "labels": labels})
                return image
            except (AssertionError, RuntimeError):
                if time.monotonic() >= deadline or process.poll() is not None:
                    raise
                time.sleep(.10)

    def launch(log, *args):
        return running([str(app), *args], work, env, work / log, driver, report["processes"], settings=config)

    def controls_for(process):
        return Capture(driver, process, work, report["keys"], startup_skip=False)

    def title_frame(controls, name, log, *, log_offset=0):
        # 标题换窗口后只开一次 WGC 会话，保留交接时可能出现的空白帧。
        deadline = time.monotonic() + 8
        with log.open("rb") as stream:
            while True:
                stream.seek(log_offset)
                if b"FDPS CD source CD1/02 " in stream.read():
                    break
                if time.monotonic() >= deadline or controls.process.poll() is not None:
                    raise AssertionError((name, "Title did not start the CD1 music", log))
                time.sleep(.05)
        time.sleep(.7)  # 等窗口调整到游戏尺寸。
        record = report["title_captures"][name] = {}
        with capture_series(controls, name, record, size=(960, 720), max_ms=10000) as series:
            match = read_title_frame(series, time.monotonic() + 4, controls.process)
        assert match, (name, "No nonblank GLSL title frame", series)
        row, image = match
        report["checkpoints"].append({"file": f"{series.name}/{row['file']}", "size": image.size, "labels": []})
        return image

    def keys(controls, *names):
        for name in names:
            controls.key(name, fast=True)

    try:
        name, version = subprocess.check_output([app, "--no-config", "--version"], cwd=work,
                                                env=env, text=True, timeout=10).split()
        assert name == "fdpssdl"
        with launch("first.log", str(install)) as process:
            controls = controls_for(process)
            frame(process, "paths", (202, 27, f"FDPS-SDL  /  v{version}"),
                  (206, 93, "路径"), (214, 135, "选择安装目录"))
            keys(controls, "ENTER", "DOWN", "ENTER")
            select_path(process, report["picker"], cd1)
            frame(process, "cd1", (206, 380, "CD1 PACK.VFS 已验证"))
            keys(controls, "DOWN", "ENTER")
            select_path(process, report["picker"], cd2)
            frame(process, "cd2", (206, 380, "CD2 PACK.VFS 已验证"))
            keys(controls, "ENTER")
            select_path(process, report["picker"])
            frame(process, "cd2-cancel", (206, 380, "CD2 PACK.VFS 已验证"))
            keys(controls, "PAGEDOWN", "RIGHT", *("DOWN",) * 4, "RIGHT", "DOWN", "ENTER")
            select_path(process, report["picker"], shader)
            frame(process, "video", (206, 93, "画面"), (464, 335, shader.name))
            keys(controls, "PAGEDOWN", "LEFT", "DOWN", "RIGHT", "DOWN", "DOWN", "ENTER")
            frame(process, "sound", (206, 93, "声音"), (206, 415, "当前输出已静音"))
            keys(controls, "PAGEDOWN", *("DOWN",) * 3, "ENTER", "A")
            frame(process, "keyboard", (206, 93, "键盘"), (214, 255, "Down"))
            keys(controls, "PAGEDOWN", "LEFT")
            frame(process, "gamepad", (206, 93, "手柄"), (464, 135, "49"))
            keys(controls, "PAGEDOWN", "RIGHT", "RIGHT", "DOWN", "RIGHT", "DOWN", "RIGHT")
            frame(process, "rules", (206, 93, "节奏与规则"), (465, 27, "自定义节奏与规则"),
                  (464, 135, "最大成长"), (214, 175, "AI 攻击高防御目标"), (214, 215, "休息不回血"),
                  (464, 215, "开启"))
            keys(controls, *("DOWN",) * 6, "LEFT", "UP", "RIGHT", "UP", "RIGHT", "UP", "RIGHT",
                 "TAB", "RIGHT", "ENTER")
            assert process.wait(timeout=6) == 0

        values = configparser.ConfigParser()
        values.read(config, encoding="utf-8")
        assert Path(values["paths"]["game_dir"]) == install
        assert Path(values["paths"]["cd1_dir"]) == cd1 and Path(values["paths"]["cd2_dir"]) == cd2
        assert values["video"]["window_scale"] == "3" and values["video"]["aspect_4_3"] == "on"
        assert Path(values["video"]["shader"]) == shader
        assert values["audio"]["volume"] == "99" and values["audio"]["mute"] == "on"
        assert "A" in values["keyboard"]["down"].split(", ") and values["input"]["gamepad_deadzone"] == "49"
        assert dict(values["rules"]) == {"level_up_growth": "max_minus_one",
                                         "ai_attack_high_defense": "on", "disable_rest_healing": "on"}
        assert values["pacing"]["animation_speed"] == "101" and values["pacing"]["text_speed"] == "fast"
        assert values["pacing"]["new_game_battle_effect"] == "short" and values["pacing"]["new_game_info_board"] == "off"
        saved = config.read_bytes()

        with launch("cancel.log", "--setup") as process:
            controls = controls_for(process)
            frame(process, "reopen", (465, 27, "自定义节奏与规则"))
            keys(controls, "TAB", "TAB", "RIGHT", "RIGHT", "ENTER")
            frame(process, "reset", (465, 27, "默认节奏与规则"))
            keys(controls, "ESC")
            assert process.wait(timeout=6) == 0
        assert config.read_bytes() == saved

        with launch("game.log", "--setup") as process:
            controls = controls_for(process)
            frame(process, "before-start", (206, 93, "路径"))
            keys(controls, "TAB", "TAB", "ENTER")
            log = work / "game.log"
            skip_opening(controls, log)
            title = title_frame(controls, "title", log)
            keys(controls, "A")
            selected = frame(process, "mapped-down", size=(960, 720))
            assert ImageChops.difference(title, selected).getbbox()
            keys(controls, "F5")
            frame(process, "f5", (206, 93, "路径"), (465, 27, "自定义节奏与规则"))
            log_offset = log.stat().st_size
            background_click(driver, process, report, 688, 506)
            title_frame(controls, "title-after-f5", log, log_offset=log_offset)
            report["intro_audio"] = check_fmv_audio_source(log, cd1 / "FD1.AUD")
            assert f"CD1/02 " in log.read_text(encoding="utf-8", errors="replace")
        assert not save.exists() and config.read_bytes() == saved
        zip_path = os.environ.get("FDPSSDL_TEST_GAME_ZIP")
        if zip_path:
            archive = Path(zip_path).resolve(strict=True)
            with launch("game-zip.log", "--setup") as process:
                controls = controls_for(process)
                frame(process, "zip-picker", (214, 255, "选择游戏数据 ZIP"))
                keys(controls, "ENTER", "DOWN", "DOWN", "DOWN", "ENTER")
                select_path(process, report["picker"], archive)
                frame(process, "zip-selected", (464, 255, archive.drive), (206, 380, "安装文件 10/10"))
                keys(controls, "TAB", "ENTER")
                log = work / "game-zip.log"
                skip_opening(controls, log, timeout=22)
                zipped_title = title_frame(controls, "zip-title", log)
                report["zip_title_peak_working_set"] = int(subprocess.check_output(
                    ["powershell.exe", "-NoProfile", "-Command", f"(Get-Process -Id {process.pid}).PeakWorkingSet64"],
                    timeout=8))
                # 标题菜单中央保持静态，使用同一启动设置对照目录与 ZIP。
                region = (260, 215, 700, 415)
                assert not ImageChops.difference(title.crop(region), zipped_title.crop(region)).getbbox()
                output = log.read_text(encoding="utf-8").replace(chr(92), "/")
                assert f"FDPS FMV audio source {archive.as_posix()}/cd1/FD1.AUD" in output
                assert f"CD1/02 {archive.as_posix()}/cd1/audio/track02.ogg" in output
            values.read(config, encoding="utf-8")
            assert Path(values["paths"]["game_dir"]) == archive
            cd2_save = ROOT / "build/test-artifacts/dosbox-reference/fdps/cd2-field/dos/FDE.SAV"
            if cd2_save.is_file():
                save.write_bytes(cd2_save.read_bytes())
                with launch("zip-continue.log") as process:
                    log = work / "zip-continue.log"
                    controls = controls_for(process)
                    skip_opening(controls, log, timeout=22)
                    title_frame(controls, "zip-continue-title", log)
                    keys(controls, "A", "A", "ENTER")
                    deadline = time.monotonic() + 12
                    while "FDPS CD source CD2/07 " not in log.read_text(encoding="utf-8"):
                        if process.poll() is not None or time.monotonic() >= deadline:
                            raise AssertionError("Continue did not start the stage 18 CD2 track")
                        time.sleep(.08)
                    assert "FDPS disc prompt" not in log.read_text(encoding="utf-8")
                    frame(process, "zip-cd2-field", size=(960, 720))
                    report["automatic_cd2"] = fact(cd2_save)
                save.unlink()
        report["passed"] = True
    finally:
        try:
            verify(sources)
        finally:
            (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
            print(work)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
