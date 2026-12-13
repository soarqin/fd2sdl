"""核对 FD2 实窗的结算、入场、重启及战败。两端都从上一段原版的输出起步。"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

from audit_fd2_checkpoints import load_json, sha


def check_session(directory, pair, side, game):
    info = pair[side]
    if directory.resolve(strict=True) != Path(info["directory"]).resolve(strict=True):
        raise ValueError(f"{side} directory differs")
    path = directory / "report.json"
    report = load_json(path)
    if (sha(path) != info["report_sha256"] or report["kind"] != side or
            not report["collected"] or not report["original_unchanged"] or
            info["save_sha256"] != report["measured_save_sha256"] or
            side == "sdl" and report["exe_sha256"] != game):
        raise ValueError(f"invalid {side} recording at {path}")
    process, = report["processes"]
    frames = [r for r in report["checkpoints"] if r.get("kind") != "wgc_transient"]
    if (not process["cleaned"] or process["forced_cleanup"] or process["exit_code"] or
            not frames or len(frames) != info["checkpoints"] or len(frames) != pair["frames"]["paired"] or
            any(r["pid"] != process["pid"] for r in frames)):
        raise ValueError(f"unconfirmed process or checkpoints at {path}")
    if info.get("result") in ("terminal_wait", "defeat_return_title"):
        if report["pre_start_save"] != info["save_sha256"]:
            raise ValueError(f"terminal or defeat changed save at {path}")
    else:
        manual = {}
        for slot, digest in enumerate(info.get("manual_sha256", [])):
            path = directory / f"manual-slot-{slot}.SAV"
            if sha(path) != digest:
                raise ValueError(f"changed manual slot {slot} at {directory}")
            manual[path] = digest
        save, = (p for p in directory.glob("*.SAV") if p not in manual)
        if sha(save) != info["save_sha256"]:
            raise ValueError(f"changed save at {path}")
    return report["source"], report["pre_start_save"]


def check_link(previous, current, sessions):
    """禁止把同关的另一条完整回执接在该档之后。"""
    if current["source"] != previous["source"]:
        raise ValueError("fixture differs")
    upstream = previous["original"]
    for source, start in sessions:
        if (source["report_sha256"] != upstream["report_sha256"] or
                source["save_sha256"] != start or start != upstream["save_sha256"] or
                Path(source["directory"]) != Path(upstream["directory"])):
            raise ValueError("wrong preceding report or save")


def check_handoff(stage, parts):
    settle, entry, restart = (parts[k][0] for k in ("settle", "entry", "restart"))
    check_link(settle, entry, parts["entry"][1])
    check_link(entry, restart, parts["restart"][1])
    left, right = entry["original"], entry["sdl"]
    if left["entry_pages"] != right["entry_pages"] or left["manual_sha256"] != right["manual_sha256"]:
        raise ValueError("entry dialogue or manual saves differ")
    # 原版可能写出分配区尾部。核对排除范围本身，只分开统计两端在该范围内的变化量。
    measured = []
    for info in (left, right):
        row = dict(info["measurement"])
        tail = dict(row["native_metadata_heap_tail"])
        tail.pop("changed_from_previous_file")
        row["native_metadata_heap_tail"] = tail
        if (row["stage"] != stage + 1 or row["turn"] != 1 or
                not row["complete_persistent_roster_equal"] or
                not row["manual_slots_and_unused_active_meta_tails_preserved"]):
            raise ValueError("invalid entry measurement")
        measured.append(row)
    resume = restart["original"]["comparison"]
    if (measured[0] != measured[1] or resume != restart["sdl"]["comparison"] or
            resume["stage"] != stage+1 or resume["turn"] != 1 or
            resume["active_count"] != measured[0]["active_count"] or
            restart["original"]["save_sha256"] != restart["sdl"]["save_sha256"]):
        raise ValueError("entry state or restart differs")
    return dict(stage=stage+1, count=resume["active_count"], roster=resume["roster_count"],
                entry_pages=left["entry_pages"], restart_save=restart["original"]["save_sha256"])


def early_handoff(stage, paths):
    """为历史前三关保留独立程序身份。不能把这里的结果算进本次队列。"""
    parts = {}
    game = None
    for phase, path in zip(("settle", "entry", "restart"), paths, strict=True):
        pair = load_json(path)
        if game is None:
            game = load_json(Path(pair["sdl"]["directory"])/"report.json")["exe_sha256"]
        sessions = [check_session(Path(pair[k]["directory"]), pair, k, game)
                    for k in ("original", "sdl")]
        parts[phase] = pair, sessions
    settle, sessions = parts["settle"]
    if (settle["original"]["slot"] != settle["sdl"]["slot"] or
            settle["original"]["slot"]["stage"] != stage+1 or
            sessions[0][1] != sessions[1][1] or not sessions[0][1]):
        raise ValueError("inconsistent earlier settlement or start")
    return dict(game=game, source=sessions[0][1], pairs=[sha(p) for p in paths],
                **check_handoff(stage, parts))


def audit(queue, first, repairs):
    if first["game"] != queue["game"] or any(x["game"] != queue["game"] for x in repairs["rows"]):
        raise ValueError("mixed candidates")
    completed = {x["name"]: x for x in first["rows"]}
    patched = {x["name"]: x for x in repairs["rows"]}
    if (len(completed) != len(first["rows"]) or len(patched) != len(repairs["rows"]) or
            set(patched) != set(first["missing"]) or set(completed) & set(patched) or
            {"fd2_stage_"+name for name in completed | patched} != set(queue["queued"])):
        raise ValueError("missing or duplicate recording")
    groups = defaultdict(dict)
    stages = [dict(stage=i, victories=[], entries=[], defeats=[], terminal=[]) for i in range(30)]
    counts = Counter()
    for test, item in queue["queued"].items():
        name = test.removeprefix("fd2_stage_")
        phase = name.split("-")[0]
        receipt = (patched if name in patched else completed)[name]
        target = Path(receipt.get("folder", item["target"]))
        path = target / "pair.json"
        if sha(path) != receipt["pair"] or target.name != name:
            raise ValueError(f"wrong pair for {name}")
        pair = load_json(path)
        if (not pair["same_result"] or pair["original"]["report_sha256"] != item["report_sha256"] or
                not 0 <= pair["source"]["stage"] < 30):
            raise ValueError(f"bad result for {name}")
        sessions = [check_session(Path(item["recording"]), pair, "original", queue["game"]),
                    check_session(target, pair, "sdl", queue["game"])]
        src = pair["source"]
        stage = src["stage"]
        if phase in ("settle", "defeat"):
            if any(source != src or start != src["fixture_sha256"] for source, start in sessions):
                raise ValueError(f"wrong fixture at {name}")
        counts[phase] += 1
        row = dict(name=name, pair=receipt["pair"], repaired=name in patched,
                   checkpoints=pair["frames"]["paired"], different=len(pair["frames"]["different"]),
                   exact_save=pair["original"]["save_sha256"] == pair["sdl"]["save_sha256"])
        if phase == "defeat":
            if any(pair[k]["result"] != "defeat_return_title" or
                   pair[k]["defeat_slot"] != src["defeat_slot"] for k in ("original", "sdl")):
                raise ValueError(f"wrong defeat trigger at {name}")
            stages[stage]["defeats"].append(dict(row, slot=src["defeat_slot"]))
        elif phase in ("settle", "entry", "restart"):
            group = groups[stage, src["case"]]
            if phase in group:
                raise ValueError(f"duplicate {phase} for {name}")
            group[phase] = (pair, sessions, row)
        else:
            raise ValueError(f"unknown phase at {name}")

    for (stage, case), parts in sorted(groups.items()):
        settle, _, row = parts["settle"]
        if settle["source"].get("terminal"):
            if (len(parts) != 1 or stage not in (26, 29) or
                    any(settle[k]["result"] != "terminal_wait" for k in ("original", "sdl"))):
                raise ValueError(f"bad ending at {case}")
            stages[stage]["terminal"].append(row)
            counts["terminal"] += 1
            continue
        if (settle["original"]["slot"] != settle["sdl"]["slot"] or
                settle["original"]["slot"]["stage"] != stage+1):
            raise ValueError(f"wrong next stage for {case}")
        stages[stage]["victories"].append(row)
        if (stage, case) in ((20, "stage20-five"), (20, "stage20-six")) and len(parts) == 1:
            # 两份夹具在提前入队的 24 号身上重复加入，出阵缺图。后续 -unique 档另计。
            row["limited"] = "duplicate member 24, settlement only"
            counts["settle_only"] += 1
            continue
        measured = check_handoff(stage, parts)
        stages[stage+1]["entries"].append(dict(measured, from_settlement=row["name"],
                                             entry=parts["entry"][2], restart=parts["restart"][2]))
        counts["linked"] += 1
    if (any(not row["entries"] for row in stages[3:]) or
            any(not row["victories"] for row in stages[2:29]) or
            any(len(stages[k]["terminal"]) != 1 for k in (26, 29))):
        raise ValueError("missing stage or ending")
    return dict(game=queue["game"], counts=dict(counts), stages=stages,
                scope="Paired results and original save lineage. Frame accuracy, timing and earlier stages separate.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("queue", "first", "repairs"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--early", type=Path, help="另核首胜、村民全存活两条历史交接的配对目录")
    args = parser.parse_args()
    paths = {key: getattr(args, key) for key in ("queue", "first", "repairs")}
    report = audit(load_json(args.queue), load_json(args.first), load_json(args.repairs))
    report["inputs"] = {name: sha(path) for name, path in paths.items()}
    if args.early:
        report["earlier"] = [
            early_handoff(i, [args.early/f"{name}-pair-01.json" for name in names])
            for i, names in enumerate((("finish11", "natural-entry", "natural-restart"),
                                       ("village-all", "stage2-town", "stage2-reload")))]
    print(json.dumps(report, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
