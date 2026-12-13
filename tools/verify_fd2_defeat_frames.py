"""核对 FD2 战败渐亮与相同 WGC 时间戳的额外图像，不补入正式帧序列。"""
import argparse
from hashlib import sha256
import json
from pathlib import Path

from fd2_opening_evidence import ORIGINAL, logical_frame, sha
from original_reference import load_json
from run_original_battle_animation import series_index
from run_original_end_turn import round_assets
from run_original_result import result_templates


def duplicate_rows(samples, frames, summary):
    """只允许在已保存帧和下个不同时间戳之间实际采到的同时间戳样本。"""
    count = summary["duplicate_samples_saved"]
    if type(count) is not int or not 0 <= count <= min(32, summary["duplicate_timestamps_skipped"]):
        raise ValueError("invalid duplicate count")
    if len(samples) != count:
        raise ValueError("missing duplicate data")
    prev = -1
    for n, sample in enumerate(samples):
        index = sample["same_timestamp_as_frame"]
        if (type(index) is not int or not 0 <= index < len(frames) or
                type(sample["index"]) is not int or sample["index"] != n or
                sample["file"] != f"sample{n:05d}.png"):
            raise ValueError("invalid duplicate index or file")
        ref = frames[index]
        for key in ("pid", "hwnd", "wgc_timestamp_100ns", "client_width", "client_height",
                    "content_width", "content_height", "crop_x", "crop_y"):
            if sample[key] != ref[key]:
                raise ValueError(f"changed {key} at duplicate {n}")
        times = [sample[key] for key in ("poll_started_qpc", "poll_finished_qpc", "arrival_qpc",
                                         "copy_finished_qpc", "png_finished_qpc")]
        if (not all(type(t) is int for t in times) or times != sorted(times) or
                times[0] < max(prev, ref["png_finished_qpc"]) or
                (index+1 < len(frames) and times[-1] > frames[index+1]["poll_started_qpc"])):
            raise ValueError("out-of-order duplicate arrival")
        prev = times[-1]
        yield ref, sample


def live_defeat_sample(series, lines, index, predicate):
    """下一张主帧已发布。只试两张主帧之间由同一会话实际采到的完整战败图。"""
    folder = series / "same-time"
    table = folder / "samples.jsonl"
    if index < 1 or not table.is_file():
        return None
    samples = [json.loads(line) for line in table.read_bytes().splitlines(keepends=True)
               if line.endswith(b"\n")]
    if not any(row["same_timestamp_as_frame"] == index - 1 for row in samples):
        return None
    # 核到当前主帧为止。后面的同时间样本等下一张主帧发布后再核。
    prefix = [row for row in samples if row["same_timestamp_as_frame"] < index]
    bounds = dict(duplicate_samples_saved=len(prefix), duplicate_timestamps_skipped=len(prefix))
    frames = [json.loads(line) for line in lines[:index+1]]
    for base, row in duplicate_rows(prefix, frames, bounds):
        if base["index"] != index - 1:
            continue
        path = folder / row["file"]
        if path.resolve(strict=True) != folder.resolve(strict=True) / row["file"]:
            raise ValueError("unexpected sample path")
        frame, size = logical_frame(path)
        if size != [row["client_width"], row["client_height"]]:
            raise ValueError("unexpected sample geometry")
        if predicate(frame):
            return row, path
    return None


def verified_defeat_sample(series, frames, summary, source):
    """收尾时用实际 summary、完整主序列和独立索引重验同时间戳检查点。"""
    folder = series / "same-time"
    table = folder / "samples.jsonl"
    samples = [json.loads(line) for line in table.read_bytes().splitlines()]
    pairs = list(duplicate_rows(samples, frames, summary))
    index = source["index"]
    if type(index) is not int or not 0 <= index < len(pairs):
        raise ValueError("unknown sample")
    base, row = pairs[index]
    path = folder / row["file"]
    if (base["index"] + 1 >= len(frames) or path.resolve(strict=True) != folder.resolve(strict=True) / row["file"] or
            source != dict(row, path=str(path), sha256=sha(path))):
        raise ValueError("unconfirmed defeat sample")
    _, size = logical_frame(path)
    if size != [row["client_width"], row["client_height"]]:
        raise ValueError("changed sample geometry")
    return base["index"], path


def palettes():
    """按 VGA 的 6 位色阶减暗，展开为 SDL 的 8 位通道值。"""
    first, second = result_templates(ORIGINAL, round_assets(ORIGINAL))["defeat"]
    def digest(frame, amount):
        def channel(v):
            c = max(0, (v >> 2) - amount)
            return (c << 2) | (c >> 4)
        expanded = frame.convert("RGB").point([channel(v) for v in range(256)] * 3)
        return sha256(expanded.tobytes()).hexdigest()
    return {digest(first, n): n for n in range(63)}, digest(second, 0)


def diagnose(directory, game, driver, templates):
    report = load_json(directory / "report.json")
    process, = report["processes"]
    pid = process["pid"]
    if (report["kind"] != "sdl" or not report["original_unchanged"] or
            report["source"].get("defeat_slot") is None or
            report["source"]["fixture_sha256"] != report["pre_start_save"] or
            report["exe_sha256"] != sha(game) or report["driver_sha256"] != sha(driver) or
            process["command"] != [str(game), "--no-config"] or process["settings_identity"] != "none" or
            process["exit_code"] or process["forced_cleanup"] or not process["cleaned"] or
            Path(process["log"]) != directory / "game.log" or
            "field battle: defeat" not in (directory / "game.log").read_text(encoding="utf8")):
        raise ValueError("not an owned defeat run with a confirmed fixture")
    series = directory / "finish-series"
    extra = series / "same-time"
    wgc = report["continuous_wgc"]
    summary = wgc["summary"]
    helper = report["series_helper"]
    command = [str(driver), "run-job", "60000", str(driver), "capture-series", str(pid), str(series),
               str(summary["max_ms"]), str(summary["interval_ms"]), str(summary["frame_limit"])]
    if (helper["command"] != command or helper["summary"] != summary or not helper["cleaned"] or
            helper["forced_cleanup"] or helper["exit_code"] != 0 or
            any(helper["job"][key] for key in ("residual", "timed_out", "forced", "worker_exit"))):
        raise ValueError("wrong or incomplete WGC helper")
    if (load_json(series / "summary.json") != summary or load_json(series / "ready.json") != wgc["ready"] or
            load_json(directory / "finish-series.stdout.json") != summary):
        raise ValueError("changed capture metadata")
    frames = series_index(series, summary, wgc["ready"], pid, frame_limit=summary["frame_limit"])
    armed, = [p for p in report["checkpoints"] if p["name"] == "armed"]
    trigger = armed["series_frame"]
    if (wgc["frames"] != frames or armed["pid"] != pid or not 0 <= trigger["index"] < len(frames) or
            trigger["sha256"] != frames[trigger["index"]]["sha256"]):
        raise ValueError("changed series or trigger")
    phases, second = templates
    def classify(folder, row):
        path = folder / row["file"]
        if path.resolve(strict=True) != path or not path.is_relative_to(directory):
            raise ValueError("unexpected PNG path")
        frame, size = logical_frame(path)
        if size != [row["client_width"], row["client_height"]]:
            raise ValueError("changed geometry")
        digest = sha256(frame.tobytes()).hexdigest()
        return dict(index=row["index"], file=row["file"], sha256=sha(path),
                    rgb_sha256=digest, subtract=phases.get(digest), game_over=digest == second)

    table = extra / "samples.jsonl"
    samples = [json.loads(line) for line in table.read_text(encoding="utf8").splitlines()]
    paired = []
    for ref, sample in duplicate_rows(samples, frames, summary):
        base, actual = classify(series, ref), classify(extra, sample)
        paired.append(dict(timestamp=ref["wgc_timestamp_100ns"], frame=base, sample=actual,
                           changed=base["rgb_sha256"] != actual["rgb_sha256"]))
    return dict(directory=str(directory), report=sha(directory / "report.json"),
                game=report["exe_sha256"], driver=report["driver_sha256"], log=sha(directory / "game.log"),
                table=sha(table), collected=report["collected"], error=report.get("error"),
                checkpoints=[p["name"] for p in report["checkpoints"]], diagnostics=paired,
                duplicate_timestamps=summary["duplicate_timestamps_skipped"],
                additional_full_brightness=[row["sample"]["index"] for row in paired
                                            if row["changed"] and row["sample"]["subtract"] == 0])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True, type=Path)
    parser.add_argument("--driver", required=True, type=Path)
    parser.add_argument("runs", nargs="+", type=Path)
    args = parser.parse_args()
    game, driver = (p.resolve(strict=True) for p in (args.game, args.driver))
    templates = palettes()
    results = [diagnose(d.resolve(strict=True), game, driver, templates) for d in args.runs]
    print(json.dumps(results, ensure_ascii=True, indent=2))


if __name__ == "__main__":
    main()
