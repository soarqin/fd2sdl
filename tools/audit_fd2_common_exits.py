"""按公共事件图去重，保留动作绑定、胜负对照和独立兑换事件各自的证据。"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path

from audit_fd2_action_exits import require, summarize
from audit_fd2_checkpoints import load_json, sha
from audit_fd2_flow_trace import inventory, parse

# 0x240fa 的原指令向量，按 verify_fd2_event_gates.py 的送入次序核对。
CASES = ("none", "five", "six", "seven", "same_actor", "different_actors", "outside", "full_leader")


def exchange_changes(case):
    """按物品对和收取顺序复原兑换的 11 个改写字节。满包时物品 100 交给下一人。"""
    if case not in ("six", "different_actors", "full_leader"):
        return []
    first = int(case == "full_leader")
    changes = [[first, 11, 209, 100]]
    for i in range(1, 6):
        item = 209 if case == "different_actors" else 209+i
        changes.extend([[first+i, 10, 0, 128], [first+i, 11, item, 95]])
    return changes


def exchange_edges(cases, lines, routes):
    require(len(cases) == len(lines) == len(CASES), "兑换记录数量不符")
    found = defaultdict(list)
    for number, (name, case, line) in enumerate(zip(CASES, cases, lines), 1):
        expected = exchange_changes(name)
        require(case["branch"] == name and case["checked_bytes"] == 1200 and
                case["changes"] == expected and case["original_fragment"] == (7 if expected else 6),
                "原指令与兑换记录不符 "+name)
        key = ("common.item.collection", "count", "yes" if expected else "no")
        require(parse(line, routes) == (key, (key[0], "common_event_advance")), "公共事件日志错位 "+name)
        found[key].append(dict(kind="collection", case=name, line=number))
    return found


def result_edges(report, definitions, routes, decisions):
    branches = report["branches"]
    require(report["differences"] == [] and branches["definitions"] == definitions and
            [r["stage"] for r in branches["stages"]] == list(range(30)), "胜负回执或流程定义不符")
    found = defaultdict(list)
    for row in branches["stages"]:
        stage = row["stage"]
        binding = f"stage.{stage:03}.result"
        if binding not in routes:
            require(row["binding"] == f"stage.result.{stage:03}" and
                    routes[row["binding"]][:2] == ("stage", row["flow"]), "关卡胜负绑定变化")
            continue
        require(row["binding"] == binding and routes[binding][:2] == ("common_event", row["flow"])
                and row["caller"] == "common_event_advance", "公共胜负入口不符")
        required = {k for k in decisions if k[0] == row["flow"]}
        seen = set()
        for exit_row in row["exits"]:
            key = row["flow"], exit_row["node"], exit_row["port"]
            parts = exit_row["input"].split()
            require(key in required and key not in seen and
                    decisions[key] == ("common_event", exit_row["operation"], exit_row["target"])
                    and len(parts) >= 3 and parts[1] == str(stage),
                    "公共胜负出口或输入不符")
            seen.add(key)
            found[key].append(dict(kind="result", binding=binding, input=exit_row["input"],
                                   trace=row["trace_sha256"]))
        require(seen == required and row["observed"] == row["total"] == len(seen),
                "公共胜负出口缺例")
    return found


def collect(actions, results, exchange, lines):
    definitions, routes, decisions = inventory()
    require(actions["definitions"] == definitions and not actions["summary"].get("pending"),
            "动作回执不完整")
    require(results["relocated_sha256"] == exchange["image"] and
            results["fixups"] == exchange["fixups"] == 7959, "镜像不符")
    outcome = result_edges(results, definitions, routes, decisions)
    standalone = exchange_edges(exchange["collection20"]["cases"], lines, routes)
    callbacks = defaultdict(list)
    for row in actions["rows"]:
        binding = row["binding"]
        domain, graph, _ = routes[binding]
        key = (graph, row["node"], row["port"])
        require(domain == "common_event" and key in decisions and
                bool(row["witnesses"]) != bool(row["excluded"]), "未核实的动作出口")
        callbacks[key].append(dict(kind="action", **row))
    owners = [outcome, standalone, callbacks]
    expected = {k for k,v in decisions.items() if v[0] == "common_event"}
    require(set().union(*owners) == expected and sum(map(len, owners)) == len(expected),
            "公共事件图有遗漏或来源重叠")
    rows = []
    for key in sorted(expected):
        flow, node, port = key
        _, op, target = decisions[key]
        evidence = next(group[key] for group in owners if key in group)
        kind = "excluded" if all(r.get("excluded") for r in evidence) else evidence[0]["kind"]
        rows.append(dict(flow=flow, node=node, operation=op, port=port, target=target,
                         kind=kind, evidence=evidence))
    return dict(scope="Distinct common event choices, including separate probes and historical evidence. "
                      "No runtime or per-stage approval.", definitions=definitions,
                action_sources=actions["sources"], summary=Counter(row["kind"] for row in rows), rows=rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("runs", "reference", "results", "collection", "collection-log", "probe", "image"):
        parser.add_argument("--"+name, type=Path, required=True)
    args = parser.parse_args()
    exchange = load_json(args.collection)
    fixture = args.reference/"stage-opcodes/opcode47-chapter21"
    require(sha(fixture/"fixture.sav") == exchange["collection20"]["input"] and
            sha(fixture/"SHA256SUMS") == exchange["manifest"] and sha(args.probe) == exchange["probe"]
            and sha(args.image) == exchange["image"], "兑换输入或探针已变化")
    evidence = collect(summarize(args.runs, args.reference), load_json(args.results), exchange,
                       args.collection_log.read_text(encoding="utf-8-sig").splitlines())
    evidence["sources"] = {k: sha(getattr(args, k)) for k in
                           ("results", "collection", "collection_log", "probe", "image")}
    print(json.dumps(evidence, indent=2))


if __name__ == "__main__":
    main()
