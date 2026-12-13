"""从 Linux 解包程序连续两次读回首战，校验 X11 输入、存档和 SDL 磁盘音频。"""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

import numpy as np
from PIL import ImageGrab

root = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(root / "tests/platform"))
from field_play_scenarios import cleanup_process, wait_log
from fd2_opening_evidence import save_steps, sha
from fd2_platform_save import validate_save_chain
from run_original_comparison import compare, hashes, normalize, title_templates


def xdo(*args, check=True):
    return subprocess.run(["xdotool", *map(str, args)], capture_output=True, text=True,
                          timeout=4, check=check).stdout.strip()


def owned(process, wid):
    if (process.poll() is not None or xdo("getwindowpid", wid) != str(process.pid)
            or not xdo("getwindowname", wid).startswith("FD2-SDL")):
        raise RuntimeError("lost the test window")


def key(process, wid, name):
    owned(process, wid)
    xdo("windowfocus", "--sync", wid)
    if xdo("getwindowfocus") != wid:
        raise RuntimeError("wrong input target")
    xdo("key", "--window", wid, "--delay", 90, name)


def frame(process, wid):
    owned(process, wid)
    fields = dict(line.split("=", 1) for line in xdo("getwindowgeometry", "--shell", wid).splitlines())
    x, y, w, h = (int(fields[k]) for k in ("X", "Y", "WIDTH", "HEIGHT"))
    return ImageGrab.grab((x, y, x+w, y+h), xdisplay=os.environ["DISPLAY"]).convert("RGB")


def reach_title(process, template, work):
    deadline = time.monotonic() + 45
    next_skip = time.monotonic() + 1
    while process.poll() is None and time.monotonic() < deadline:
        for wid in xdo("search", "--onlyvisible", "--pid", process.pid, "--name", "^FD2-SDL",
                       check=False).splitlines():
            try:
                image = frame(process, wid)
            except subprocess.CalledProcessError:
                if wid in xdo("search", "--pid", process.pid, check=False).splitlines():
                    raise
                continue
            if image.size != (960, 600):
                continue
            if compare(template, normalize(image))["ok"]:
                image.save(work / "title.png")
                return wid
            if time.monotonic() >= next_skip:
                key(process, wid, "Escape")
                next_skip = time.monotonic() + 2
        time.sleep(.15)
    raise RuntimeError("no three-option FD2 title")


def disk_audio(log, pcm):
    fmt = re.search(r"format=(F32LE|S16LE) channels=(\d+) freq=(\d+)", log)
    if not fmt or str(pcm) not in log:
        raise AssertionError("missing SDL disk device or unexpected PCM format")
    dtype = "<f4" if fmt[1] == "F32LE" else "<i2"
    samples = np.fromfile(pcm, dtype=dtype).astype(np.float32)
    if dtype == "<i2":
        samples /= 32768
    channels, rate = int(fmt[2]), int(fmt[3])
    if channels != 2 or rate != 48000 or len(samples) % channels or len(samples) < rate * channels:
        raise AssertionError("short or malformed stereo output")
    if not np.isfinite(samples).all() or not np.all(np.any(samples.reshape(-1, 2) != 0, axis=0)):
        raise AssertionError("invalid or silent channel")
    return dict(sha256=sha(pcm), format=fmt[1], channels=channels, rate=rate,
                frames=len(samples)//channels, peak=float(np.max(np.abs(samples))))


def launch(game, source, template, save, chain, attempt, work, record):
    work.mkdir()
    log, pcm = work / "game.log", work / "audio.pcm"
    env = {k: v for k, v in os.environ.items() if not k.startswith(("FD2SDL_", "SDL_AUDIO", "SDL_VIDEO"))}
    env.update(SDL_VIDEO_DRIVER="x11", SDL_AUDIO_DRIVER="disk", SDL_AUDIO_DISK_OUTPUT_FILE=str(pcm),
               FD2SDL_CONFIG="none", FD2SDL_SAVE_PATH=str(save))
    before = chain[attempt-1]
    stamp = save.stat().st_mtime_ns
    if sha(save) != before["sha256"]:
        raise AssertionError("unexpected input save")
    with log.open("wb") as stream:
        process = subprocess.Popen([game, "--no-config"], cwd=source, env=env, stdout=stream,
                                   stderr=subprocess.STDOUT, start_new_session=True)
        wid = None
        try:
            wid = reach_title(process, template, work)
            record.update(pid=process.pid, window=wid, input_sha256=before["sha256"])
            key(process, wid, "Up")
            time.sleep(.35)
            key(process, wid, "Return")
            text = wait_log(process, log, "field input ready: stage=0 turn=1 phase=2", timeout=45)
            x = before["cursor"][0]
            if ("config=none gameplay=default" not in text or
                    f"camera=(0,13), cursor=({x},14), turn=1, phase=2" not in text):
                raise AssertionError("wrong configuration or field position")
            frame(process, wid).save(work / "restored.png")
            for label, command in save_steps():
                if save.stat().st_mtime_ns != stamp or sha(save) != before["sha256"]:
                    raise AssertionError("the active save was rewritten before confirmation")
                key(process, wid, {"LEFT": "Left", "ENTER": "Return", "UP": "Up"}[command])
                time.sleep(.4)
                frame(process, wid).save(work / (label + ".png"))
            deadline = time.monotonic() + 6
            while time.monotonic() < deadline and save.stat().st_mtime_ns == stamp:
                if process.poll() is not None:
                    raise AssertionError(f"game exited before writing FD2.SAV (rc={process.returncode})")
                time.sleep(.1)
            record["output_sha256"] = sha(save)
            if record["output_sha256"] != chain[attempt]["sha256"]:
                raise AssertionError("wrong FD2.SAV after confirmation")
        finally:
            def close(_):
                if wid is None:
                    process.terminate()
                else:
                    key(process, wid, "Pause")
            record["cleanup"] = cleanup_process(process, close)
    if not record["cleanup"]["ok"] or process.returncode or sha(save) != record["output_sha256"]:
        raise AssertionError("unexpected exit, forced cleanup or save changed during shutdown")
    record["audio"] = disk_audio(log.read_text(encoding="utf8", errors="replace"), pcm)
    record["frames"] = {p.name: sha(p) for p in sorted(work.glob("*.png"))}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("game", type=Path)
    parser.add_argument("source", type=Path, help="directory containing original_game")
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("saves", type=Path, nargs=3)
    args = parser.parse_args()
    if (not re.fullmatch(r":\d+", os.getenv("DISPLAY", "")) or
            not Path(os.getenv("XAUTHORITY", "")).parent.name.startswith("xvfb-run.")):
        parser.error("requires a private xvfb-run display")
    game, source = (p.resolve(strict=True) for p in (args.game, args.source))
    original = (source / "original_game").resolve(strict=True)
    parent = args.artifacts.resolve()
    if any(parent.is_relative_to(p) for p in (original, (root / "original_game").resolve(),
                                               (root / "build/test-artifacts/dosbox-reference").resolve())):
        parser.error("use a separate output directory")
    chain = validate_save_chain(*args.saves)
    template = title_templates(original / "FDOTHER.DAT")[3][0]
    parent.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="active-", dir=parent))
    print(work, flush=True)
    save = work / "FD2.SAV"
    save.write_bytes(args.saves[0].read_bytes())
    report = dict(game_sha256=sha(game), references=chain, resources=hashes(original), attempts=[], passed=False)
    try:
        for attempt in (1, 2):
            record = {}
            report["attempts"].append(record)
            launch(game, source, template, save, chain, attempt, work / str(attempt), record)
        if hashes(original) != report["resources"] or validate_save_chain(*args.saves) != chain:
            raise AssertionError("game data or reference changed")
        report["passed"] = True
    finally:
        (work / "active-save.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf8")


if __name__ == "__main__":
    main()
