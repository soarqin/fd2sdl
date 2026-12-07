"""Exercise optical startup, direct playback and the menu handoff with synthetic media."""
import hashlib
import json
import os
from pathlib import Path
from shutil import copyfile
import struct
import sys
import tempfile
import time

from PIL import Image

from fdps_fmv_window import make_fixture
from launcher_windows_test import ROOT, check_glyphs, setup_glyphs
from fd2_app_mix_capture import fact
from run_original_comparison import Capture, driver_call, running

sys.path.insert(0, str(ROOT / "tests/fdps"))
from disc_fixture import HDD_ASSETS, pack, vfs
from fdps_resume_fixture import pack_saf


def logo_fixture(hold_frames=12):
    # 第二段只绘制一个图块，必须保留前段的其余像素。
    def frame(grid, x, y):
        return struct.pack("<h6xHHhhBh4x", -1, 1, grid, x, y, 0, 0)

    colors = tuple(range(3, 52))
    tiles = [bytes((23, color)) * 24 for color in colors]
    background = [index % 48 for index in range(96)]
    grids = [struct.pack("<HH96h", 12, 8, *background), struct.pack("<HHh", 1, 1, 48)]
    logo = pack_saf([frame(0, 16, 4)] * hold_frames + [frame(1, 16, 4)] * hold_frames, grids, tiles, [])
    palette = bytearray(768)
    for color in colors:
        palette[color * 3:color * 3 + 3] = bytes((color, (color * 7) % 64, (color * 19) % 64))
    expected = Image.new("P", (320, 200))
    expected.putpalette(bytes((value << 2) | (value >> 4) for value in palette))
    for index, tile in enumerate(background):
        row, col = divmod(index, 12)
        x, y = 16 + col * 24, 4 + row * 24
        expected.paste(colors[tile], (x, y, x + 24, y + 24))
    expected.paste(colors[-1], (16, 4, 40, 28))
    return {"LOGO.SAF": logo, "DYNASTY.PAL": palette}, expected.convert("RGB")


def title_fixture():
    def cel(width, height, frames):
        offsets = [15 + (len(frames) + 1) * 4]
        for frame in frames:
            offsets.append(offsets[-1] + len(frame))
        return (struct.pack("<5s5H", b"CEL\x01\0", 15, width, height, len(frames), 2) +
                struct.pack(f"<{len(offsets)}I", *offsets) + b"".join(frames))

    # 合成色块用来区分每行的普通、选中与禁用帧。
    colors = (bytes((index, 7 * index % 64, 19 * index % 64)) for index in range(64))
    palette = b"".join(colors).ljust(768, b"\0")
    background = Image.new("P", (320, 200))
    background.putpalette(bytes((value << 2) | (value >> 4) for value in palette))
    bands = []
    for y in range(5):
        row = []
        for x in range(8):
            color = 1 + y * 8 + x
            background.paste(color, (x * 40, y * 40, (x + 1) * 40, (y + 1) * 40))
            row.append(bytes((39, color)))
        bands.append(b"".join(row) * 40)
    label_frames = [bytes((63, color, 20, color)) * 8 for color in range(41, 53)]
    frames = []
    for selected in range(4):
        expected = background.copy()
        for choice in range(4):
            y = 72 + choice * 17
            variant = 1 if selected == choice else 2 if choice in (1, 2) else 0
            expected.paste(41 + choice * 3 + variant, (119, y, 204, y + 8))
        frames.append(expected.convert("RGB"))
    return {"STBOARD.CEL": cel(320, 200, [b"".join(bands)]), "STSEL.CEL": cel(85, 8, label_frames),
            "STBOARD.PAL": palette}, frames


def expect_desktop(driver, process, target, font, checkpoints, *labels, pixels=(), timeout=6):
    deadline = time.monotonic() + timeout
    while True:
        try:
            driver_call(driver, "capture", process, (target, 840, 532))
            with Image.open(target) as shot:
                assert shot.size == (840, 532), shot.size
                for x, y, label in labels:
                    check_glyphs(font, shot, x, y, label)
                for x, y, color in pixels:
                    assert shot.getpixel((x, y))[:3] == color, (target, x, y, color)
                checkpoints.append({"frame": fact(target), "size": list(shot.size), "labels": labels, "pixels": pixels})
                return
        except RuntimeError as exc:
            if not any(item in str(exc) for item in ("no visible window", "blank or nearly uniform", "geometry changed",
                                                      "window closed during capture", "window client geometry does not match")):
                raise
            if time.monotonic() >= deadline:
                raise
        except AssertionError:
            if time.monotonic() >= deadline:
                raise
        time.sleep(.15)


def skip_opening(controls, log, timeout=10, *, log_start=0, pulse_ms=None):
    """Skip only the startup windows, then let the caller verify the destination screen."""
    deadline = time.monotonic() + timeout
    logo_skipped = False
    while controls.process.poll() is None and time.monotonic() < deadline:
        with log.open("rb") as stream:
            stream.seek(log_start)
            output = stream.read()
        if b"FDPS FMV audio source " in output:
            controls.key("ESC", fast=True, pulse_ms=pulse_ms)
            return
        if not logo_skipped and b"FDPS LOGO.SAF sample " in output:
            controls.key("ESC", fast=True, pulse_ms=pulse_ms)
            logo_skipped = True
        time.sleep(.002 if pulse_ms is not None else .035)
    raise AssertionError(f"Startup did not reach the movie window: {log}")


def check_fmv_audio_source(log, expected, *, count=1):
    prefix = "FDPS FMV audio source "
    lines = log.read_text(encoding="utf-8").splitlines()
    paths = [Path(line.split(prefix, 1)[1]) for line in lines if prefix in line]
    assert len(paths) == count and paths[-1].samefile(expected), (paths, expected)
    return fact(expected)


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="opening-", dir=artifacts))
    install, cd1, wrong, incomplete = (work / name for name in ("install", "disc-one", "wrong-disc", "missing-audio"))
    cd2 = install / "cd2"
    incomplete_cd2 = work / "second-disc-missing-audio"
    malformed = work / "malformed-video"
    for directory in (install, cd1, cd2, wrong, incomplete, incomplete_cd2, malformed):
        directory.mkdir()
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"startup fixture")
    logo, logo_last = logo_fixture(hold_frames=35)
    title, title_frames = title_fixture()
    (install / "MISC.VFS").write_bytes(vfs(logo | title))
    for directory, tag in ((cd1, b"1"), (wrong, b"2"), (incomplete, b"1"), (cd2, b"2"),
                           (incomplete_cd2, b"2"), (malformed, b"1")):
        (directory / "PACK.VFS").write_bytes(pack(tag))
    video, audio = cd1 / "FD1.VID", cd1 / "FD1.AUD"
    frames = make_fixture(video, audio, step_seconds=3)
    copyfile(video, incomplete / video.name)
    (malformed / video.name).write_bytes(video.read_bytes()[:128])
    copyfile(audio, malformed / audio.name)
    for directory in (install, cd2):
        copyfile(audio, directory / audio.name)
    fd2_frames = make_fixture(cd1 / "FD2.VID", cd1 / "FD2.AUD", palette_order=(1, 2, 0))
    end_frames = make_fixture(cd2 / "END.VID", cd2 / "END.AUD", palette_order=(2, 0, 1))
    copyfile(cd1 / "FD2.VID", cd1 / "END.VID")
    copyfile(cd2 / "END.AUD", cd1 / "END.AUD")
    copyfile(cd2 / "END.AUD", install / "END.AUD")
    copyfile(cd2 / "END.VID", incomplete_cd2 / "END.VID")

    def configuration(disc, *, name=None, game_dir="unused-install", second=None):
        path = work / ((name or disc.name) + ".cfg")
        text = f"[paths]\ngame_dir = {game_dir}\ncd1_dir = {disc.as_posix()}\n"
        if second:
            text += f"cd2_dir = {second.as_posix()}\n"
        path.write_text(text, encoding="utf-8")
        return path

    config, wrong_config, incomplete_config = map(configuration, (cd1, wrong, incomplete))
    default_optical = configuration(cd1, name="default-optical", game_dir="install")
    bad_optical = configuration(malformed, game_dir="install")
    wrong_cd2 = configuration(cd1, name="wrong-cd2", second=cd1)
    missing_cd2 = configuration(cd1, name="incomplete-cd2", game_dir="install", second=incomplete_cd2)
    protected = cd2 / "capture"
    protected.mkdir()
    media = [path for path in work.rglob("*") if path.is_file()]

    def identities():
        return {str(path.relative_to(work)): hashlib.sha256(path.read_bytes()).hexdigest() for path in media}

    before = identities()
    report = {"exe": fact(app), "media_sha256": before, "processes": [], "checkpoints": [], "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1", SDL_PREFERRED_LOCALES="zh_CN",
               SDL_LOGGING="audio=debug", FDPSSDL_SAVE_PATH=str(work / "FDE.SAV"))
    font = setup_glyphs()

    def launch(name, cfg=config, directory=install, *, default=False, clip=None, expected_exit=0, environment=env):
        mode = [] if default else ["--intro", str(directory)]
        if clip is not None:
            mode = ["--cd-fmv", *clip]
        command = [str(app), "--config", str(cfg), *mode]
        return running(command, work, environment, work / (name + ".log"), driver, report["processes"],
                       expected_exit=expected_exit)

    def expect_video(controls, name, expected, *, startup=False):
        actual = controls.wait(expected, startup=startup, timeout=7)
        assert actual.tobytes() == expected.tobytes(), name
        target = work / (name + ".bmp")
        copyfile(work / f"window-{controls.process.pid}-current.bmp", target)
        with Image.open(target) as shot:
            assert shot.size == (640, 400), (name, shot.size)
            assert shot.convert("RGB").tobytes() == expected.resize(shot.size, Image.Resampling.NEAREST).tobytes(), name
        report["checkpoints"].append({"frame": fact(target), "size": [640, 400]})

    def reject(name, message, *, cfg=config, directory=install, clip=None, expected_exit=1, environment=env):
        with launch(name, cfg, directory, clip=clip, expected_exit=expected_exit, environment=environment) as process:
            assert process.wait(timeout=5) == expected_exit
        assert message in (work / (name + ".log")).read_text(encoding="utf-8"), name

    def expect_source(name, expected):
        report.setdefault("opening_audio_sources", {})[name] = check_fmv_audio_source(work / (name + ".log"), expected)

    try:
        reject("missing-install", "FACE.CEL", directory=work / "uninstalled")
        reject("wrong-disc", "disc number does not match", cfg=wrong_config)
        reject("missing-audio", "cannot read AFM/WAV pair", cfg=incomplete_config)
        reject("malformed-explicit", "invalid AFM", cfg=bad_optical)
        reject("capture-protected", "app PCM invalid/new output directory",
               environment=dict(env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(protected)))
        reject("bad-cd-number", "--cd-fmv", clip=("3", "END"), expected_exit=2)
        reject("bad-clip-name", "--cd-fmv", clip=("2", "../END"), expected_exit=2)
        reject("wrong-cd2", "disc number does not match", cfg=wrong_cd2, clip=("2", "END"))
        reject("missing-cd2-pair", "cannot read AFM/WAV pair", cfg=missing_cd2, clip=("2", "END"))
        reject("cd2-capture-protected", "app PCM invalid/new output directory", cfg=default_optical, clip=("2", "END"),
               environment=dict(env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(protected)))
        assert not list(protected.iterdir())

        with launch("malformed-default", bad_optical, default=True) as process:
            expect_desktop(driver, process, work / "malformed-menu.bmp", font, report["checkpoints"],
                           (478, 126, "10/10 必需文件"), (350, 230, "无法播放过场"))
            Capture(driver, process, work, startup_skip=False).key("ESC")
            assert process.wait(timeout=5) == 0
        assert "FDPS FMV audio source " not in (work / "malformed-default.log").read_text(encoding="utf-8")

        with launch("natural", default_optical, default=True) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect_video(controls, "logo-retained", logo_last, startup=True)
            expect_video(controls, "natural-first", frames[0], startup=True)
            expect_video(controls, "natural-second", frames[1])
            expect_video(controls, "natural-last", frames[2])
            expect_video(controls, "natural-title", title_frames[0], startup=True)
            for key, name, row in (("UP", "wrap-up", 3), ("DOWN", "wrap-down", 0),
                                   ("DOWN", "load", 1), ("ENTER", "disabled-load", 1),
                                   ("DOWN", "continue", 2), ("SPACE", "disabled-continue", 2),
                                   ("ESC", "ignored-escape", 2), ("DOWN", "exit", 3)):
                controls.key(key, fast=True)
                expect_video(controls, name, title_frames[row])
            controls.key("ENTER")
            assert process.wait(timeout=5) == 0
        expect_source("natural", audio)

        with launch("skip", default_optical, default=True) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect_video(controls, "skip-first", frames[0], startup=True)
            controls.key("ENTER")
            expect_video(controls, "skip-title", title_frames[0], startup=True)
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0
        expect_source("skip", audio)

        with launch("window-close", default_optical, default=True) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect_video(controls, "close-first", frames[0], startup=True)
            driver_call(driver, "close", process)
            assert process.wait(timeout=5) == 0

        with launch("cd1-fd2", clip=("1", "FD2")) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect_video(controls, "fd2-first", fd2_frames[0], startup=True)
            expect_video(controls, "fd2-last", fd2_frames[2])
            assert process.wait(timeout=5) == 0

        with launch("cd2-ending", cfg=default_optical, clip=("2", "end")) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect_video(controls, "end-first", end_frames[0], startup=True)
            controls.key("ESC")
            assert process.wait(timeout=5) == 0

        assert identities() == before
        assert not list(work.rglob("FDE.SAV"))
        report["passed"] = True
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
