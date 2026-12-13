"""以实窗检查点划定音乐录音片段，用实际播放后端给出曲目候选，不比较音色或响度。"""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import subprocess

import numpy as np
from scipy import signal

from fd2_opening_evidence import ORIGINAL, sha
from fd2_settlement_audio import EXCERPTS, check_audio
from fd2_sfx_oracle import read_recording
from fd2_stage_settlement import checked_session
from original_reference import load_json
from verify_fd2_stage_music import requests


# 检查点、相对偏移、长度、目标曲目。只分析画面附近的固定窗口，不能按得分移动它们。
# 酒店内部由 field_hotel_menu_execute @0x29300 请求 13；片尾经 0x31c49 请求 4 和 18。
WINDOWS = {
    "hotel": (("restored", 0.4, 3.2, 19), ("town", -0.4, 0.8, 10), ("greeting", 0.2, 2.2, 13)),
    "credits": (("credits-first", 0.5, 8.0, 4), ("caption-00", 0.2, 6.0, 18)),
}
TRACKS = (1, 3, 4, 6, 8, *range(10, 20))
SECONDS = 36


def features(samples):
    """每 20 ms 取一个 160 ms 窗，去掉直流和绝对增益，用主要频率随时间的变化辨认曲目。"""
    data = signal.resample_poly(samples, 1, 6)
    matrix = np.lib.stride_tricks.sliding_window_view(data, 1280)[::160]
    spectrum = np.abs(np.fft.rfft(matrix * np.hanning(1280), axis=1)[:, 7:477])
    peak = np.maximum(spectrum.max(axis=1, keepdims=True), 1e-12)
    result = np.sqrt(np.maximum(0, spectrum / peak - 0.04))
    scaled = result / np.maximum(np.linalg.norm(result, axis=1, keepdims=True), 1e-12)
    return scaled.astype(np.float32)


def render(probe, track):
    process = subprocess.run([probe, str(track), str(SECONDS)], capture_output=True,
                             cwd=ORIGINAL.parent, timeout=90)
    if track not in TRACKS and process.returncode == 3 and not process.stdout:
        return None
    if (track not in TRACKS or process.returncode or len(process.stdout) != SECONDS * 48000 * 8):
        raise ValueError(f"曲目 {track} 离线渲染失败")
    samples = np.frombuffer(process.stdout, dtype=np.float32).reshape(-1, 2).astype(np.float64).mean(axis=1)
    if not np.all(np.isfinite(samples)) or not np.any(samples):
        raise ValueError("无效曲目输出")
    return hashlib.sha256(process.stdout).hexdigest(), features(samples)


def rank(bank, frames, first, length):
    start = round(first * 50)
    count = round(length * 50)
    if start < 0 or count < 1 or start + count > len(frames):
        raise ValueError("录音不包含完整窗口")
    clip = frames[start:start + count]
    matches = []
    for track, reference in bank.items():
        if count > len(reference) or clip.shape[1] != reference.shape[1]:
            raise ValueError("曲目候选太短或频带数不符")
        score = signal.correlate(reference, clip, mode="valid", method="fft").ravel() / count
        index = int(np.argmax(score))
        matches.append(dict(track=track, score=float(score[index]), offset=index / 50))
    return sorted(matches, key=lambda match: -match["score"])


def check_window(bank, frames, point, first, length, expected):
    matches = rank(bank, frames, first, length)
    return dict(point=point, first=round(first * 50) / 50, seconds=length, expected=expected,
                matches=matches, ranked_first=matches[0]["track"] == expected and
                matches[0]["score"] > max(0, matches[1]["score"]))


def expected_requests(name):
    stage, primary = (18, 19) if name == "hotel" else (26, 4)
    items = [(stage, -1, "continue-stop"), (stage, primary, "continue"), (stage, -1, "victory")]
    if name == "hotel":
        items.append((19, 10, "town"))
    else:
        items.extend((26, n, "source") for n in (4, -1, 18))
    return items


def inspect(path, game, bank):
    pair = load_json(path)
    name = pair["excerpt"]
    if (not pair["same_result"] or pair["source"]["case"] != EXCERPTS[name][0] or
            pair["frames"]["original_only"] or pair["frames"]["sdl_only"] or
            pair["original"]["save_sha256"] != pair["sdl"]["save_sha256"] or
            (name == "credits" and pair["original"]["save_sha256"] != pair["source"]["fixture_sha256"])):
        raise ValueError("非同一结算结果")
    result = dict(name=name, pair=sha(path), fixture=pair["source"]["fixture_sha256"])
    for side in ("original", "sdl"):
        evidence = pair[side]
        directory = Path(evidence["directory"]).resolve(strict=True)
        session = checked_session(evidence, side)
        if (session["source"] != pair["source"] or evidence["result"] != name + "_audio" or
                session["pre_start_save"] != result["fixture"] or
                session["measured_save_sha256"] != evidence["save_sha256"]):
            raise ValueError("采集来源不同")
        if side == "sdl":
            job, = session["processes"]
            log = directory / "game.log"
            if (directory != path.parent or game != Path(job["command"][0]) or
                    job["command"][1:] != ["--no-config"] or job["settings_identity"] != "none" or
                    session["exe_sha256"] != sha(game) or Path(job["log"]) != log):
                raise ValueError("错误候选或配置")
            result["requests"] = requests(log.read_text(encoding="utf-8-sig"))
            result["log"] = sha(log)
            if result["requests"] != expected_requests(name):
                raise ValueError("实际音乐请求顺序不符")
        points = [x for x in session["checkpoints"] if x["kind"] != "wgc_transient"]
        if check_audio(directory, session, name, points) != evidence["wav"]:
            raise ValueError("配对录音与实际录音不符")
        wav, samples = read_recording(Path(evidence["wav"]["path"]))
        frames = features(samples)
        time = {p["name"]: p["time"] - session["audio"]["before"] for p in points}
        checks = []
        for point, offset, length, track in WINDOWS[name]:
            first = time[point] + offset
            checks.append(check_window(bank, frames, point, first, length, track))
        result[side] = dict(wav=wav, windows=checks)
    return result


def church_recordings(report_path, game, bank):
    """0x2a43e 和 0x2aa00 分别请求 17 和 16，恢复服务菜单前回到 11。"""
    from fd2_church_evidence import CASES
    cases = load_json(report_path)["cases"]
    if [c["name"] for c in cases] != list(CASES):
        raise ValueError("教会回执不完整")
    results = []
    for case in cases[1:]:  # 不足一元在扣款前返回，不启动服务录音。
        name = case["name"]
        track = 17 if name == "p3-revive" else 16
        result = dict(name=name, source_report=sha(report_path), fixture=case["original"]["fixture"])
        for side in ("original", "sdl"):
            owner = case[side]
            path = Path(owner["directory"]) / "report.json"
            receipt = load_json(path)
            wav_path = Path(owner["wav"]["path"])
            if (sha(path) != owner["report"] or receipt["scenario"] != name or not receipt["ok"] or
                    receipt["kind"] != side or receipt["pre_start_save"] != result["fixture"] or
                    receipt["audio_capture"]["wav"] != owner["wav"] or sha(wav_path) != owner["wav"]["sha256"] or
                    not receipt["ready_wait_closed_series_bound"] or not receipt["collection_completed"] or
                    receipt["music"]["sha256"] != sha(ORIGINAL / "FDMUS.DAT") or
                    side == "sdl" and receipt["exe_sha256"] != sha(game)):
                raise ValueError("教会录音来源不同")
            wav, samples = read_recording(wav_path)
            if wav["sample_rate"] != 48000 or wav["channels"] != 2 or wav["sha256"] != owner["wav"]["sha256"]:
                raise ValueError("教会录音采样率、声道数或摘要不同")
            frames = features(samples)
            # 以录音启停为界，不在片段中寻找最高得分的切点。
            checks = []
            for point, first, length, expected in (("action", 0.7, 1.6, track),
                    ("return", len(samples) / 48000 - 1.45, 1.0, 11)):
                checks.append(check_window(bank, frames, point, first, length, expected))
            result[side] = dict(wav=wav, windows=checks)
        results.append(result)
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--game", required=True, type=Path)
    parser.add_argument("--church-report", type=Path)
    parser.add_argument("pairs", type=Path, nargs="*")
    args = parser.parse_args()
    if not args.pairs and not args.church_report:
        parser.error("provide paired recordings or --church-report")
    probe, game = (x.resolve(strict=True) for x in (args.probe, args.game))
    files = [game, probe, ORIGINAL / "SAMPLE.AD", ORIGINAL / "FDMUS.DAT"]
    before = {str(p): sha(p) for p in files}
    with ThreadPoolExecutor(max_workers=3) as workers:
        rendered = list(workers.map(lambda t: render(probe, t), range(1, 20)))
    bank = {i: row[1] for i, row in enumerate(rendered, 1) if row is not None}
    results = [inspect(p.resolve(strict=True), game, bank) for p in args.pairs]
    if args.church_report:
        results.extend(church_recordings(args.church_report, game, bank))
    if len({r["name"] for r in results}) != len(results) or any(sha(p) != before[str(p)] for p in files):
        raise ValueError("重复的录音或资源有变")
    passed = all(w["ranked_first"] for r in results for key in ("original", "sdl") for w in r[key]["windows"])
    print(json.dumps(dict(inputs=before, seconds=SECONDS, renders={i: rendered[i-1][0] for i in bank},
                          results=results, all_ranked_first=passed, scope="track candidates from fixed windows",
                          clock_alignment=False, original_music_pointer=False, device_output=False),
                     indent=2, allow_nan=False))
    return int(not passed)


if __name__ == "__main__":
    raise SystemExit(main())
