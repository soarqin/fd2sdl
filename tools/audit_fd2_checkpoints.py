"""按关列出 FD2 检查点、分支出口和可复用的 DOSBox-X 取证线索。

入口解析沿用 audit_stage_data。报告只表示静态范围与原件完整性。
缺少 SDL 同点响应或独立预期时不能据此签核。输出只保存在本地。
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import sys

from fd2_save_checks import META, decode_save
from original_reference import REFERENCE, SCHEMA, load_json

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"tools/static_data"))
from audit_stage_data import (archive_entries, bound_stage_flows, descriptor_semantics,
                              load_definitions, parse_grid, parse_metadata)


def sha(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024*1024), b""):
            digest.update(block)
    return digest.hexdigest()


def manifest(directory):
    """历史收据里的绝对路径可能早已清理。只在本份归档内读取清单原件。"""
    directory = directory.resolve(strict=True)
    files = {}
    for row in (directory/"SHA256SUMS").read_text(encoding="utf-8-sig").splitlines():
        digest, name = row.split("  ", 1)
        path = directory/name
        if (not name or name in files or Path(name).is_absolute() or ".." in Path(name).parts or
                not path.resolve(strict=True).is_relative_to(directory) or sha(path) != digest):
            raise ValueError(f"invalid or changed archive member: {name}")
        files[name] = digest
    if not {"report.json", "fixture.sav"} <= files.keys():
        raise ValueError("missing report or input save digest")
    return files


def checked_session(summary, kind):
    path = Path(summary["directory"]) / "report.json"
    if sha(path) != summary["report_sha256"]:
        raise ValueError("changed capture report")
    session = load_json(path)
    job, = session["processes"]
    if (session["kind"] != kind or not session["collected"] or not session["original_unchanged"] or
            job["forced_cleanup"] or not job["cleaned"] or job["exit_code"] != 0):
        raise ValueError("unfinished capture or process cleanup")
    return session


def recording_codes(name, report):
    # 连锁动作保留同一输入档。目录名仅用于候选定位，仍须核实际关号、分支和原版响应。
    match = re.match(r"opcode(\d+(?:-\d+)*)(?:-|$)", name)
    if match:
        return [int(n) for n in match[1].split("-")]
    if name.startswith("stage29-81-82-state"):
        return [81, 82]
    if name == "chapter29-drops":
        return [a["opcode"] for a in report["attacks"]]
    if name == "stage25-58":
        return [58]
    if report.get("case") == "commander-72":
        return [72]
    if report.get("case") in ("cell-75-notice", "cell-75-schedule"):
        return [75]
    raise ValueError("unmapped recording")


def recording(directory, baseline):
    files = manifest(directory)
    report = load_json(directory/"report.json")
    stage = decode_save(directory/"fixture.sav")[META+2]
    fixture = files["fixture.sav"]
    codes = recording_codes(directory.name, report)
    issues = []
    if report.get("kind") != "original" or not report.get("sources_unchanged"):
        issues.append("missing original or read-only confirmation")
    declared = report.get("fixture_sha256")
    if "fixture.json" in files:
        info = load_json(directory/"fixture.json")
        named = info.get("run_fixture_sha256") or info.get("fixture_sha256") or info.get("encoded_sha")
        if named != fixture:
            issues.append("different fixture metadata")
        if declared is None:
            declared = named
    if declared != fixture:
        issues.append("unconfirmed input digest")
    if "original-reference.json" not in files:
        issues.append("missing media receipt")
    else:
        receipt = load_json(directory/"original-reference.json")
        if (receipt.get("schema") != SCHEMA or receipt.get("identity") != baseline["identity"] or
                receipt["dosbox"]["sha256"] != baseline["dosbox"]["sha256"] or
                {k: v["sha256"] for k, v in receipt["resources"].items()} !=
                {k: v["sha256"] for k, v in baseline["files"].items()}):
            issues.append("different media")
        if [c["sha256"] for c in receipt["configs"]] != [files.get("dosbox.conf")]:
            issues.append("unconfirmed archived configuration")
    saved = []
    for row in report.get("active_saves", []):
        name = Path(row["snapshot"].replace("\\", "/")).name
        if name not in files or files[name] != row["sha256"]:
            issues.append("unconfirmed save " + name)
            continue
        plain = decode_save(directory/name)
        saved.append(dict(file=name, turn=plain[META], stage=plain[META+2], sha256=files[name]))
    if not report.get("ok"):
        issues.append(report.get("error", "incomplete recording"))
    return dict(directory=directory.name, stage=stage, actions=codes, files=len(files), fixture_sha256=fixture,
                manifest_sha256=sha(directory/"SHA256SUMS"), report_sha256=files["report.json"], saves=saved,
                retained=report.get("retained_original_motion"), issues=issues)


def flow_scope(flow):
    """枚举节点、每个条件出口、错误出口和终点。循环按节点去重。"""
    nodes = {node["id"]: node for node in flow["nodes"]}
    if len(nodes) != len(flow["nodes"]):
        raise ValueError("duplicate node: " + flow["id"])
    entries = flow.get("entries", {})
    visited, pending = set(), [flow["entry"], *entries.values()]
    branches, errors, terminals = [], [], []
    while pending:
        key = pending.pop()
        if key in visited:
            continue
        if key not in nodes:
            raise ValueError(f"missing target {flow['id']}/{key}")
        visited.add(key)
        node = nodes[key]
        edges = node["on"]
        pending.extend(edges.values())
        if not edges:
            terminals.append(key)
        if "error" in edges:
            errors.append([key, edges["error"]])
        alternatives = {k: v for k, v in edges.items() if k != "error"}
        if len(alternatives) > 1:
            branches.append(dict(node=key, operation=node["op"], args=node["args"], exits=alternatives))
    return dict(entry=flow["entry"], entries=entries, nodes=len(visited), decisions=branches, errors=errors,
                terminals=terminals, disconnected=sorted(set(nodes)-visited))


def stage_scope(stage, field, shapes, flows, aliases):
    metadata = parse_metadata(field[3*stage+1][1])
    width, _, cells = parse_grid(field[3*stage][1])
    attrs = shapes[2*metadata["shape"]+1][1]
    routes = {key: flow["id"] for key, flow in bound_stage_flows(stage, flows, aliases)}
    if stage == 0:
        routes.update((key, key) for key in ("scene.new_game", "scene.init.032", "scene.opening.032",
                                             "scene.init.031", "scene.opening.031"))
    if stage in (26, 29):
        routes.update((key, key) for key in flows if key.startswith("stage.cinematic."))
    actions = {int(k.split(".")[-1]): [] for k in routes if ".action." in k}
    turns, lookup, special, drops = [], [], [], []
    for slot, (turn, code, phase) in enumerate(metadata["turn"]):
        if (turn, code, phase) != (255, 255, 0):
            turns.append(dict(slot=slot, turn=turn, code=code, phase=phase))
            actions[code].append(["turn", slot])
    for i, cell in enumerate(cells):
        index = (cell >> 16) & 31
        flags = attrs[(cell & 1023)*4] & 0x60
        if flags:
            mode, value = metadata["actions"][index]
            special.append([i % width, i // width, index, mode, value])
            if descriptor_semantics(mode, value, caller="cell_execute")["semantic_kind"] == "callback":
                actions[value].append(["cell", i % width, i // width])
        elif index:
            code, match = metadata["lookup"][index-1]
            lookup.append([i % width, i // width, index, code, match])
            actions[code].append(["lookup", i % width, i // width])
    for i, template in enumerate(metadata["templates"][:metadata["unknown_02"]]):
        mode, value = template[22], int.from_bytes(template[23:25], "little")
        if mode != 255:
            drops.append([i, mode, value])
            if descriptor_semantics(mode, value)["semantic_kind"] == "callback":
                actions[value].append(["drop", i])
    return dict(stage=stage, routes=routes, action_sources=actions, turns=turns, lookup=lookup,
                special=special, drops=drops, recordings=[])


def inventory(original, references):
    flows, aliases, _ = load_definitions(ROOT/"data/static/fd2")
    fields, shapes = (archive_entries((original/name).read_bytes()) for name in ("FDFIELD.DAT", "FDSHAP.DAT"))
    stages = [stage_scope(i, fields, shapes, flows, aliases) for i in range(30)]
    graphs = {key: flow_scope(f) for key, f in flows.items()}
    records, failures = {}, {}
    if references:
        if not references.is_dir():
            raise ValueError("missing reference directory")
        baseline = load_json(REFERENCE)
        for name, row in baseline["files"].items():
            if sha(original/name) != row["sha256"]:
                raise ValueError("different original resource: " + name)
        for folder in sorted(references.iterdir()):
            if not folder.is_dir():
                continue
            try:
                item = recording(folder, baseline)
                stage = stages[item["stage"]]
                if not set(item["actions"]) <= stage["action_sources"].keys():
                    raise ValueError("action not bound to saved stage")
                stage["recordings"].append(folder.name)
                records[folder.name] = item
            except (OSError, ValueError, AssertionError, IndexError, KeyError, TypeError) as e:
                failures[folder.name] = str(e)
    for item in records.values():
        link = item["retained"]
        if link:
            earlier = records.get(Path(link["path"].replace("\\", "/")).name)
            if (not earlier or earlier["manifest_sha256"] != link["manifest_sha256"] or
                    any(earlier[k] != item[k] for k in ("stage", "actions", "fixture_sha256"))):
                failures[item["directory"]] = "unverified motion link"
    totals = Counter()
    for stage in stages:
        actions = stage["action_sources"]
        named = {n for tag in stage["recordings"] for n in records[tag]["actions"]}
        stage["missing_recording_labels"] = sorted(set(actions)-named)
        targets = [graphs[v] for k, v in stage["routes"].items() if ".action." in k]
        totals.update(actions=len(actions), actions_with_recording_label=len(named),
                      action_decisions=sum(len(g["decisions"]) for g in targets),
                      action_exits=sum(len(b["exits"]) for g in targets for b in g["decisions"]))
        totals.update({key: len(stage[key]) for key in ("turns", "lookup", "special", "drops")})
    return dict(scope="Static checkpoints and archived originals only. No gameplay or SDL approval.",
                totals=dict(totals), stages=stages, graphs=graphs, recordings=records, failures=failures)


def observations(report, paths):
    """合并已产生的离线记录，不再启动游戏。不同候选和最早失败单独留名。"""
    entries, issues, previous = {}, {}, []
    bindings, differences = set(), Counter()
    for path in paths:
        result = load_json(path)
        if not re.fullmatch("[0-9a-f]{64}", result["probe_sha256"]):
            raise ValueError("invalid probe digest")
        previous.append(dict(file=path.name, sha256=sha(path), probe=result["probe_sha256"],
                             failures=result["failures"]))
        for name, row in result["cases"].items():
            if name in entries:
                raise ValueError("duplicate result: " + name)
            reference = report["recordings"][name]
            stage = report["stages"][row["stage"]]
            if (reference["issues"] or reference["stage"] != row["stage"] or
                    row["manifest"] != reference["manifest_sha256"] or row["actions"] != reference["actions"]):
                raise ValueError("mismatched reference: " + name)
            hashes = {v["file"]: v["sha256"] for v in reference["saves"]}
            hashes["fixture.sav"] = reference["fixture_sha256"]
            if not row["steps"] or row["notices_match"] != (row["actual"] == row["expected"]):
                raise ValueError("missing steps or inconsistent notice result: " + name)
            diff = []
            for step in row["steps"]:
                output = step.get("output")
                if (hashes[step["input"]] != step["sha256"] or not step["bindings"] or
                        (output and (output not in hashes or step.get("output_sha256", hashes[output]) != hashes[output]))):
                    raise ValueError("unverified save: " + name)
                for binding in step["bindings"]:
                    if binding not in stage["routes"] or ".action." not in binding:
                        raise ValueError("invalid binding: " + binding)
                    bindings.add(binding)
                if step.get("differences"):
                    differences.update(step["differences"].keys())
                    diff.append(dict(input=step["input"], output=output, fields=sorted(step["differences"])))
            if diff or not row["notices_match"]:
                issues[name] = dict(differences=diff, notices_match=row["notices_match"])
            entries[name] = dict(file=path.name, stage=row["stage"], steps=len(row["steps"]),
                                 bindings=[k for s in row["steps"] for k in s["bindings"]])
    expected = {k for stage in report["stages"] for k in stage["routes"] if ".action." in k}
    return dict(reports=previous, cases=len(entries), steps=sum(v["steps"] for v in entries.values()),
                callbacks=sum(len(v["bindings"]) for v in entries.values()), bindings=len(bindings),
                missing_bindings=sorted(expected-bindings), remaining_archives=sorted(report["recordings"].keys()-entries.keys()),
                notices_mismatched=sum(not v["notices_match"] for v in issues.values()),
                different_steps=sum(len(v["differences"]) for v in issues.values()),
                fields=dict(differences), issues=issues, receipts=entries)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--original", type=Path, default=ROOT/"original_game")
    parser.add_argument("--references", type=Path, help="可选，原版本地 stage-opcodes 目录")
    parser.add_argument("--observations", type=Path, nargs="+", help="按批次合并已核对记录，仅列缺口")
    args = parser.parse_args()
    if args.observations and not args.references:
        parser.error("--observations requires --references")
    report = inventory(args.original, args.references)
    if args.observations:
        report["observations"] = observations(report, args.observations)
    print(json.dumps(report, indent=2, ensure_ascii=True))
    return int(bool(report["failures"]))


if __name__ == "__main__":
    raise SystemExit(main())
