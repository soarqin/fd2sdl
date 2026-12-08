"""Window capture, input and startup checks for FDPS original-game tests."""
from contextlib import contextmanager
import json
from pathlib import Path
import sys
import time

from PIL import Image

from launcher_windows_test import ROOT, check_glyphs
from fd2_app_mix_capture import fact
from run_original_battle_animation import OwnedHelper, wait_ready
from run_original_comparison import driver_call

sys.path.insert(0, str(ROOT / "tests/fdps"))


def expect_desktop(driver, process, target, font, checkpoints, *labels, timeout=6):
    deadline = time.monotonic() + timeout
    while True:
        try:
            driver_call(driver, "capture", process, (target, 840, 532))
            with Image.open(target) as shot:
                assert shot.size == (840, 532), shot.size
                for x, y, label in labels:
                    check_glyphs(font, shot, x, y, label)
                checkpoints.append({"frame": fact(target), "size": list(shot.size), "labels": labels})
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


@contextmanager
def capture_series(controls, name, record, *, size, interval_ms=16, max_ms=8000, frame_limit=600):
    series = controls.artifacts / (name + "-series")
    helper = OwnedHelper(controls.driver,
                         [controls.driver, "capture-series", controls.process.pid, series, max_ms, interval_ms, frame_limit],
                         controls.artifacts, name + "-capture", record, max_ms=max_ms)
    try:
        child = helper.start()
        ready = wait_ready(series / "ready.json", child, controls.process)
        record["ready"] = ready
        assert ready["pid"] == controls.process.pid and ready["hwnd"]
        assert (ready["client_width"], ready["client_height"]) == size
        yield series
    finally:
        try:
            if series.is_dir():
                (series / "stop").write_text("stop\n", encoding="utf-8")
        finally:
            summary = helper.finish()

    assert summary["ok"] and summary["stop_reason"] == "stop" and summary["backend"] == "WGC-HWND-session", summary
    assert summary["pid"] == ready["pid"] and summary["hwnd"] == ready["hwnd"]
    frames = [json.loads(line) for line in (series / "frames.jsonl").read_text(encoding="utf-8").splitlines()]
    assert len(frames) == summary["frames"] and frames[0]["wgc_timestamp_100ns"] == ready["wgc_timestamp_100ns"]
    timestamps = [frame["wgc_timestamp_100ns"] for frame in frames]
    assert timestamps == sorted(set(timestamps))
    for index, frame in enumerate(frames):
        assert frame["file"] == f"frame{index:05d}.png" and frame["index"] == index
        assert frame["pid"] == ready["pid"] and frame["hwnd"] == ready["hwnd"]
    record["frames"] = frames


def wait_for_wgc_frame(directory, expected, timeout, *, after_ms=0, additional=(), stop=None):
    pixels = {image.tobytes() for image in (expected, *additional)}
    deadline = time.monotonic() + timeout
    # WGC 完成 PNG 写入后才追加索引。
    with (directory / "frames.jsonl").open("rb") as index:
        while time.monotonic() < deadline:
            if stop is not None and stop():
                return None
            offset = index.tell()
            row = index.readline()
            if not row.endswith(b"\n"):
                index.seek(offset)
                time.sleep(.02)
                continue
            frame = json.loads(row)
            if frame["arrival_tick_ms"] < after_ms:
                continue
            with Image.open(directory / frame["file"]) as shot:
                assert shot.size == expected.size, shot.size
                if shot.convert("RGB").tobytes() in pixels:
                    return frame
    return None


def background_click(driver, process, report, x, y):
    receipt = json.loads(driver_call(driver, "click", process, (x, y)))
    assert receipt["pid"] == process.pid and (receipt["x"], receipt["y"]) == (x, y)
    assert all(receipt[key] for key in ("hwnd", "down", "up", "background"))
    report["clicks"].append(receipt)
    return receipt
