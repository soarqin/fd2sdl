"""核对城镇、酒店与出阵页的画面差异，复用逐关报告中已有的出阵形态证据。"""

import argparse
from functools import lru_cache
import json
from pathlib import Path

from PIL import ImageChops

from analyze_fd2_story_frames import checked_frame, differing, overlay_pair
from fd2_opening_evidence import ORIGINAL, sha
from fd2_save_checks import decode_save
from fd2_stage_settlement import checked_session, paired_result, selection_phases
from fd2_transition_oracle import (ROSTER_SIZE, SLOT_BASE, direct_save_notice, notice_resources,
                                   resources, town_images)
from original_reference import load_json


@lru_cache(maxsize=32)
def assets(stage):
    return resources(ORIGINAL, stage)


def ui_group(name):
    if name == "town" or name.startswith(("town-initial-", "town-deploy-")):
        return "town"
    if name in ("greeting", "picker", "reopened", "saved", "deploy-final-yes", "direct-save"):
        return "portrait"
    if name.startswith("entry-select-"):
        return "selection"
    return None


def compare_ui(pair, sessions, raw, state):
    name = raw["name"]
    images, points = [], []
    for kind, session in sessions.items():
        point, = [p for p in session["checkpoints"] if p["name"] == name]
        file = Path(pair[kind]["directory"])/(name+".bmp")
        images.append(checked_frame(point, file))
        points.append(point)
    if (differing(*images) != raw["pixels"] or
            list(ImageChops.difference(*images).getbbox()) != raw["bbox"]):
        raise ValueError("raw comparison changed")
    bundle = assets(state["stage"])
    if ui_group(name) == "town":
        option = int(name.split("-")[-1]) if name != "town" else 0
        if any(p["kind"] != "town_selector" or p["selected"] != option for p in points):
            raise ValueError("wrong town or command")
        pos, variants = (4, 4), town_images(ORIGINAL, bundle, state, option)
    else:
        if name == "direct-save":
            notice = direct_save_notice(ORIGINAL, bundle)
        elif name == "deploy-final-yes":
            notice = notice_resources(ORIGINAL, bundle, 513, portrait=75, origin=(95, 119))
        else:
            notice = notice_resources(ORIGINAL, bundle, 585)
        pos, variants = notice["portrait_position"], notice["portraits"]
    match = overlay_pair(*images, pos, variants)
    predicted = images[0].copy()
    phases = []
    if match:
        layer, phases = match
        if ui_group(name) == "town" and any(p["marker_phase"] not in ids for p, ids in zip(points, phases)):
            raise ValueError("recorded phase not found in town")
        predicted.paste(layer, pos)
    return dict(name=name, group=ui_group(name), pixels=raw["pixels"], phases=phases,
                remaining=differing(predicted, images[1]))


def compare_pair(path, compare, existing, prior):
    pair = load_json(path)
    selected = [r for r in pair["frames"]["different"] if ui_group(r["name"])]
    if not selected:
        return None
    sides = {k: checked_session(pair[k], k) for k in ("original", "sdl")}
    if (sha(path) != compare["comparison"] or not pair["same_result"] or
            compare["candidate"] != sides["sdl"]["exe_sha256"] or
            compare["original"] != sides["original"]["exe_sha256"] or
            sides["original"]["source"] != sides["sdl"]["source"]):
        raise ValueError("wrong candidate or source")
    source = sides["original"]["source"] if compare["phase"] == "entry" else pair["original"]
    hotel = Path(source["directory"])/"hotel.SAV"
    if sha(hotel) != source["save_sha256"] or (compare["phase"] == "entry" and
            any(s["pre_start_save"] != source["save_sha256"] for s in sides.values())):
        raise ValueError("unconfirmed hotel state")
    state = dict(source["slot"], roster=decode_save(hotel)[SLOT_BASE:SLOT_BASE+ROSTER_SIZE])
    rows = []
    if any(ui_group(r["name"]) == "selection" for r in selected):
        evidence = selection_phases(path) if existing is None else existing
        requested = {r["name"]: r["pixels"] for r in selected if ui_group(r["name"]) == "selection"}
        if ({r["name"]: r["pixels"] for r in evidence if r["pixels"]} != requested or
                len(evidence) != len({r["name"] for r in evidence})):
            raise ValueError("unverified selection coverage")
        rows.extend(dict(group="selection", prior=prior if existing is not None else None, **r)
                    for r in evidence if r["pixels"])
    rows.extend(compare_ui(pair, sides, r, state) for r in selected if ui_group(r["name"]) != "selection")
    return dict(pair=sha(path), case=compare["case"], phase=compare["phase"], stage=state["stage"],
                candidate=compare["candidate"], rows=rows)


def summarize(runs, story):
    summary = load_json(story)
    index = {}
    for filename in sorted(runs.glob("fd2-stages-*/handoffs.json")):
        handoffs = load_json(filename)
        for item in handoffs["results"]:
            prior = handoffs.get("selection", {}).get(item["case"]) if item["phase"] == "entry" else None
            if item["comparison"] in index:
                raise ValueError("duplicate handoff")
            index[item["comparison"]] = item, prior, sha(filename)
    cases = []
    for key, record in summary["pairs"].items():
        path = Path(record["path"])
        if sha(path) != key:
            raise ValueError("changed pair")
        if key not in index:
            if not any(ui_group(r["name"]) for r in load_json(path)["frames"]["different"]):
                continue
            # 部分胜利档的下游入场失败，不能使用其他名册的交接报告。
            item = paired_result(path)
            if item["phase"] != "settle":
                raise ValueError("missing deployment in handoff records")
            index[key] = item, None, None
        result = compare_pair(path, *index[key])
        if result:
            cases.append(result)
    rows = [r for case in cases for r in case["rows"]]
    if not rows:
        raise ValueError("no preparation evidence")
    groups = {}
    for group in ("selection", "portrait", "town"):
        part = [r for r in rows if r["group"] == group]
        groups[group] = dict(different=len(part), prior=sum(bool(r.get("prior")) for r in part),
                             raw=sum(r["pixels"] for r in part),
                             outside=sum(r["outside"] if group == "selection" else r["remaining"] for r in part))
    return dict(scope="Selection checks phase regions. Town and portraits check exact resource pixels.",
                story=sha(story), groups=groups, other=summary["total"]["other_differences"]-len(rows), cases=cases)


def church_cancellations(path):
    """只查取消报告中实际不同的帧。城镇、名单或提示箭头必须完整对应原资源。"""
    import fd2_g3_prepare_pages as pages
    from fd2_church_evidence import CANCEL_CASES, prepare_service
    from run_original_comparison import archive_entry

    sheet = archive_entry((ORIGINAL/"FDOTHER.DAT").read_bytes(), 5)
    cases = load_json(path)["cases"]
    if sorted(c["name"] for c in cases) != sorted(CANCEL_CASES):
        raise ValueError("需要复活和转职两条取消记录")
    rows = []
    for case in cases:
        prepared = prepare_service(ORIGINAL.parent, case["name"])
        steps = {s["name"]: s for s in prepared["steps"] if "name" in s}
        locations = []
        for side in ("original", "sdl"):
            evidence = case[side]
            folder = Path(evidence["directory"])
            report = folder/"report.json"
            if sha(report) != evidence["report"] or evidence["fixture"] != evidence["save"]:
                raise ValueError("回执或存档变化")
            points = {p["name"]: p for p in load_json(report)["checkpoints"]}
            locations.append((points, folder))
        changed = [f for f in case["frames"] if f["pixels"]]
        if len(changed) != case["different"]:
            raise ValueError("差异帧不完整")
        for row in changed:
            key = row["name"]
            images = [checked_frame(points[key], folder/(key+".bmp")) for points, folder in locations]
            if differing(*images) != row["pixels"]:
                raise ValueError("整帧差异变化")
            step = steps[key]
            page = step["page"]
            if page == "town":
                pos, variants = (4, 4), prepared["towns"][step["selected"]]
            elif page in ("promote", "revive"):
                pos = (5, 112)
                variants = pages.roster(prepared["assets"], prepared["tables"], prepared["before"],
                                        step["selected"], kind=page, raws=step["raws"],
                                        target_id=step["target_id"], selector=4)
            elif page == "notice" and step["fragment"] in (589, 592):
                pos = (143, 181)
                variants = [pages._image(pages.member(sheet, i), prepared["assets"]["palette"], raw=True)
                            for i in (18, 19)]
            else:
                raise ValueError("未识别的画面 " + key)
            result = overlay_pair(*images, pos, variants)
            predicted = images[0].copy()
            phases = []
            if result:
                layer, phases = result
                predicted.paste(layer, pos)
            rows.append(dict(case=case["name"], name=key, group=page, pixels=row["pixels"], phases=phases,
                             remaining=differing(predicted, images[1])))
    return dict(source=sha(path), cases=rows, remaining=sum(r["remaining"] for r in rows))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=Path)
    parser.add_argument("--story", type=Path)
    parser.add_argument("--church-cancel", type=Path, help="只查教会取消路线中不同的帧")
    args = parser.parse_args()
    if args.church_cancel:
        if args.runs or args.story:
            parser.error("--church-cancel uses a separate service report")
        result = church_cancellations(args.church_cancel)
        print(json.dumps(result, indent=2))
        return int(bool(result["remaining"]))
    if not args.runs or not args.story:
        parser.error("--runs and --story are required for stage analysis")
    result = summarize(args.runs, args.story)
    print(json.dumps(result, indent=2))
    return int(any(v["outside"] for v in result["groups"].values()))


if __name__ == "__main__":
    raise SystemExit(main())
