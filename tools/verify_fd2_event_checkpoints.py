"""从早期原版事件归档抽取触发档，直接检查 FD2SDL 回调。只在内存设置末击后或新回合前提。

按实窗确认顺序比较对白片段和嵌套奖励。与下一份原版档对照阵营、编号、AI、
事件位、调度和背包。单独列出与后续战斗相关的 HP 和标志差异，不给整关结论。
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess
import sys

from audit_fd2_checkpoints import ROOT, inventory, load_json, sha
from fd2_save_checks import decode_save
from run_original_end_turn import META, STRIDE, UNITS


def acknowledgements(report):
    steps = []
    pages = []
    for ack in report["resource_acknowledgements"]:
        sig = ack["signature"]
        if ack["key"] != "ENTER" or ack["choice_no"]:
            raise ValueError("unexpected answer")
        if sig[0] == "story":
            if not pages or steps[-1] != sig[:2] or sig[2] <= pages[-1][2]:
                steps.append(sig[:2])
            pages.append(sig)
        elif sig[0] == "loot" and sig[3] == sig[4]:
            steps.append(["loot", sig[2], sig[3]])
        else:
            raise ValueError("unexpected acknowledgement")
    if report["dialogue_pages"] != pages:
        raise ValueError("different dialogue order")
    return steps


# 原版末段档案格式早于 dialogue_pages。只接纳能逐项核对输入、画面和提交点的记录。
VICTORY = {53: (22, 8), 64: (26, 8), 71: (27, 7), 83: (29, 9)}


def terminal_reason(report, stage, code):
    end = report["checkpoints"][-1]
    if code == 19 and report.get("save_disabled") and end["name"].endswith("secondary-disabled"):
        return "save-disabled"
    if (code in VICTORY and end["kind"] == "resource_proven_opening_wait" and
            "victory" in end["name"] and end.get("stage") == stage and end["text"]["ok"] and
            (stage, end.get("fragment")) == VICTORY[code] and
            (code != 64 or report.get("unchanged_save_through_victory") is True)):
        return "victory"
    raise ValueError("missing post-event save or confirmed terminal checkpoint")


def late_notices(report, codes):
    points = [v for v in report["checkpoints"] if "retry" not in v["name"]]
    acks = report.get("resource_acknowledgements", [])
    if codes == [53]:
        item, = [p for p in points if p["name"] == "leader-defeated-dialogue"]
        if item["stage"] != 22 or not item["text"]["ok"]:
            raise ValueError("missing leader dialogue")
        return [["story", item["fragment"]]]
    if codes in ([55], [61]):
        pages = [[v["fragment"], v["token_offset"], v["portrait_id"]] for v in points
                 if v["name"].startswith("story-") and v["text"]["ok"]]
        if pages != acks:
            raise ValueError("different story checkpoint order")
        item, = [v for v in points if v.get("kind") == "loot_message" and v["text"]["ok"]]
        if codes == [55]:
            return [["story", pages[0][0]], ["loot", item["fragment"]]]
        return [["message", item["fragment"]]] + ([["story", pages[0][0]]] if pages else [])
    if codes == [75] and report["case"] == "cell-75-notice":
        item, = [v for v in points if v.get("kind") == "loot_message" and v["text"]["ok"]]
        if acks != [dict(signature=["gate_notice", 50, item["fragment"]], key="ENTER", choice_no=False)]:
            raise ValueError("unexpected notice answer")
        return [["message", item["fragment"]]]
    # 71、83 的最后一页实窗留在等待点。攻击结果和对白首帧来自同一次等待。
    pages = [v["signature"] for v in points if v.get("signature", [None])[0] == "story"
             and not v["name"].endswith("physical-result-0")]
    acked = pages[:-1] if codes in ([71], [83]) and pages else pages
    if [v["signature"] for v in acks] != acked:
        raise ValueError("different late dialogue order")
    expected = acknowledgements(dict(resource_acknowledgements=acks, dialogue_pages=acked))
    if len(pages) != len(acked) and (not acked or acked[-1][1] != pages[-1][1]):
        expected.append(pages[-1][:2])
    return expected


def snapshot(plain):
    units = [plain[UNITS+STRIDE*i:UNITS+STRIDE*(i+1)] for i in range(plain[META+1])]
    return dict(stage=plain[META+2], turn=plain[META], roster=plain[META+9],
                events=list(plain[0x30a3:META]), schedule=list(plain[3:51:3]),
                units=[[u[6], u[7], u[5], u[52], int.from_bytes(u[64:66], "little")] for u in units],
                inventory=[u[10:26].hex() for u in units])


def compare_state(observed, saved):
    # 事件返回与次回合保存属于两个提交点，任何跨点差异均列出。
    changes = {}
    for key in ("stage", "roster", "events", "schedule", "inventory"):
        if observed[key] != saved[key]:
            changes[key] = [observed[key], saved[key]]
    if len(saved["units"]) != len(observed["units"]):
        changes["count"] = [len(observed["units"]), len(saved["units"])]
    for raw, (a, b) in enumerate(zip(observed["units"], saved["units"])):
        for label, x, y in zip(("side", "id", "flags", "ai", "hp"), a, b):
            if x != y:
                changes.setdefault(label, []).append([raw, x, y])
    return changes


def trigger(report, source, codes, index):
    def selection(suffix):
        points = [pt for pt in report["checkpoints"] if pt["name"].endswith(suffix)]
        if index < len(points):
            return points[index].get("cursor", points[index])
        return None

    active = selection(("move-selection", "stationary-selection-request", "stationary-selection"))
    actor = active["raw_actor"] if active else 0
    hit = selection(("target-final", "physical-target", "attack-target"))
    target = 255
    if hit:
        if hit.get("kind") == "physical_only_eligible_target":
            if not hit.get("sprite_cursor", hit)["ok"]:
                raise ValueError("unconfirmed original target")
            target = hit["raw"]
        else:
            target = hit["raw_actor"]
        u = source[UNITS+target*STRIDE:UNITS+(target+1)*STRIDE]
        if (not active or target >= source[META+1] or
                ("world" in hit and list(u[:2]) != hit["world"]) or
                u[5] & 1 or u[64:66] != bytes((1, 0)) or u[49:52] != bytes((2, codes[0], 0))):
            raise ValueError("target, HP or drop code does not match original")
    offset = int(any(source[i:i+3] == bytes((source[META]+1, codes[0], 2)) for i in range(3, 51, 3)))
    return actor, target, offset


def callback_sequence(report, plain, codes, index):
    if codes == [73, 77, 78]:
        if index == 1:
            return [(78, *trigger(report, plain, [78], 2))]
        return [(code, *trigger(report, plain, [code], pos)) for pos, code in enumerate((73, 77))] + [
            (79, 0, 255, 0)]
    if codes in ([30, 31], [62, 63], [81, 82]):
        codes = [codes[int(index > 0)]]
    if codes == [69]:
        codes = [69, 70]
    actor, target, offset = trigger(report, plain, codes, index)
    calls = [(codes[0], actor, target, offset)]
    if codes == [75] and report["case"] == "cell-75-schedule":
        if plain[META] != 1 or [v["turn"] for v in report["native_round_banners"]] != [2, 3, 4, 5]:
            raise ValueError("missing gate schedule banners")
        # 槽 0 在当前回合结束时生效，槽 1 在下一玩家阶段生效。逐次核 SDL 的实际到期值。
        for _ in range(4):
            calls.extend([(74, 0, 255, 0), (76, 0, 255, 1)])
    else:
        calls.extend((n, actor, 255, 0) for n in codes[1:])
    return calls


def replay(probe, path, calls):
    digest = sha(path)
    run = subprocess.run([str(probe), str(path), *[",".join(map(str, call)) for call in calls]],
                         cwd=ROOT, capture_output=True, timeout=30)
    if sha(path) != digest:
        raise AssertionError("input save changed")
    if run.returncode != 0:
        raise ValueError(run.stderr.decode(errors="replace")[-200:])
    events = [json.loads(v[6:]) for v in run.stdout.splitlines() if v.startswith(b"EVENT ")]
    plain = decode_save(path)
    expected = snapshot(plain)
    if len(events) != len(calls):
        raise ValueError("incomplete event delivery")
    for (code, actor, target, offset), event in zip(calls, events):
        expected["turn"] += offset
        if target != 255:
            expected["units"][target][2] = 1
            expected["units"][target][4] = 0
        if event["binding"] != f"stage.{expected['stage']:03d}.action.{code:03d}" or event["before"] != expected:
            raise ValueError("different binding or starting state")
        if code in (66, 68, 70, 74, 76, 79, 82):
            due = [(expected["schedule"][i], plain[5+i*3]) for i in range(16) if plain[4+i*3] == code]
            if due != [(expected["turn"], 2 if code == 76 else 0)]:
                raise ValueError(f"action {code} not due on turn {expected['turn']}: {due}")
        # 下一次回调会推进回合，末击还会改目标。保留上次回调返回时的证据。
        after = event["after"]
        expected = dict(after, units=[unit.copy() for unit in after["units"]])
    return events


def compare_record(probe, directory, record, report):
    path = directory/"fixture.sav"
    outputs = [directory/v["file"] for v in record["saves"]]
    codes = record["actions"]
    terminal = None
    if codes == [9]:
        path = outputs.pop(0)
    if not outputs:
        terminal = terminal_reason(report, record["stage"], codes[0])
        outputs = [None]
    if codes == [73, 77, 78]:
        if (len(outputs) != 1 or report["checkpoints"][-1].get("signature") != ["story", 10, 7]
                or report["victory_gate"]["fragment"] != 10):
            raise ValueError("missing last drop or victory")
        terminal = "victory"
        outputs.append(None)
    if codes in ([30, 31], [62, 63], [81, 82]) and len(outputs) < 2:
        raise ValueError("missing linked save")
    steps, actual = [], []
    expected = acknowledgements(report) if "dialogue_pages" in report else late_notices(report, codes)
    for i, output in enumerate(outputs):
        plain = decode_save(path)
        calls = callback_sequence(report, plain, codes, i)
        events = replay(probe, path, calls)
        for call, event in zip(calls, events):
            for leaf in event["leaves"]:
                if leaf[0] in ("story", "message"):
                    actual.append(leaf)
                elif leaf[0] == "loot":
                    if leaf[3] != call[1]:
                        raise ValueError("wrong reward recipient")
                    actual.append(leaf[:2] if codes == [55] else leaf[:3])
        step = dict(input=path.name, sha256=sha(path), calls=calls, bindings=[v["binding"] for v in events],
                    seed=0, draws=[v["draws"] for v in events],
                    leaves=[v["leaves"] for v in events])
        if output:
            saved = snapshot(decode_save(output))
            expected_turn = plain[META] + (4 if len(calls) == 9 and codes == [75] else 1)
            if saved["turn"] != expected_turn:
                raise ValueError("non-consecutive event save")
            step.update(output=output.name, output_sha256=sha(output),
                        differences=compare_state(events[-1]["after"], saved))
            path = output
        else:
            step.update(terminal=terminal, after=events[-1]["after"])
        steps.append(step)
    return dict(stage=record["stage"], actions=codes, manifest=record["manifest_sha256"], steps=steps,
                expected=expected, actual=actual, notices_match=expected == actual)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--references", required=True, type=Path)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--stage", type=int, choices=range(30), action="append")
    parser.add_argument("--case", action="append")
    args = parser.parse_args()
    probe = args.probe.resolve(strict=True)
    source = inventory(ROOT/"original_game", args.references)
    results, failures, other = {}, source["failures"], []
    for tag, rec in source["recordings"].items():
        if args.stage and rec["stage"] not in args.stage or args.case and tag not in args.case:
            continue
        directory = args.references/tag
        report = load_json(directory/"report.json")
        if tag.endswith("-original-motion") or tag == "stage25-58":
            other.append(tag)
            continue
        if rec["issues"]:
            failures[tag] = rec["issues"]
            continue
        try:
            results[tag] = compare_record(probe, directory, rec, report)
        except (OSError, ValueError, AssertionError, KeyError, IndexError, TypeError, subprocess.TimeoutExpired) as error:
            failures[tag] = str(error)
    missing_stages = set(args.stage or []) - {row["stage"] for row in results.values()}
    if not results or missing_stages or set(args.case or []) - results.keys():
        failures["selection"] = "empty or incomplete selection"
    differences = Counter(k for row in results.values() for step in row["steps"] for k in step.get("differences", {}))
    mismatched = [tag for tag, record in results.items() if not record["notices_match"]]
    summary = dict(cases=len(results), steps=sum(len(r["steps"]) for r in results.values()),
                   actions=len({k for r in results.values() for s in r["steps"] for k in s["bindings"]}),
                   notice_mismatch=mismatched, differences=differences, unhandled=len(other), failures=len(failures))
    print(json.dumps(dict(scope="Event callback only. Presentation acknowledged. Later combat not replayed.",
                          summary=summary, probe_sha256=sha(probe), cases=results, failures=failures,
                          other_formats=other), indent=2))
    return int(bool(failures or differences or mismatched or other))


if __name__ == "__main__":
    sys.exit(main())
