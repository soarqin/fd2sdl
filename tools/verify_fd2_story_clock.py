"""连续 WGC 的对白响应时间。对照独立翻页输入和原始采集，单列首个完整样本的到达时刻。"""
import argparse
from pathlib import Path
import json
from statistics import median

from PIL import Image

from fd2_opening_evidence import sha
from fd2_settlement_evidence import checked_capture, checked_image
from fd2_stage_settlement import StageVictory
from run_original_comparison import normalize
from verify_fd2_reinforcements import check_series


def response_window(frames, before, index, down, match):
    """实采帧夹住的是宿主观察窗口。逐帧复核，残缺的整数色块不作完整页面。"""
    if not 0 <= before < index < len(frames) or frames[before]["arrival_tick_ms"] > down:
        raise ValueError("WGC not ready before input")
    previous = down
    partial = 0
    for i in range(before+1, index+1):
        row = frames[i]
        tick = row["arrival_tick_ms"]
        if tick < frames[i-1]["arrival_tick_ms"]:
            raise ValueError("decreasing frame arrival")
        if tick <= down:
            continue
        state = match(row)
        if state is None:
            partial += 1
        elif state:
            if i != index:
                raise ValueError("earlier complete sample was skipped")
            return dict(previous_ms=previous-down, arrival_ms=tick-down, partial=partial, index=i,
                        timestamp_100ns=row["wgc_timestamp_100ns"])
        else:
            previous = tick
    raise ValueError("no complete response after delivery")


def observed(row, oracle, name):
    with Image.open(row["path"]) as image:
        logical = normalize(image)
        if logical.resize(image.size, Image.Resampling.NEAREST).tobytes() != image.convert("RGB").tobytes():
            return None
    return bool(oracle.match(name, logical))


def bind(row, frames):
    source = row["series_frame"]
    index = source["index"]
    if not 0 <= index < len(frames) or any(frames[index][k] != source[k] for k in
            ("pid", "hwnd", "path", "sha256", "wgc_timestamp_100ns", "arrival_tick_ms")):
        raise ValueError("unrelated WGC checkpoint")
    return index


def inspect(directory, kind, args, oracle):
    folder = directory.resolve(strict=True)
    steps = list(oracle.steps())
    last = f"story-{args.pages[-1]:02d}"
    steps = steps[:[name for name, _ in steps].index(last)+1]
    report, points, hwnd = checked_capture(folder, kind, args.game, steps, oracle.input_digest, None)
    if (report["source"] != oracle.identity or report["driver_sha256"] != sha(args.driver)
            or report["timed_pages"] != args.pages or kind == "original" and report["exe_sha256"] != sha(args.dosbox)):
        raise ValueError("wrong program, route, or measurement scope")
    pid = report["processes"][0]["pid"]
    sequence = check_series(folder, "finish", report, pid, hwnd)
    for point in points:
        name = point["name"]
        if name in ("armed", "story-00"):
            raw = Path(sequence[bind(point, sequence)]["path"])
        elif "series_frame" in point:
            raw = Path(point["series_frame"]["path"])
            if not raw.resolve(strict=True).is_relative_to(folder):
                raise ValueError("foreign frame")
        else:
            raw = folder/(name+".bmp")
        match = oracle.match(name, checked_image(point, raw))
        if not match or any(point[k] != v for k, v in match.items()):
            raise ValueError("unverified response at "+name)
    story = [p for p in points if p["name"].startswith("story-")]
    events = [e for e in report["inputs"] if "key" in e]
    replies, count = {}, 0
    for block in report["timed_series"]:
        first, last = block["first"], block["last"]
        if first not in args.pages or last not in args.pages or last < first:
            raise ValueError("extra dialogue block")
        frames = check_series(folder, f"timing-{first:02d}", block, pid, hwnd)
        count += len(frames)
        anchor, = block["anchor"]
        index = bind(anchor, frames)
        prior = story[first-1]["name"]
        if not observed(frames[index], oracle, prior):
            raise ValueError("wrong page at WGC ready")
        for page in range(first, last+1):
            point = story[page]
            event, = [e for e in events if story[page-1]["time"] <= e["time"] < point["time"]]
            down = event["delivery"]["down_tick_ms"]
            if event["key"] != "ENTER" or not event["time"] >= anchor["time"] or page in replies:
                raise ValueError("unverified page advance")
            current = bind(point, frames)
            replies[page] = response_window(frames, index, current, down,
                                             lambda row: observed(row, oracle, point["name"]))
            replies[page].update(name=point["name"], fragment=point["fragment"],
                                 recognized_ms=round(1000*point["time"])-down)
            index = current
    if set(args.pages)-replies.keys() or set(replies) != {
            i for i, p in enumerate(story) if i and "series_frame" in p}:
        raise ValueError("incomplete timing evidence")
    return dict(report=sha(folder/"report.json"), program=report["exe_sha256"],
                frames=count, measured=replies)


def compare(left, right, targets):
    rows = []
    for n in targets:
        a, b = left["measured"][n], right["measured"][n]
        if (a["name"], a["fragment"]) != (b["name"], b["fragment"]):
            raise ValueError("different dialogue")
        rows.append(dict(page=n, delta_ms=b["arrival_ms"]-a["arrival_ms"],
                         range_ms=[b["previous_ms"]-a["arrival_ms"], b["arrival_ms"]-a["previous_ms"]]))
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for flag in ("game", "driver", "dosbox", "source", "original", "sdl"):
        parser.add_argument("--"+flag, required=True, type=Path)
    parser.add_argument("--archive-case", required=True)
    parser.add_argument("--reinforcement", type=Path)
    parser.add_argument("--time-pages", type=int, required=True, nargs="+", dest="pages")
    args = parser.parse_args()
    oracle = StageVictory(args.source, args.archive_case, reinforcement=args.reinforcement)
    if args.pages != sorted(set(args.pages)) or args.pages[0] < 1 or args.pages[-1] >= len(oracle.pages):
        parser.error("expected increasing target page numbers")
    a, b = (inspect(getattr(args, k), k, args, oracle) for k in ("original", "sdl"))
    rows = compare(a, b, args.pages)
    print(json.dumps(dict(case=args.archive_case, input=oracle.input_digest, original=a, sdl=b, targets=rows,
                          median_ms=median(abs(r["delta_ms"]) for r in rows),
                          scope="Key down to first complete sampled page at WGC arrival. No display clock claim."),
                     indent=2))


if __name__ == "__main__":
    main()
