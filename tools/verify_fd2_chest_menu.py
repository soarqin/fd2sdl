"""核对第 25 关开箱前后行动菜单的可见时间，分开记录实窗配对与修复后的复查。"""

import argparse
from collections import Counter
import json
from pathlib import Path

from fd2_chest58_evidence import menu_series, visible_commands
from fd2_opening_evidence import ORIGINAL, sha
from fd2_settlement_evidence import checked_image
from fd2_stage_settlement import checked_session
from original_reference import load_json
from run_original_end_turn import round_assets
from verify_fd2_reinforcements import check_series


def scan(pair, kind, commands, game=None):
    side = pair[kind]
    report = checked_session(side, kind)
    proc, = report["processes"]
    if (report["source"] != pair["source"] or side["save_sha256"] != pair["source"]["fixture_sha256"] or
            side["program"] != report["exe_sha256"] or
            (game and (sha(game) != side["program"] or proc["command"] != [str(game), "--no-config"]))):
        raise ValueError("unverified chest candidate or input")
    folder = Path(side["directory"])
    ready = report["continuous_wgc"]["ready"]
    frames = check_series(folder, "chest", report, proc["pid"], ready["hwnd"])
    points = {p["name"]: p for p in report["checkpoints"] if "-wgc-retry-" not in p["name"]}
    menu = points["wait"]["matches"]
    observed = {}
    for key in ("wait", "question", "armed", "result"):
        point = points[key]
        file = folder/(key+".bmp")
        if key in ("armed", "result"):
            index = point["series_frame"]["index"]
            if point["series_frame"]["sha256"] != frames[index]["sha256"]:
                raise ValueError("wrong series frame")
            file = Path(frames[index]["path"])
        observed[key] = visible_commands(checked_image(point, file), commands, menu)
    if observed["wait"][:3] != [0, 1, 2] or observed["question"] or observed["armed"]:
        raise ValueError("wrong action menu before reply")
    first = points["armed"]["series_frame"]["index"]
    last = points["result"]["series_frame"]["index"]
    if not 0 <= first < last < len(frames):
        raise ValueError("invalid reply interval")
    shown, uneven = menu_series(frames, first, commands, menu)
    if kind == "sdl" and uneven:
        raise AssertionError(f"unverified candidate frames {uneven}")
    return dict(report=side["report_sha256"], program=side["program"], visible=observed, armed=first,
                result=last, after_armed=len(frames)-first-1, menu_frames=shown, uneven=uneven,
                opened=side["opened"], fragment=side["fragment"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for field in ("before", "after", "game"):
        parser.add_argument("--"+field, type=lambda s: Path(s).resolve(strict=True), required=True)
    parser.add_argument("--failed", type=Path, help="只查上一轮录像中仍闪回行动菜单的路线")
    args = parser.parse_args()
    commands = round_assets(ORIGINAL)["commands"]
    cases, routes = [], Counter()
    if args.failed:
        report = load_json(args.failed)
        pending = {r["after"]: r for r in report["cases"] if "current" in r and
                   (r["current"]["menu_frames"] or r["current"]["visible"]["result"])}
        if not pending or len(pending) != report["failures"]:
            raise ValueError("no failed cases or incomplete history")
        for path in sorted(args.before.glob("chest-stage25-*/pair.json")):
            digest = sha(path)
            if digest not in pending:
                continue
            record = pending.pop(digest)
            previous = load_json(path)
            new_path = args.after/path.parent.name/"pair.json"
            new = load_json(new_path)
            if (new["original"] != previous["original"] or new["source"] != previous["source"] or
                    previous["sdl"]["report_sha256"] != record["current"]["report"] or
                    previous["original"]["report_sha256"] != record["original"]["report"]):
                raise ValueError("changed reference or previous report")
            current = scan(new, "sdl", commands, args.game)
            if any(current[k] != record["original"][k] for k in ("opened", "fragment")):
                raise ValueError("wrong chest outcome")
            cases.append(dict(before=digest, after=sha(new_path), current=current, case=record["case"],
                              paired=new["frames"]["paired"], different=len(new["frames"]["different"])))
        if pending:
            raise ValueError("failed pairs missing")
        failures = sum(bool(r["current"]["menu_frames"] or r["current"]["visible"]["result"]) for r in cases)
        print(json.dumps(dict(prior=sha(args.failed), retries=len(cases), failures=failures, cases=cases), indent=2))
        return int(bool(failures))
    for path in sorted(args.before.glob("chest-stage25-*/pair.json")):
        pair = load_json(path)
        source = pair["source"]
        case = (source["box"], source["choice"])
        routes[case] += 1
        original = scan(pair, "original", commands)
        old = scan(pair, "sdl", commands)
        if original["menu_frames"] or original["visible"]["result"]:
            raise ValueError("unexpected menu on reference")
        record = dict(case=case, before=sha(path), original=original, old=old)
        if old["visible"]["result"]:
            new_path = args.after/path.parent.name/"pair.json"
            new = load_json(new_path)
            if new["original"] != pair["original"] or new["source"] != source:
                raise ValueError("different reference or fixture")
            record.update(after=sha(new_path), current=scan(new, "sdl", commands, args.game),
                          paired=new["frames"]["paired"], different=len(new["frames"]["different"]))
        expected = dict(take=422, full=480, no=412, cancel=412)[case[1]]
        for side in (original, old, record.get("current", old)):
            if side["fragment"] != expected or side["opened"] != (case[1] == "take"):
                raise ValueError("wrong result")
        cases.append(record)
    required = [(i, "take") for i in range(5)]+[(2, k) for k in ("full", "no", "cancel")]
    if routes != Counter(required):
        raise ValueError("incomplete eight-route inventory")
    retries = [r["current"] for r in cases if "current" in r]
    failures = sum(bool(r["menu_frames"] or r["visible"]["result"]) for r in retries)
    print(json.dumps(dict(scope="Action icons above dialogue only. Raw pixel comparisons remain unchanged.",
                          cases=cases, retries=len(retries), failures=failures), indent=2))
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
