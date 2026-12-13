"""Window capture, input and startup checks for FDPS original-game tests."""
from contextlib import contextmanager
import ctypes
from hashlib import sha256
import json
import re
from pathlib import Path
from statistics import median
import sys
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from run_original_battle_animation import OwnedHelper, wait_ready
from run_original_comparison import driver_call

sys.path.insert(0, str(ROOT / "tests/fdps"))


def check_music_source(log, name, expected_disc, expected_track, expected_path):
    events = re.findall(r"FDPS CD (stopped|source CD[12]/[0-9]{2} [^\r\n]+)", log.read_text(encoding="utf-8"))
    assert events and events[-1] != "stopped", (name, "no active CD playback", events)
    playing = re.fullmatch(r"source CD([12])/([0-9]{2}) (.+)", events[-1])
    assert playing
    disc, track, path = playing.groups()
    assert (int(disc), int(track)) == (expected_disc, expected_track), (name, events)
    actual_path = Path(path).resolve(strict=True)
    assert actual_path == expected_path.resolve(strict=True), (name, path, expected_path)
    return {"name": name, "disc": int(disc), "physical_track": int(track), "path": str(actual_path)}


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
    body_failed = False
    try:
        child = helper.start()
        ready = wait_ready(series / "ready.json", child, controls.process)
        record["ready"] = ready
        assert ready["pid"] == controls.process.pid and ready["hwnd"]
        assert (ready["client_width"], ready["client_height"]) == size
        yield series
    except BaseException:
        body_failed = True
        raise
    finally:
        try:
            if series.is_dir():
                (series / "stop").write_text("stop\n", encoding="utf-8")
        finally:
            try:
                summary = helper.finish()
            except Exception as exc:
                if body_failed:
                    record["cleanup_error"] = repr(exc)
                else:
                    raise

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


def reference_entries(root, paths):
    sums = {name: digest for digest, name in
            (line.split("  ", 1) for line in (root / "SHA256SUMS").read_text(encoding="utf-8").splitlines())}
    entries = []
    for path in paths:
        assert path.resolve(strict=True).is_relative_to(root), path
        entries.append((path, {"size": path.stat().st_size, "sha256": sums[path.relative_to(root).as_posix()]}))
    return entries


def recorded_dialogue_phases(directory, case, *, program_sha, fixture_sha, pages, names):
    receipt = directory / "report.json"
    native = json.loads(receipt.read_bytes())
    assert native["passed"] and native["case"] == case
    for key in ("fixture", "saved"):
        assert (native[key]["sha256"] if native[key] else None) == fixture_sha
    assert any(Path(row["path"]).name.upper() == "FDPS.EXE" and row["sha256"] == program_sha for row in native["sources"])
    assert [row["page"] for row in native["responses"] if isinstance(row, dict)] == list(pages)
    assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in native["captures"].values())
    phases = native["states"]
    assert set(phases) == set(names) and all(len(group) > 1 for group in phases.values())
    paths = [directory / filename for group in phases.values() for filename in group.values()]
    return phases, reference_entries(directory, [receipt, *paths])


def wait_for_strike_palette(folder, reference, samples, input_trace, *, next_color=False):
    # 第 2 关首领的对白沿用攻击时的地形调色。以右上方宝石对齐按键时刻，验收仍比较全部像素。
    box = (504, 78, 526, 92)
    def gem(path):
        with Image.open(path) as frame:
            assert frame.size == (640, 400)
            return frame.convert("RGB").crop(box).tobytes()

    phases = [gem(reference / sample["frame"]) for sample in samples]
    down = samples[-1]["down_tick_ms"]
    assert all(sample["down_tick_ms"] == down for sample in samples)
    first = len(phases) - 1
    while first and phases[first - 1] == phases[-1]:
        first -= 1
    assert first > 0 and 0 < down - samples[-1]["arrival_tick_ms"] <= 150
    delay = down - samples[first]["arrival_tick_ms"]
    ticks = ctypes.windll.kernel32.GetTickCount64
    ticks.restype = ctypes.c_ulonglong
    clock_offset = ticks() - round(time.monotonic() * 1000)
    posted = [entry["delivery"]["down_tick_ms"] - round(entry["time"] * 1000) - clock_offset
              for entry in input_trace[-8:] if "delivery" in entry]
    assert posted, "No delivered keys in recent input trace"
    dispatch_ms = max(0, median(posted))
    deadline = time.monotonic() + 7
    previous = None
    reached = False
    with (folder / "frames.jsonl").open("rb") as index:
        index.seek(0, 2)
        while time.monotonic() < deadline:
            offset = index.tell()
            line = index.readline()
            if not line.endswith(b"\n"):
                index.seek(offset)
                time.sleep(.004)
                continue
            row = json.loads(line)
            color = gem(folder / row["file"])
            changed = previous is not None and previous != color
            if changed and (reached if next_color else color == phases[-1]):
                # WGC 完成 PNG 和 HWND 按键投递都需要时间，按采集进程记下的系统时钟算剩余等待。
                remaining = row["arrival_tick_ms"] + delay - dispatch_ms - ticks()
                if remaining > 0:
                    time.sleep(remaining / 1000)
                return {"candidate": row["file"], "reference": samples[first]["frame"],
                        "phase_arrival_ms": row["arrival_tick_ms"], "reference_delay_ms": delay,
                        "dispatch_ms": dispatch_ms, "next_color": next_color}
            if changed and color == phases[-1]:
                reached = True
            previous = color
    raise AssertionError(("Last strike never reached the recorded terrain palette", folder))


def match_recorded_frame(directory, after_ms, references, recording, size=(640, 400), *, finished=False):
    deadline = time.monotonic() + 9
    with (directory / "frames.jsonl").open("rb") as index:
        while time.monotonic() < deadline:
            offset = index.tell()
            line = index.readline()
            if not line.endswith(b"\n"):
                if finished:
                    return None
                index.seek(offset)
                time.sleep(.02)
                continue
            frame = json.loads(line)
            if frame["arrival_tick_ms"] < after_ms:
                continue
            with Image.open(directory / frame["file"]) as candidate:
                assert candidate.size == size
                pixels = candidate.convert("RGB").tobytes()
            digest = sha256(pixels).hexdigest()
            if digest in references:
                native = references[digest]
                with Image.open(recording / native) as original:
                    assert original.size == size and original.convert("RGB").tobytes() == pixels
                return {"candidate": frame["file"], "native": native, "rgb_sha256": digest}
    raise AssertionError(("No complete DOSBox-X frame matched", directory, after_ms))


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
