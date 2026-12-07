"""Exercise standalone AFM/WAV playback on the owned SDL window."""
from array import array
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
from shutil import copyfile
import struct
import sys
import tempfile
import time
import wave

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
from fd2_app_mix_capture import AppMixCapture, fact
from run_original_comparison import Capture, running

SIZE = 320, 200
FPS, STEP_SECONDS, WAVE_RATE = 15, 2, 11025
LEVELS = (160, 104, 192)


def make_fixture(video, audio, *, step_seconds=STEP_SECONDS, palette_order=(0, 1, 2)):
    pixels = bytes(y // 25 * 8 + x // 40 for y in range(SIZE[1]) for x in range(SIZE[0]))
    header = bytearray(0xad)
    name = b"AFM - Animation File Manager Version 1.00"
    header[:len(name)] = name
    step = FPS * step_seconds
    struct.pack_into("<4H", header, 0xa5, 3 * step, *SIZE, len(pixels))
    expected = []
    with video.open("xb") as out:
        out.write(header)
        for index, channel in enumerate(palette_order):
            palette = bytearray([4] * 768)
            palette[channel:64 * 3:3] = bytes(range(64))
            commands = b"\x01" + palette + (b"\x05" + pixels if index == 0 else b"")
            out.write(struct.pack("<HHI", len(commands), 2 if index == 0 else 1, FPS))
            out.write(commands)
            out.write(struct.pack("<HHI", 0, 0, FPS) * (step - 1))
            image = Image.frombytes("P", SIZE, pixels)
            image.putpalette(bytes((color << 2) | (color >> 4) for color in palette))
            expected.append(image.convert("RGB"))
    with wave.open(str(audio), "wb") as wav:
        wav.setparams((1, 1, WAVE_RATE, 0, "NONE", "not compressed"))
        wav.writeframes(b"".join(bytes([level]) * (WAVE_RATE * step_seconds) for level in LEVELS))
    return expected


def wait_finished(process, sent, expected="AFM / WAV - Finished, Esc to close"):
    user = ctypes.WinDLL("user32")
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    hwnd = int(sent["hwnd"], 16)
    deadline = time.monotonic() + STEP_SECONDS + 3
    text = ctypes.create_unicode_buffer(128)
    while time.monotonic() < deadline:
        pid = wintypes.DWORD()
        assert process.poll() is None and user.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        assert pid.value == process.pid
        user.GetWindowTextW(hwnd, text, len(text))
        if text.value == expected:
            return text.value
        time.sleep(.075)
    raise AssertionError(f"expected finished window, got {text.value!r}")


def check_pcm(path):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (2, 2, 48000)
        stereo = array("h", wav.readframes(wav.getnframes()))
    left = stereo[0::2]
    assert left == stereo[1::2]
    first = next(i for i, sample in enumerate(left) if sample)
    assert first >= 256 and not any(left[-256:])
    step = 48000 * STEP_SECONDS
    measured = []
    for i, level in enumerate(LEVELS):
        middle = first + i * step + step // 2
        block = left[middle:middle+256]
        assert len(block) == 256 and all(sample == (level - 128) * 256 for sample in block)
        measured.append(block[0])
    return {"frames": len(left), "onset_sample": first, "segment_levels_s16": measured}


def run(app, driver, artifacts):
    original = (Path(__file__).resolve().parents[3] / "original_game").resolve()
    if artifacts.is_relative_to(original):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="fmv-", dir=artifacts))
    media = work / "media"
    media.mkdir()
    video, audio = media / "片段.vid", media / "伴奏.wav"
    frames = make_fixture(video, audio)
    before = {item.name: hashlib.sha256(item.read_bytes()).hexdigest() for item in (video, audio)}
    report = {"exe": fact(app), "media_sha256": before, "processes": [], "checkpoints": [], "passed": False}
    env = {k: v for k, v in os.environ.items() if not k.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1")
    command = [str(app), "--fmv", str(video), str(audio)]

    def expect(controls, name, expected, *, startup=False):
        controls.wait(expected, startup=startup, timeout=8)
        target = work / (name + ".bmp")
        copyfile(work / f"window-{controls.process.pid}-current.bmp", target)
        with Image.open(target) as shot:
            assert shot.size == (640, 400)
        report["checkpoints"].append({"frame": fact(target), "size": [640, 400]})

    try:
        mix_dir = work / "pcm"
        mix_dir.mkdir()
        capture_env = dict(env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(mix_dir), FDPSSDL_APP_PCM_CAPTURE_MAX_MS="20000")
        with running(command, work, capture_env, work / "natural.log", driver, report["processes"]) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect(controls, "ready", frames[0], startup=True)
            mix = AppMixCapture(mix_dir, process.pid, 20000)
            mix.start(process)
            controls.key("ENTER")
            expect(controls, "green", frames[1])
            expect(controls, "blue", frames[2])
            report["end_title"] = wait_finished(process, controls.trace[0]["delivery"])
            expect(controls, "end", frames[2])
            report["capture"] = mix.finish(process)
            report["pcm"] = check_pcm(mix.wav)
            controls.key("ESC")
            assert process.wait(timeout=5) == 0

        with running(command, work, env, work / "skip.log", driver, report["processes"]) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect(controls, "skip-ready", frames[0], startup=True)
            controls.key("ENTER")
            expect(controls, "skip-playing", frames[1])
            controls.key("ESC")
            assert process.wait(timeout=5) == 0

        protected = media / "protected-capture"
        protected.mkdir()
        rejected = dict(env, FDPSSDL_APP_PCM_CAPTURE_DIR=str(protected))
        with running(command, work, rejected, work / "protected.log", driver,
                     report["processes"], expected_exit=1) as process:
            assert process.wait(timeout=5) == 1
        assert not list(protected.iterdir())
        assert "app PCM invalid/new output directory" in (work / "protected.log").read_text(encoding="utf-8")
        assert {item.name: hashlib.sha256(item.read_bytes()).hexdigest() for item in (video, audio)} == before
        report["passed"] = True
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
