"""核对历次入场与胜负对白诊断的证据链。保留差异原值，不改写配对结论。"""

import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

from audit_fd2_checkpoints import checked_session, sha
from original_reference import load_json


def apply_report(report, digest, index, history, seen):
    if report["fixups"] != 7959 or not report["cases"]:
        raise ValueError("unverified image or empty report")
    for case in report["cases"]:
        key = case["pair"]
        expected = index[key]
        previous = history[key]
        earlier = report.get("prior", [])
        if (report["game"] != expected["game"] or case["case"] != expected["case"] or
                case.get("entry", False) != expected["entry"] or case["pages"] != expected["pages"] or
                len(earlier) != len(previous) or set(earlier) != set(previous) or digest in previous):
            raise ValueError("wrong candidate, route, page count or prior chain")
        rows = case["rows"]
        remaining = {name for name in expected["raw"]
                     if (key, name) not in seen or seen[key, name]["remaining"]}
        if (not rows or len(rows) != len(remaining) or {r["name"] for r in rows} != remaining or
                case.get("previously_reconstructed", 0) != len(expected["raw"])-len(remaining) or
                case["different"] != len(rows) or sum(r["raw"] for r in rows) != case["raw"] or
                sum(r["remaining"] for r in rows) != case["remaining"] or
                sum(not r["remaining"] for r in rows) != case["reconstructed"]):
            raise ValueError("duplicate, skipped or inconsistent page")
        for row in rows:
            name = row["name"]
            if ((row["raw"], row["stage"], row["fragment"]) != expected["raw"][name] or
                    row["remaining"] < 0 or bool(row["remaining"]) != bool(row["bbox"]) or
                    not row["remaining"] and "camera" not in row and not row["overlays"]):
                raise ValueError("changed raw difference, identity or missing reconstruction")
            seen[key, name] = row
        previous.append(digest)


def summarize(pairs, reports):
    index, seen, records = {}, {}, {}
    history = defaultdict(list)
    total, games = Counter(), Counter()
    for path in pairs:
        key = sha(path)
        if key in records:
            raise ValueError("duplicate pair")
        pair = load_json(path)
        frames = pair["frames"]
        if frames["original_only"] or frames["sdl_only"]:
            raise ValueError("unpaired checkpoints")
        session = checked_session(pair["sdl"], "sdl")
        checked_session(pair["original"], "original")
        game = session["exe_sha256"]
        games[game] += 1
        records[key] = dict(path=str(path), game=game)
        total.update(pairs=1, frames=frames["paired"], different=len(frames["different"]))
        diff = [r for r in frames["different"] if r["name"].startswith(("story-", "entry-wait-"))]
        if not diff:
            continue
        prefixes = {"entry-wait-" if r["name"].startswith("entry-wait-") else "story-" for r in diff}
        if len(prefixes) != 1:
            raise ValueError("mixed story and entry-wait prefixes in one pair")
        prefix = next(iter(prefixes))
        entry = prefix == "entry-wait-"
        pts = [p for p in session["checkpoints"] if p["name"].startswith(prefix) and "-wgc-retry-" not in p["name"]]
        lookup = {p["name"]: p for p in pts}
        raw = {r["name"]: (r["pixels"], lookup[r["name"]]["stage"], lookup[r["name"]]["fragment"]) for r in diff}
        if len(raw) != len(diff) or len(lookup) != len(pts) or not pair["same_result"]:
            raise ValueError("duplicate comparison or unconfirmed result")
        index[key] = dict(case=pair["source"]["case"], game=game, entry=entry, pages=len(pts), raw=raw)

    sources, images = {}, set()
    for path in reports:
        report, digest = load_json(path), sha(path)
        images.add(report["image"])
        apply_report(report, digest, index, history, seen)
        sources[digest] = str(path)
    if len(images) != 1 or history.keys() != index.keys():
        raise ValueError("different images or missing routes")
    sections = {}
    for name in ("story", "entry"):
        keys = {k for k, v in index.items() if v["entry"] == (name == "entry")}
        rows = [(k, r) for (k, _), r in seen.items() if k in keys]
        sections[name] = dict(routes=len(keys), pages=sum(index[k]["pages"] for k in keys),
                              different=len(rows), raw=sum(r["raw"] for _, r in rows),
                              remaining=sum(r["remaining"] for _, r in rows),
                              unresolved=[(k, r["name"]) for k, r in rows if r["remaining"]],
                              overlay_only=[(k, r["name"], r["raw"]) for k, r in rows
                                            if not r["remaining"] and "camera" not in r])
    total["other_differences"] = total["different"]-len(seen)
    return dict(scope="Resource diagnostics only. Original mismatches and timing checks remain independent.",
                total=total, sections=sections, games=games, image=next(iter(images)),
                pairs=records, reports=sources, history=history)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=Path, required=True)
    parser.add_argument("reports", type=Path, nargs="+", help="按复核先后列出原报告和增量报告")
    args = parser.parse_args()
    result = summarize(sorted(args.runs.glob("fd2-stages-*/**/pair.json")), args.reports)
    print(json.dumps(result, indent=2))
    return int(any(section["remaining"] for section in result["sections"].values()))


if __name__ == "__main__":
    raise SystemExit(main())
