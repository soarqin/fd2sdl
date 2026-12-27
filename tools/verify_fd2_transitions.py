"""从原版入场、过关分派表执行调用者，在相同返回边界核对 SDL 的关卡定义。

复用 convert_stage_transitions 的调用参数和布局转换。动作叶只记录参数，
条件由原版例程计算。额外的对白、动画或资源装载不计为已经执行。
"""
import csv
from hashlib import sha256
import json
from pathlib import Path
from struct import unpack_from
import sys

from fd2_original_cpu import checked_image

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/static_data"))
from convert_stage_transitions import execute_linear, layout_oracles, lower_cases, lower_events


def code_ranges(targets):
    # 同一段尾部可能供多关使用，按 IDA 记录的函数块限制执行范围。
    path = ROOT / "docs/generated/ida-canonical/fd2-functions.tsv"
    sums = (path.parent / "SHA256SUMS").read_text(encoding="utf-8").splitlines()
    digest = sha256(path.read_bytes()).hexdigest()
    if not any(line.split() == [digest, path.name] for line in sums):
        raise ValueError("unverified FD2 function ranges")
    allowed = set()
    for row in csv.DictReader(path.read_text(encoding="utf-8").splitlines(), delimiter="\t"):
        if not row["chunks"]:
            continue
        chunks = [tuple(int(n, 16) for n in pair.split("-")) for pair in row["chunks"].split(";")]
        if any(a <= pc < b for pc in targets for a, b in chunks):
            for first, end in chunks:
                allowed.update(range(first, end))
    if set(targets) - allowed:
        raise ValueError("missing stage entry in the canonical function list")
    return allowed


def predicate(op, args, *capture):
    return dict(kind="query", target=op, op=op, args=args, capture=capture)


def fixtures(kind, stage):
    if stage in (14, 16):
        return [dict(roster_text_ids=ids) for ids in ([], [12 if stage == 14 else 18])]
    if kind == "victory":
        if stage == 2:
            return [dict(actor_flags={6: hidden}) for hidden in (0, 1)]
        if stage == 6:
            tests = {0x23327: predicate("branch_event_byte", [17, 0, 1], "eax", "eq", 1)}
            return [dict(event_bytes={17: flag}, actor_flags={43: hidden}, inline_queries=tests)
                    for flag, hidden in ((0, 0), (1, 0), (1, 1))]
        if stage == 15:
            tests = {0x23a8e: predicate("branch_hidden_count", [66, 73, 4, 4], "eax", "gt", 4),
                     0x23aa1: predicate("branch_turn", [4, 18], "memory", 0x53bef, "gt", 18),
                     0x23abb: predicate("branch_actor", [0, 5, 5, 320], "eax", "ge", 320)}
            # 离场超过 4 人时下一处回合比较的两路汇合到同一分支，图中只保留有效条件。
            return [dict(actor_flags={66+i: 1 for i in range(count)}, turn=turn, actor_hpmax={0: hp},
                         inline_queries=tests if count <= 4 else {0x23a8e: tests[0x23a8e]},
                         native_helpers=(0x34894,))
                    for count, turn, hp in ((5, 18, 319), (4, 19, 319), (4, 18, 320), (4, 18, 319))]
        if stage == 19:
            tests = {0x24005: predicate("branch_turn", [4, 15], "memory", 0x53bef, "gt", 15)}
            return [dict(turn=turn, inline_queries=tests) for turn in (15, 16)]
    return [{}]


def normalize(events):
    for event in events:
        event.setdefault("source_va", event.get("return_va", event.get("target")))
        if event.get("op") == "text":
            if event["args"][0] != 0x109000:
                raise ValueError("wrong text resource")
            event["args"][0] = "current_text_resource"


def prefix(image, kind, stage, target, boundary, allowed, flows):
    """在首个另行验证的演出、物品或资源调用前停止。保留实际抵达的停止地址。"""
    trace = execute_linear(image, target, stage, allowed, actor_writes=True, view_writes=True, stop_at=boundary)
    if trace["blocker"]:
        raise ValueError((stage, trace["blocker"]))
    normalize(trace["events"])
    lowered, _ = lower_events(trace["events"], stage, kind)
    rows = [(n["op"], n["args"]) for n in lowered["nodes"][:-1]]
    name = f"stage.source.{kind}.{stage:03d}"
    if stage in (0, 1):
        name = f"stage.victory.{stage:03d}"
        expected = [("text", [9]), ("roster_sync", []), ("next_stage", [1])] if stage == 0 else [("text", [6])]
        assert any(n["op"] == "text" and n["args"] == expected[0][1] for n in flows[name]["nodes"])
    else:
        flow = flows[name]
        nodes = {n["id"]: n for n in flow["nodes"]}
        key, expected = flow["entry"], []
        for _ in rows:
            node = nodes[key]
            expected.append((node["op"], node["args"]))
            key = node["on"]["next"]
        if nodes[key]["op"] != NEXT[boundary]:
            raise ValueError(f"unexpected operation after {name} prefix: {nodes[key]}")
    if not rows or rows != expected:
        raise ValueError(f"{name} before {boundary}: {rows} != {expected}")
    return dict(name=name, target=target, stop_at=boundary, operations=rows)


# 这里只核对到演出交接点。停止处的指令及未执行的后续操作都不计入覆盖。
PREFIX = {"entry": {22: 0x24618, 24: 0x33979, 26: 0x24b14, 27: 0x24618, 29: 0x33f78},
          "victory": {0: None, 1: 0x1c220, 20: 0x2aedb, 21: 0x24618, 22: 0x24b14, 23: 0x24d22,
                      26: 0x24b14, 28: 0x35f10, 29: 0x12cea}}
NEXT = {0x24618: "bank80_validate", 0x33979: "cin_audio_open", 0x24b14: "branch_item_occurrences",
        0x33f78: "focus_cell", 0x2aedb: "branch_item_occurrences", 0x24d22: "background_scroll",
        0x35f10: "unit_hp_zero_tail", 0x12cea: "focus_cell"}


def positions(image, target, allowed, flow):
    # 0x24e80 只移动编号 31 的单位。两处对白编号取决于事件字节 12。
    rows = []
    for count, state in ((24, 0), (24, 1), (96, 255)):
        units = {15: 31, 16: 31, 18: 30, 23: 31, 95: 31}
        trace = execute_linear(image, target, 25, allowed, actor_writes=True, actor_count=count,
                               actor_ids=units, actor_flags={16: 1, 23: 128}, event_bytes={12: state})
        if trace["blocker"]:
            raise ValueError(trace["blocker"])
        events = trace["events"]
        normalize(events)
        first, identity, x, y = flow["nodes"][0]["args"]
        assert flow["nodes"][0]["op"] == "unit_id_position"
        for i in range(first, count):
            if units.get(i) == identity:
                for offset, value in enumerate((x, y)):
                    event = events.pop(0)
                    assert (event["kind"], event["actor"], event["offset"], event["value"], event["size"]) == (
                        "actor_write", i, offset, value, 1)
        lowered, _ = lower_events(events, 25, "victory")
        expected = [("text", [state+n["args"][1]]) if n["op"] == "text_state_offset" and n["args"][0] == 12
                    else (n["op"], n["args"]) for n in flow["nodes"][1:]]
        assert [(n["op"], n["args"]) for n in lowered["nodes"]] == expected
        rows.append(dict(count=count, state=state, operations=expected))
    return dict(name=flow["id"], target=target, positions=rows)


def layouts(image, flows, traces):
    # 0x233c6 按原表布局。核对全部 96 槽及视图，未出战槽的标志不能跟随在场者清零。
    allowed = code_ranges((0x233c6, 0x13536, 0x22bbe))
    vectors = layout_oracles(image, allowed, flows.values(), traces)
    if not vectors:
        raise ValueError("no layout calls")
    results = []
    for row in vectors:
        count = row["actor_count"]
        units = bytearray.fromhex(row["input_actors_hex"])
        for i in range(count):
            units[80*i+5] &= 127
        for node in flows[row["flow_id"]]["nodes"][row["start_node"]:]:
            if node["op"] == "unit_field_write":
                first, last, field, mode, value = node["args"]
                assert first == last and mode == 0
                units[80*first+(0, 1, 3)[field]] = value
            if node["op"] == "view_set":
                assert row["view_fields"] == [0, *node["args"], 0, 0]
                break
        else:
            raise ValueError("missing camera position")
        assert units.hex() == row["actors_hex"]
        results.append(dict(flow=row["flow_id"], count=count, units_sha256=sha256(units).hexdigest()))
    return results


def verify(image, mode):
    data = json.loads((ROOT/"data/static/fd2/flows/stage.json").read_bytes())
    flows = {flow["id"]: flow for flow in data["flows"]}
    results, traces = [], []
    for kind, address, stages in (("entry", 0x51d71, [*range(1, 22), 23, 25, 28]),
                                  ("victory", 0x51de9, [*range(2, 20), 24, 27])):
        table = unpack_from("<30I", image, address)
        allowed = code_ranges((*table, 0x33499, 0x34894, 0x32975, 0x15487))
        if mode == "prefixes":
            for stage, boundary in PREFIX[kind].items():
                results.append(prefix(image, kind, stage, table[stage], boundary, allowed, flows))
            continue
        if mode != "flows":
            raise ValueError(mode)
        if kind == "victory":
            results.append(positions(image, table[25], allowed, flows["stage.source.victory.025"]))
        checked = set()
        for stage in stages:
            name = f"stage.source.{kind}.{stage:03d}"
            binding = data["bindings"].get(name, name)
            key = table[stage], binding
            if key in checked:
                continue
            checked.add(key)
            original = []
            for options in fixtures(kind, stage):
                trace = execute_linear(image, table[stage], stage, allowed, actor_writes=True, view_writes=True, **options)
                if trace["blocker"]:
                    raise ValueError((name, trace["blocker"]))
                normalize(trace["events"])
                original.append(trace)
            traces.extend(original)
            flow, _ = lower_cases(original, stage, kind)
            expected = flows[binding]
            if (flow["entry"], flow["nodes"]) != (expected["entry"], expected["nodes"]):
                raise ValueError(f"original calls, arguments or branch order differ for {name}")
            results.append(dict(name=name, target=table[stage], binding=binding, paths=len(original),
                                nodes=len(flow["nodes"]), calls=[r["events"] for r in original]))
    return dict(callers=results, layouts=layouts(image, flows, traces) if traces else [])


if __name__ == "__main__":
    code, _ = checked_image(ROOT/"original_game/FD2.EXE", Path(sys.argv[1]))
    print(json.dumps(verify(code, sys.argv[2])))
