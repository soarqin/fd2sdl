"""用已核对的连续对白回执定位镜头与头像出现的时间，不将采样次数当成重绘次数。"""
import argparse
from hashlib import sha256
import json
from pathlib import Path

from analyze_fd2_opening_frames import Field, rgb
from fd2_opening_evidence import ORIGINAL, logical_frame, sha
from fd2_stage_settlement import StageVictory
from original_reference import load_json
from verify_fd2_story_clock import bind


def milestones(samples):
    """同一头像已在起点时不能用它断定新页开始。往返运动只取最后一段抵达。"""
    if len(samples) < 2 or samples[0][0] > 0 or samples[-1][0] <= 0:
        raise ValueError("unbounded samples")
    start, end = samples[0][1], samples[-1][1]
    trace = []
    for ms, camera, _ in samples:
        if camera is not None and (not trace or camera != trace[-1][1]):
            trace.append((ms, camera))
    moved = start is not None and end is not None and len(trace) > 1
    at = trace[-1][0] if moved else None
    face = None
    if not samples[0][2] and samples[-1][2]:
        face = next((ms for ms, _, found in samples if found and ms > 0), None)
    return dict(start=start, end=end, sampled_cameras=trace, final_view_ms=at,
                portrait_ms=face, complete_ms=samples[-1][0],
                after_portrait_ms=samples[-1][0]-face if face is not None else None)


def common_frames(left, right):
    """同一幅动画画面可持续多个帧号。只比较能唯一反查帧号的首次采样。"""
    def unique(rows):
        result = {}
        previous = -1
        for row in rows:
            first, last = row["indices"]
            if first > last or last < previous or row["ms"] <= 0:
                raise ValueError("disordered animation")
            previous = max(previous, first)
            if first == last:
                result.setdefault(first, row["ms"])
        return result

    a, b = unique(left), unique(right)
    return [dict(frame=i, original_ms=a[i], sdl_ms=b[i], delta_ms=b[i]-a[i])
            for i in sorted(a.keys() & b.keys())]


def observe(folder, receipt, oracle, page, field, kind, animation):
    path = folder/"report.json"
    if sha(path) != receipt["report"]:
        raise ValueError("changed capture")
    report = load_json(path)
    if report["source"] != oracle.identity or report["kind"] != kind:
        raise ValueError("wrong fixture or platform")
    block, = [b for b in report["timed_series"] if b["first"] <= page <= b["last"]]
    frames = block["continuous_wgc"]["frames"]
    first = block["anchor"][0] if page == block["first"] else None
    points = {p["name"]: p for p in report["checkpoints"]}
    previous, current = (points[f"story-{k:02d}"] for k in (page-1, page))
    lo, hi = bind(first or previous, frames), bind(current, frames)
    event, = [e for e in report["inputs"] if "key" in e and previous["time"] <= e["time"] < current["time"]]
    down = event["delivery"]["down_tick_ms"]
    spec = oracle.pages[page]
    x, y = spec["portrait_position"]
    portraits = {rgb(p).tobytes() for p in spec["portraits"]}
    samples = []
    movie = []
    for i in range(lo, hi+1):
        row = frames[i]
        raw = Path(row["path"]).resolve(strict=True)
        if not raw.is_relative_to(folder) or sha(raw) != row["sha256"]:
            raise ValueError("unrelated WGC sample")
        try:
            frame, _ = logical_frame(raw)
        except AssertionError:
            if i in (lo, hi):
                raise
            continue
        ms = row["arrival_tick_ms"]-down
        samples.append((ms, field.camera(frame), frame.crop((x, y, x+80, y+80)).tobytes() in portraits))
        if animation and ms > 0:
            indices = animation.get(sha256(frame.tobytes()).hexdigest())
            if indices:
                movie.append(dict(sample=i, ms=ms, indices=[indices[0], indices[-1]]))
    data = milestones(samples)
    if animation:
        data["movie"] = movie
    verified = receipt["measured"][str(page)]
    if (hi != verified["index"] or data["complete_ms"] != verified["arrival_ms"]
            or verified["fragment"] != spec["fragment"] or event["key"] != "ENTER"):
        raise ValueError("different timing interval")
    return dict(data, frame_range=[lo, hi], partial=hi-lo+1-len(samples))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for item in ("source", "clock", "original", "sdl"):
        parser.add_argument("--"+item, type=Path, required=True)
    parser.add_argument("--reinforcement", type=Path)
    parser.add_argument("--ani0", type=Path, help="verify_fd2_scene_waits --ani0-probe 生成的记录")
    args = parser.parse_args()
    clock = load_json(args.clock)
    oracle = StageVictory(args.source, clock["case"], reinforcement=args.reinforcement)
    if clock["input"] != oracle.input_digest:
        raise ValueError("different input save")
    field = Field(ORIGINAL, oracle.assets, oracle.route.stage)
    animation = {}
    if args.ani0:
        record = load_json(args.ani0)
        if (record["original"] != sha(ORIGINAL/"FD2.EXE") or record["archive"] != sha(ORIGINAL/"ANI.DAT")
                or len(record["frames"]) != 96 or oracle.route.stage != 20):
            raise ValueError("different source for ANI 0")
        for i, item in enumerate(record["frames"]):
            if item["index"] != i or item["wait_ms"] != 15:
                raise ValueError("unexpected animation timing")
            animation.setdefault(item["rgb"], []).append(i)
        if any(v != list(range(v[0], v[-1]+1)) for v in animation.values()):
            raise ValueError("non-contiguous animation identities")
    rows = []
    for target in clock["targets"]:
        page = target["page"]
        sides = {kind: observe(getattr(args, kind).resolve(strict=True), clock[kind], oracle, page, field, kind, animation)
                 for kind in ("original", "sdl")}
        delta = {key: sides["sdl"][key]-sides["original"][key]
                 for key in ("final_view_ms", "portrait_ms", "after_portrait_ms", "complete_ms")
                 if all(s[key] is not None for s in sides.values())}
        if delta["complete_ms"] != target["delta_ms"]:
            raise ValueError("different total")
        row = dict(page=page, delta=delta, **sides)
        if animation:
            if (oracle.pages[page-1]["fragment"], oracle.pages[page]["fragment"]) != (9, 10):
                raise ValueError("wrong interval for ANI 0")
            row["ani0"] = sha(args.ani0)
            row["shared"] = common_frames(sides["original"]["movie"], sides["sdl"]["movie"])
            if len(row["shared"]) < 2:
                raise ValueError("too few shared animation frames to compare intervals")
        rows.append(row)
    print(json.dumps(dict(case=clock["case"], clock=sha(args.clock), targets=rows), indent=2))


if __name__ == "__main__":
    main()
