"""逐帧复核片头单次跳过和标题静止段。WGC 观测时差不当作游戏的内部等待值。"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
from pathlib import Path
import sys

from fd2_opening_evidence import ORIGINAL, check_window_steps, logical_frame, read_capture, sha
from fd2_settlement_audio import check_audio
from fd2_sfx_oracle import read_recording
from verify_fd2_reinforcements import check_series
from verify_fd2_settlement_music import SECONDS, check_window, features, render

sys.path.insert(0, str(ORIGINAL.parent / "tests/platform/windows"))
from fd2_intro_skip_window import ROUTE, START_SAVE, checks, fixture


def verify(folder, kind, game, driver, media):
    report, deliveries, exe = read_capture(folder, kind, game)
    if (not report["collected"] or not report["original_unchanged"] or report["kind"] != kind or
            report["exe_sha256"] != exe or report["driver_sha256"] != sha(driver) or
            report["pre_start_save"] != START_SAVE or report["measured_save_sha256"] != START_SAVE):
        raise ValueError("不同候选、输入档或采集未完成")
    native = kind == "original"
    points = check_window_steps(report, deliveries, ROUTE, native_audio_after="title" if native else None)
    pulse = deliveries[0]["delivery"]
    if ([e["key"] for e in deliveries] != (["ESC", "HOST_W", "HOST_W"] if native else ["ESC"]) or
            not pulse["qpc_valid"] or pulse["qpc_frequency"] <= 0 or
            next(e for e in report["inputs"] if "key" in e)["requested_hold_ms"] != 100):
        raise ValueError("需要单次 100 ms ESC 和真实 QPC")
    qpc = pulse["qpc_frequency"]
    duration = (pulse["up_qpc"]-pulse["down_qpc"]) * 1000 / qpc
    if not 90 <= duration < 150:
        raise ValueError("按键持续时间不符")
    frames = check_series(folder, "intro", report, points[0]["pid"], pulse["hwnd"])
    _, logo, title, lookup = media
    gates = checks(logo, title, lookup)
    previous, times, measured = -1, {}, {}
    for i, pt in enumerate(points):
        name = pt["name"]
        if 1 <= i <= 4:
            row = pt["series_frame"]
            data = frames[row["index"]]
            if (row["index"] <= previous or pt["raw_sha256"] != data["sha256"] or
                    any(row[k] != data[k] for k in ("sha256", "path", "hwnd", "pid", "wgc_timestamp_100ns",
                                                     "arrival_tick_ms", "arrival_qpc"))):
                raise ValueError("连续 WGC 次序或文件不符")
            previous = row["index"]
            times[name] = round(row["wgc_timestamp_100ns"] / 10000 - pulse["down_qpc"] * 1000 / qpc, 3)
            raw = Path(row["path"])
        else:
            raw = folder / (name + ".bmp")
        frame, size = logical_frame(raw)
        detail = gates[name](frame)
        if (pt["raw_size"] != size or pt["raw_sha256"] != sha(raw) or not detail or
                any(pt[k] != v for k, v in detail.items()) or
                sha256(frame.tobytes()).hexdigest() != pt["rgb_sha256"] or
                logical_frame(folder / (name+".png"))[0].tobytes() != frame.tobytes()):
            raise ValueError(f"检查点已变或不在预期位置 {name}")
        measured[name] = dict(rgb=pt["rgb_sha256"], size=size, **detail)
    if (not times["flash"] < times["skip"] <= 0 < times["red"] < times["title"] or
            times["skip"] < -150 or points[2]["series_frame"]["arrival_qpc"] >= pulse["down_qpc"]):
        raise ValueError("按键时间不在滚动位置附近")
    if measured["title"]["rgb"] != measured["still"]["rgb"]:
        raise ValueError("录音期间标题有变化")
    # 逐帧另列非整数放大和不可识别过渡，不能插值补帧。
    samples, partial, other, interior = [], [], [], []
    for row in frames:
        index = row["index"]
        try:
            frame, size = logical_frame(Path(row["path"]))
        except AssertionError as error:
            if "non-uniform integer scaling" not in str(error):
                raise
            partial.append(index)
            continue
        digest = sha256(frame.tobytes())
        position = lookup.get(digest.digest())
        if position:
            y, palette = position
            if (samples and samples[-1]["y"] < y) or y <= 450 or index >= points[3]["series_frame"]["index"]:
                raise ValueError("滚动倒序或越过首个插图")
            samples.append(dict(index=index, y=y, palette=palette))
        else:
            other.append(index)
        if points[3]["series_frame"]["index"] < index < points[4]["series_frame"]["index"]:
            if frame.getcolors(1) is None:
                interior.append((index, digest.hexdigest()))
    wav = check_audio(folder, report, "title", points)
    if report["audio"]["stop"] - report["audio"]["ready"] < 6:
        raise ValueError("录音时长不足")
    return dict(directory=str(folder), report=sha(folder / "report.json"), exe=exe, driver=sha(driver),
                checkpoints=measured, esc_ms=round(duration, 3), wgc_ms_after_esc=times, frames=len(frames),
                scroll=samples, nonuniform=partial, outside_scroll=other, title_transition=interior, wav=wav)


def compare(left, right):
    from difflib import SequenceMatcher
    same = [name for name, _ in ROUTE if left["checkpoints"][name]["rgb"] == right["checkpoints"][name]["rgb"]]
    if len(same) != len(ROUTE):
        raise ValueError(f"仅以下整帧一致 {same}")
    a, b = ([digest for _, digest in row["title_transition"]] for row in (left, right))
    blocks = SequenceMatcher(None, a, b, autojunk=False).get_matching_blocks()
    return dict(same=same, transition_in_order=sum(x.size for x in blocks),
                transition_lengths=[len(a), len(b)], exact_timing=False)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("original", "sdl", "driver", "game", "probe"):
        parser.add_argument("--" + arg, required=True, type=lambda x: Path(x).resolve(strict=True))
    args = parser.parse_args()
    files = [args.driver, args.game, args.probe, ORIGINAL / "FDOTHER.DAT", ORIGINAL / "SAMPLE.AD", ORIGINAL / "FDMUS.DAT"]
    before = {str(p): sha(p) for p in files}
    media = fixture()
    result = {side: verify(getattr(args, side), side, args.game, args.driver, media) for side in ("original", "sdl")}
    result["comparison"] = compare(result["original"], result["sdl"])
    with ThreadPoolExecutor(max_workers=3) as workers:
        rendered = list(workers.map(lambda t: render(args.probe, t), range(1, 20)))
    bank = {i: row[1] for i, row in enumerate(rendered, 1) if row is not None}
    passed = True
    for side in ("original", "sdl"):
        session = result[side]
        _, samples = read_recording(Path(session["wav"]["path"]))
        window = check_window(bank, features(samples), "title", 0.5, 5, 18)
        passed &= window["ranked_first"]
        session["music"] = window
    if any(sha(p) != before[str(p)] for p in files):
        raise ValueError("输入有变")
    result.update(inputs=before, seconds=SECONDS, renders={i: rendered[i-1][0] for i in bank},
                  all_ranked_first=passed, device_output=False, original_music_pointer=False)
    print(json.dumps(result, indent=2, allow_nan=False))
    return int(not passed)


if __name__ == "__main__":
    raise SystemExit(main())
