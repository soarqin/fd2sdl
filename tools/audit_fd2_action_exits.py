"""按关号、动作号和条件汇总旧档。区分从输入推导的分支、独立探针和被前置条件排除的出口。"""
import argparse
from collections import Counter, defaultdict
import json
from operator import eq, ne, lt
from pathlib import Path

from audit_fd2_checkpoints import ROOT, load_json, sha
from audit_fd2_flow_trace import inventory
from fd2_save_checks import decode_save
from run_original_end_turn import META, STRIDE, UNITS

EVENTS = 0x30a3


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def actor(data, index):
    require(0 <= index < data[META+1], "未知角色")
    start = UNITS + index * STRIDE
    return data[start:start+STRIDE]


def inventory_ids(unit):
    count = sum(not unit[i] & 128 for i in range(10, 26, 2))
    return unit[11:11+count*2:2]


def condition(op, args, data, caller, turn):
    # 只处理 86 个动作中出现的条件。禁用猜测及未知字段的回退。
    index, *rest = args
    which = caller if index == -1 else index
    if op in ("branch_item", "event_item_append", "event_item_remove"):
        items = inventory_ids(actor(data, which))
        return len(items) < 8 if op == "event_item_append" else rest[0] in items
    if op == "branch_actor":
        field, cmp, limit = rest
        unit = actor(data, which)
        got = {0: unit[5] & 1, 1: unit[6], 2: unit[8], 7: len(inventory_ids(unit))}[field]
    elif op == "branch_event_byte":
        cmp, limit = rest
        got = data[EVENTS+index]
    elif op == "branch_hidden_count":
        last, cmp, limit = rest
        got = sum(actor(data, i)[5] & 1 for i in range(index, last+1))
    elif op in ("branch_caller", "branch_turn"):
        cmp, limit = args
        got = caller if op == "branch_caller" else turn
    else:
        raise ValueError("未处理的条件 " + op)
    return {0: eq, 1: ne, 2: lt}[cmp](got, limit)


def follow(flow, data, caller, turn, after=None):
    """只投影后续条件用到的字节。遇到战斗先从实测后态取隐藏位，不重算战斗。"""
    nodes = {n["id"]: n for n in flow["nodes"]}
    pc, taken, notices, seen = flow["entry"], [], [], set()
    while True:
        require(pc not in seen, f"未支持循环 {pc}")
        seen.add(pc)
        node = nodes[pc]
        op, args = node["op"], node["args"]
        ports = {k: v for k, v in node["on"].items() if k != "error"}
        if op == "end":
            return taken, notices
        if op == "event_byte_write":
            first, last, value, add = args
            require(add in (0, 1) and 0 <= first <= last < 32, "未知事件写入")
            for offset in range(EVENTS+first, EVENTS+last+1):
                data[offset] = (value + add * data[offset]) & 255
        elif op == "physical_exchange":
            require(args == [17, 0] and after and actor(after, 17)[5] & 1 and after[EVENTS] == 1,
                    "交锋后缺少对方退场和事件提交的原版存档")
            data[UNITS+17*STRIDE+5] = actor(after, 17)[5]
        elif op in ("story", "message"):
            notices.append([op, args[0]])
        if set(ports) == {"yes", "no"}:
            port = "yes" if condition(op, args, data, caller, turn) else "no"
            taken.append((pc, port))
        else:
            require(len(ports) == 1, f"未知出口 {pc}")
            port, = ports
        pc = ports[port]


def summarize(runs, reference):
    definitions, routes, decisions = inventory()
    actions = {k: v for k, v in routes.items() if k.startswith("stage.") and ".action." in k}
    graphs = {flow["id"]: flow for domain in ("stage", "common_event")
              for flow in load_json(ROOT/f"data/static/fd2/flows/{domain}.json")["flows"]}
    expected = {(b, node, port) for b, (_, key, _) in actions.items()
                for name, node, port in decisions if key == name}
    require(len(actions) == 86 and len(expected) == 80, "动作范围变化，需重新核对清单")
    observed, sources, excluded = defaultdict(list), {}, {}
    opcodes = reference/"stage-opcodes"
    checks = runs/"fd2-checkpoints"

    def read(path):
        sources[str(path.relative_to(runs))] = sha(path)
        return load_json(path)

    def record(binding, taken, evidence):
        for node, port in taken:
            key = (binding, node, port)
            require(key in expected, f"未知动作出口 {key}")
            observed[key].append(evidence)

    catalog = read(checks/"inventory-03.json")
    for receipt in catalog["observations"]["reports"]:
        path = checks/receipt["file"]
        require(sha(path) == receipt["sha256"], "动作回执变化")
        for name, case in read(path)["cases"].items():
            folder = opcodes/name
            entry = catalog["recordings"][name]
            require(case["notices_match"] and case["actual"] == case["expected"] and
                    sha(folder/"SHA256SUMS") == case["manifest"] == entry["manifest_sha256"],
                    "原版记录或对白不符 " + name)
            saved = {v["file"]: v["sha256"] for v in entry["saves"]}
            saved["fixture.sav"] = entry["fixture_sha256"]
            for num, step in enumerate(case["steps"]):
                if not any(b in step["bindings"] for b, _, _ in expected):
                    continue
                src = folder/step["input"]
                require(saved[step["input"]] == step["sha256"] == sha(src), "输入档变化")
                data = bytearray(decode_save(src))
                turn = data[META]
                after = None
                if step.get("output"):
                    out = folder/step["output"]
                    require(sha(out) == saved[step["output"]], "输出档变化")
                    after = decode_save(out)
                calls = step.get("calls")
                if calls is None:
                    calls = [(int(b[-3:]), step["actor"], step["defeated"], step["turn_offset"])
                             for b in step["bindings"]]
                require(len(step["bindings"]) == len(calls) == len(step["leaves"]), "动作回调记录缺项")
                for j, (binding, call, leaves) in enumerate(zip(step["bindings"], calls, step["leaves"])):
                    code, caller, target, delay = call
                    turn += delay
                    require(binding == f"stage.{data[META+2]:03}.action.{code:03}", "动作与输入档不符")
                    if target not in (255, None):
                        require(actor(data, target)[64:66] == b"\x01\0", "末击前生命值不符")
                        data[UNITS+target*STRIDE+5] = 1
                    if not any(b == binding for b, _, _ in expected):
                        continue
                    flow = graphs[actions[binding][1]]
                    taken, notices = follow(flow, data, caller, turn, after)
                    # 82 的第一条对白按 16 号事件字节查表，普通 story 另行比较。
                    actual = [leaf for leaf in leaves if leaf[0] in ("story", "message")]
                    if code == 82:
                        require(actual == [["story", data[EVENTS+16]+2]], "传送对白不符")
                    else:
                        require(actual == notices, f"{binding} {name} {actual} != {notices}")
                    record(binding, taken, dict(kind="archive", case=name, step=num, call=j,
                                                report=receipt["file"], input=step["sha256"]))

    def extra(part, name):
        path = runs/("fd2-stages-"+part)/(name+".json")
        result = read(path)
        require(result["fixups"] == 7959 and result["image"] == image, "局部镜像不符")
        return result

    image = read(runs/"fd2-stages-05-09/schedule-01.json")["image"]
    late = extra("20-24", "late-ignored-01")["ignored"]
    wrong = extra("05-09", "gates-02")["enemy"]
    for row in [dict(wrong, source="opcode26-25-linked-chapter7", file="fixture.sav"), *late]:
        binding = row["binding"]
        folder = opcodes/row["source"]
        source = folder/row["file"]
        original = row["original"]
        require(row["unchanged"] and original["non_stack_writes"] == [] and sha(source) == row["input"] and
                ("manifest" not in row or sha(folder/"SHA256SUMS") == row["manifest"]), "静默分支回执不符")
        data = bytearray(decode_save(source))
        require(actor(data, original["actor"])[6] == original["side"] and
                all(data[EVENTS+int(k)] == v for k, v in row.get("flags", {}).items()), "触发条件变化")
        before = bytes(data)
        taken, notices = follow(graphs[actions[binding][1]], data, original["actor"], data[META])
        require(not notices and before == data and taken[-1][1] == "no", "错误地触发了事件")
        record(binding, taken, dict(kind="gate", input=row["input"], case=row["source"],
                                    report="gates-02" if binding.endswith("026") else "late-ignored-01"))

    item = extra("10-14", "gates-01")["item89"]
    require(item["input"] == catalog["recordings"]["opcode8-chapter13"]["fixture_sha256"], "物品 89 输入不符")
    for row in item["cases"]:
        require(row["unchanged"] and not row["non_stack_writes"], "拒绝路径有写入")
        if (row["caller"], row["full"]) == (1, False):
            node = "caller"
        elif (row["caller"], row["full"]) == (0, True) and len(row["slots"]) == 8:
            node = "capacity"
        else:
            raise ValueError("错人或满包条件不符")
        record("stage.012.action.008", [(node, "no")], dict(kind="gate", report="gates-01", case=node))

    exchange = extra("20-24", "exchange55-01")["exchange55"]
    for row in exchange["no_reward"]:
        witness = catalog["recordings"]["opcode55"]
        node = {"other": "caller", "repeat": "gate", "survive": "hidden"}[row["branch"]]
        original = witness["saves"][0]["sha256"] if node == "gate" else witness["fixture_sha256"]
        require(original == row["input"] and row["flag"] == int(node == "gate"), "交锋条件不符")
        if node == "hidden":
            require(row["hp_after"] > 0 and row["trace"][-1] == ["finalize"], "存活条件不符")
        else:
            require(not row["trace"] and not row["draws"], "不应发生交锋")
        record("stage.024.action.055", [(node, "no")],
               dict(kind="gate", report="exchange55-01", case=row["branch"]))

    schedule = extra("05-09", "schedule-01")["action65"]
    first, repeat = schedule["results"]
    parent = catalog["recordings"]["opcode62-63-chapter27"]
    require(schedule["turn"] == 255 and schedule["sha256"] in {r["sha256"] for r in parent["saves"]}
            and not first["repeat"] and repeat["repeat"] and first["events"][16] == 1
            and first["events"] == repeat["events"] and first["schedule"] == repeat["schedule"], "定时分支不符")
    for port in ("yes", "no"):
        record("stage.026.action.065", [("n0004", port)], dict(kind="gate", report="schedule-01",
               input=schedule["sha256"], repeat=port == "no"))

    for path in sorted((runs/"fd2-stages-20-24/linked-chests").glob("chest-stage25-*/pair.json")):
        pair = read(path)
        choice = pair["source"]["choice"]
        if choice not in ("full", "take"):
            continue  # 询问取消发生在进入 58 之前。
        full = choice == "full"
        for side in ("original", "sdl"):
            p = pair[side]
            require(p["fragment"] == (480 if full else 422) and p["opened"] == (not full)
                    and p["save_sha256"] == pair["source"]["fixture_sha256"]
                    and sha(Path(p["directory"])/"report.json") == p["report_sha256"], "开箱回执不符")
        taken = [("full", "yes")] if full else [("full", "no"), ("item.grant", "yes")]
        record("stage.025.action.058", taken, dict(kind="pair", case=path.parent.name, report=sha(path)))

    for binding, node, check, via, op, args in (
            ("stage.012.action.008", "grant", "capacity", "yes", "branch_actor", [0, 7, 1, 8]),
            ("stage.025.action.058", "item.grant", "full", "no", "branch_actor", [-1, 7, 0, 8]),
            ("stage.025.action.061", "consume", "has.key", "yes", "branch_item", [-1, 208])):
        graph = graphs[actions[binding][1]]
        nodes = actions[binding][2]
        exclude_guard(graph, nodes, node, check, via, op, args)
        excluded[binding, node, "no"] = dict(guard=check, port=via, reason=(
            "same item and actor, immediate removal" if op == "branch_item"
            else "at least one free slot, no inventory writes before append"))

    rows = []
    for key in sorted(expected):
        binding, node, port = key
        require(key not in observed or key not in excluded, "有执行证据的分支被错误排除")
        status = "invariant" if key in excluded else observed[key][0]["kind"] if key in observed else "pending"
        rows.append(dict(binding=binding, node=node, port=port, status=status,
                         witnesses=observed.get(key, []), excluded=excluded.get(key)))
    return dict(scope="Reconstructed action decisions only. No runtime trace or full-stage sign-off.",
                definitions=definitions, sources=sources, summary=Counter(r["status"] for r in rows), rows=rows)


def exclude_guard(graph, nodes, target, guard, via, op, args):
    """检查所有通向写入节点的路径都经过同一角色的库存门，且其间没有其他库存写入。"""
    test, final = nodes[guard], nodes[target]
    require(test["op"] == op and test["args"] == args, "门条件变化")
    require(final["op"] == ("event_item_remove" if op == "branch_item" else "event_item_append") and
            final["args"][0] == args[0] and (op != "branch_item" or final["args"] == args)
            and nodes[final["on"]["no"]]["op"] == "fail", "库存写入目标变化")
    stack = [(graph["entry"], False)]
    visited = set()
    while stack:
        pc, valid = stack.pop()
        if (pc, valid) in visited:
            continue
        visited.add((pc, valid))
        require(pc != target or valid, "存在未经容量或物品检查的写入")
        if pc == target:
            continue
        # 未走到写入的旁路可以结束。路径上出现未经核实的操作则作废此前的门。
        valid = valid and nodes[pc]["op"] in {"branch_event_byte", "cell_item_prepare", "message",
                                             "portrait_frame", "wait_key"}
        for port, child in nodes[pc]["on"].items():
            if port != "error":
                stack.append((child, valid or (pc == guard and port == via)))
    require((target, True) in visited, "缺少有效写入路径")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runs", type=Path, required=True)
    parser.add_argument("--reference", type=Path, required=True)
    args = parser.parse_args()
    result = summarize(args.runs, args.reference)
    print(json.dumps(result, indent=2))
    return int(bool(result["summary"]["pending"]))


if __name__ == "__main__":
    raise SystemExit(main())
