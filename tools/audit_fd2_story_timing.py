"""从配对回执核对相邻对白页的送键、响应次序和用时。不能从轮询完成时间推断游戏帧率。"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re
from statistics import median

from fd2_opening_evidence import sha
from fd2_stage_settlement import checked_session
from original_reference import load_json


PAGE = re.compile(r"story-(\d+)$")
RETRY = re.compile(r"story-(\d+)-wgc-retry-(\d+)$")
FIELDS = ("name", "stage", "fragment", "token_offset", "reason", "speaker_control",
          "speaker_argument", "portrait_id", "known_text_pixels")


def measure(report):
    """从 Windows 消息实际发出至首次确认整页，包括按键保持、释放及采集等待。"""
    process, = report["processes"]
    pid = process["pid"]
    points = []
    retries = Counter()
    for event in report["checkpoints"]:
        name = event.get("name", "")
        if not name.startswith("story-"):
            continue
        retry = RETRY.fullmatch(name)
        if retry:
            index, number = map(int, retry.groups())
            if index != len(points) or number != retries[index]+1 or not event.get("error"):
                raise ValueError(f"unexpected WGC retry {name}")
            retries[index] += 1
            continue
        page = PAGE.fullmatch(name)
        if (not page or int(page[1]) != len(points) or event["pid"] != pid or
                not event.get("raw_sha256") or not event["text"]["ok"] or event["text"]["bad_pixels"]):
            raise ValueError(f"unverified dialogue {name}")
        points.append(event)
    if not points or retries[len(points)]:
        raise ValueError("no complete dialogue sequence")
    rows = []
    for index, (before, after) in enumerate(zip(points, points[1:]), 1):
        start, stop = (round(p["time"]*1000) for p in (before, after))
        keys = [k for k in report["inputs"] if k.get("key") and
                start <= k["delivery"]["down_tick_ms"] < stop]
        if len(keys) != 1 or keys[0]["key"] != "ENTER":
            raise ValueError("expected one advance key for "+after["name"])
        key, = keys
        d = key["delivery"]
        if (not d["ok"] or d["backend"] != "PostMessageW HWND" or d["kind"] != "key" or
                not d["key_down_sent"] or not d["key_up_sent"] or not d["foreground_guard_ok"] or
                not d["noactivate_verified"] or not key["pid"] == d["pid"] == pid or
                not d["down_tick_ms"] <= d["up_tick_ms"] <= stop):
            raise ValueError("unconfirmed key delivery")
        rows.append(dict(down=d["down_tick_ms"], up=d["up_tick_ms"], recognized=stop,
                         elapsed=stop-d["down_tick_ms"], retries=retries[index],
                         release_wait=key["post_release_settle_ms"]))
    return [[p.get(k) for k in FIELDS] for p in points], rows


def same_reference(pair, old):
    """早期结局的配对摘要没有人物卡解码。原版 report.json 及其余字段仍须完全相同。"""
    if pair["source"] != old["source"]:
        return False
    now, before = pair["original"], old["original"]
    if pair["source"].get("terminal") and "cards" not in before and "cards" in now:
        if set(now["cards"]) != {"credits-first", "credits-last"}:
            return False
        now = {k: v for k, v in now.items() if k != "cards"}
    return now == before


def compare(current, previous, candidate):
    pair, old = load_json(current), load_json(previous)
    if not same_reference(pair, old):
        raise ValueError("unrelated original sessions")
    if not pair["same_result"] or not old["same_result"]:
        raise ValueError("different result")
    recordings = {"original": pair["original"], "current": pair["sdl"], "prior": old["sdl"]}
    sessions = {k: checked_session(v, "original" if k == "original" else "sdl")
                for k, v in recordings.items()}
    if (sessions["current"]["exe_sha256"] != candidate or
            len({v["report_sha256"] for v in recordings.values()}) != 3 or
            any(v["source"] != pair["source"] for v in sessions.values()) or
            len({v["pre_start_save"] for v in sessions.values()}) != 1 or
            any(sessions[k]["processes"][0]["settings_identity"] != "none" for k in ("current", "prior"))):
        raise ValueError("unverified candidate or inputs")
    results = {k: measure(s) for k, s in sessions.items()}
    pages, original = results["original"]
    if any(a != pages for a, _ in results.values()):
        raise ValueError("different page attribution")
    samples = []
    for i, base in enumerate(original):
        row = {k: values[i] for k, (_, values) in results.items()}
        if len({v["release_wait"] for v in row.values()}) != 1:
            raise ValueError("different release delay")
        samples.append(dict(page=pages[i+1][0], delta=row["current"]["elapsed"]-base["elapsed"],
                            prior_delta=row["prior"]["elapsed"]-base["elapsed"], times=row))
    return dict(route=current.parent.name, pair=sha(current), previous=sha(previous),
                inputs={k: v["report_sha256"] for k, v in recordings.items()},
                programs={k: v["exe_sha256"] for k, v in sessions.items()}, pages=pages, samples=samples)


def summarize(routes):
    if len({r["inputs"]["original"] for r in routes}) != len(routes):
        raise ValueError("duplicate settlement")
    samples = [a for route in routes for a in route["samples"]]
    if not samples:
        raise ValueError("no adjacent dialogue pages")
    long = [r for r in samples if abs(r["delta"]) > 500]
    return dict(routes=len(routes), intervals=len(samples), signed_ms=median(r["delta"] for r in samples),
                absolute_ms=median(abs(r["delta"]) for r in samples), above_500=len(long),
                same_direction_above_500=sum(abs(r["prior_delta"]) > 500 and r["delta"]*r["prior_delta"] > 0
                                             for r in long),
                retries={k: sum(r["times"][k]["retries"] for r in samples) for k in ("original","current","prior")})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--candidate", type=Path, required=True)
    parser.add_argument("--archive", type=Path, required=True, help="含 fd2-stages-*/settle-*/pair.json 的本机批次根目录")
    parser.add_argument("pairs", nargs="+", type=Path)
    args = parser.parse_args()
    previous = {}
    for path in args.archive.glob("fd2-stages-*/settle-*/pair.json"):
        key = load_json(path)["original"]["report_sha256"]
        if key in previous:
            raise ValueError("more than one archived pair for "+key)
        previous[key] = path
    candidate = sha(args.candidate)
    routes = [compare(p, previous[load_json(p)["original"]["report_sha256"]], candidate) for p in args.pairs]
    print(json.dumps(dict(summary=summarize(routes), fields=FIELDS, routes=routes,
                          scope="Key down to recognition. 500 ms is a diagnostic filter only."), indent=2))


if __name__ == "__main__":
    main()
