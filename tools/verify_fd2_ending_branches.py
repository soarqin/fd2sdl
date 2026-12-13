"""用两种结局的已核验名册、原版参数表和 FIGANI 复核片尾分支。无窗口，不测真实帧时钟。"""
import argparse
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
import subprocess

from audit_fd2_flow_trace import inventory
from fd2_battle_animation_frames import figani_parts
from fd2_opening_evidence import ORIGINAL
from fd2_original_cpu import checked_image
from fd2_stage_settlement import StageVictory, checked_session, sha, load_json, paired_result
from run_original_comparison import archive_entry

PREFIX = "stage.cinematic."


def roster_record(path):
    pair = load_json(path)
    if paired_result(path)["phase"] != "terminal":
        raise ValueError("expected a complete ending pair")
    source = pair["source"]
    name = source["case"]
    stage = {"stage26-five": 26, "stage29-six": 30}[name]
    report = checked_session(pair["original"], "original")
    argv = report["argv"]
    directory = Path(argv[argv.index("--source")+1])
    extra = Path(argv[argv.index("--reinforcement")+1]) if "--reinforcement" in argv else None
    oracle = StageVictory(directory, name, reinforcement=extra)
    if (source != oracle.identity or report["source"] != source or
            report["pre_start_save"] != source["fixture_sha256"] or
            report["measured_save_sha256"] != source["fixture_sha256"]):
        raise ValueError("wrong ending roster or original capture")
    roster = oracle.ending.roster
    if len(roster) != source["roster"] or any(len(member) != 80 for member in roster):
        raise ValueError("wrong actor count or stride")
    return stage, roster, dict(case=name, count=len(roster), fixture=source["fixture_sha256"],
                               report=pair["original"]["report_sha256"], pair=sha(path))


def montage_table(exe, image):
    # sub_31529 的 3 组 20 字节数组，分别独立核对原文件和重定位镜像。
    table = image[0x526e9:0x52725]
    if len(table) != 60 or table != exe[0x776fd:0x77739]:
        raise ValueError("wrong ending parameter table")
    return list(zip(table[:20], table[20:40], table[40:]))


def samples(paths):
    inputs = []
    for expected, path in zip((26, 30), paths, strict=True):
        stage, roster, receipt = roster_record(path)
        if stage != expected:
            raise ValueError("expected the short ending followed by the long ending")
        inputs.append((stage, roster, 0, receipt))
    # 连续覆盖第一张 220 次和末张 440 次判断，下一张不再输入，须能退出重播。
    inputs.append((stage, roster, 660, receipt))
    return inputs


def payload(inputs):
    return "".join(f"{stage} {len(roster)} {budget}\n"+b"".join(roster).hex()+"\n"
                   for stage, roster, budget, _ in inputs).encode("ascii")


def capture(folder, probe, data, identity, recheck, *, extra=False):
    root = ORIGINAL.parent/"build/test-artifacts/runs"
    root.mkdir(parents=True, exist_ok=True)
    root = root.resolve(strict=True)
    folder = folder.resolve()
    if (not folder.is_relative_to(root) or folder == root or
            folder.is_relative_to(ORIGINAL.resolve(strict=True))):
        raise ValueError("use a dedicated directory under build/test-artifacts/runs")
    trace, errors, receipt = (folder/name for name in ("trace.txt", "stderr.txt", "receipt.json"))
    sources = dict(identity, probe=sha(probe), inputs=sha256(data).hexdigest())
    if extra:
        sources["mode"] = "intro-only"
    if not recheck:
        folder.mkdir()
        with trace.open("xb") as out, errors.open("xb") as err:
            command = [str(probe.resolve(strict=True))]
            if extra:
                command.append("--intro-only")
            subprocess.run(command, input=data, stdout=out, stderr=err, cwd=ORIGINAL.parent, timeout=90, check=True)
        if sha(probe) != sources["probe"]:
            raise ValueError("probe changed")
        with receipt.open("x", encoding="utf8") as f:
            json.dump(dict(sources, trace=sha(trace), stderr=sha(errors)), f, indent=2)
    if load_json(receipt) != dict(sources, trace=sha(trace), stderr=sha(errors)):
        raise ValueError("ending probe or evidence changed")
    if any(not line.startswith("FD2FLOW\t") for line in errors.read_text(encoding="ascii").splitlines()):
        raise ValueError("unexpected ending diagnostic")
    return trace.read_text(encoding="ascii").splitlines(), sha(receipt)

class EndingCheck:
    def __init__(self, rows, routes, decisions, clip):
        self.rows = iter(rows)
        self.clip = clip
        self.line = 0
        self.nodes = defaultdict(list)
        self.edges = {edge: [] for edge in decisions if edge[0].startswith(PREFIX)}
        for key, (domain, name, nodes) in routes.items():
            if domain == "stage" and key == name and key.startswith(PREFIX):
                for node in nodes.values():
                    if node["op"].startswith("branch_cin_"):
                        self.nodes[key, node["op"]].append(node)
        self.seen = set()
        self.cards = []
        self.rounds = []

    def expect(self, value):
        actual = next(self.rows, None)
        self.line += 1
        if actual != value:
            raise ValueError(f"ending line {self.line} expected {value!r}, got {actual!r}")

    def choice(self, flow, kind, number, args, yes, witness):
        name = PREFIX+flow
        node = self.nodes[name, "branch_cin_"+kind][number]
        if tuple(node["args"]) != args:
            raise ValueError(f"wrong original arguments for {name}/{node['id']}")
        port = "yes" if yes else "no"
        target = node["on"][port]
        self.expect(f"edge {name} {node['id']} {1 if yes else 2} {target}")
        edge = (name, node["id"], port)
        # 实际走过子图与单个谓词的证据分开，记录首次出现的行号。
        category = "isolated" if witness[0] == "isolated" else "sequence"
        if (edge, category) not in self.seen:
            self.edges[edge].append(dict(kind=category, line=self.line, source=witness))
            self.seen.add((edge, category))

    def credits(self, stage, roster, budget):
        self.expect(f"credits {stage} {len(roster)} {budget}")
        base = ("credits", stage, len(roster), budget)
        self.choice("credits", "roster_count", 0, (0,), True, base)
        polls, actors = 0, []
        outer = 31
        while True:
            witness = (*base, outer, len(actors))
            if outer:
                self.choice("credits", "roster_count", 32-outer, (outer,), outer < len(roster), witness)
                if outer >= len(roster):
                    outer -= 1
                    continue
            actors.append(outer)
            member = roster[1-outer if outer < 2 else outer]
            self.expect(f"actor {outer} {member[7]} {member[8]} {member[32]}")
            parts, intro, _ = self.clip(member[7])
            if intro > len(parts):
                raise ValueError("credit intro exceeds clip")
            for index in range(min(intro+1, 255)):
                self.choice("card_first", "credits_part", index, (index,), index < intro, witness)
            skip = False
            for index in range(220 if outer else 440):
                self.expect(f"card {index}")
                pressed = polls < budget
                self.choice("card_first" if index < 220 else "card_last", "input", index % 220,
                            (), pressed, witness)
                skip |= pressed
                polls += 1
            self.choice("credits", "credits_skip", 31-outer, (), skip, witness)
            if not outer and not skip:
                break
            outer = 0 if skip else outer-1
        self.expect(f"polls {polls}")
        self.cards.append(dict(stage=stage, roster=len(roster), key_budget=budget, actors=actors, polls=polls))

    def montage_round(self, unit, half, witness):
        parts, _, split = self.clip(unit)
        markers = [i for i, (marker, _) in enumerate(parts) if marker]
        if split or not markers or len(parts) > 22:
            raise ValueError("unexpected montage attack")
        frames = 0
        for i in range(22):
            self.choice("montage_round", "montage_part", i, (i,), i < len(parts), witness)
            if i == len(parts):
                break
            marker, duration = parts[i]
            self.choice("montage_round", "montage_marker", i, (i,), bool(marker), witness)
            if marker:
                self.choice("montage_round", "montage_half", 2*i, (0,), half == 0, witness)
            if not 0 <= duration <= 10:
                raise ValueError("unexpected montage duration")
            for tick in range(min(duration+1, 10)):
                self.choice("montage_round", "montage_tick", i*10+tick, (i, tick), tick < duration, witness)
                if tick < duration:
                    self.expect(f"frame {i}")
                    frames += 1
            self.choice("montage_round", "montage_half", 2*i+1, (1,), half == 1, witness)
            if half:
                last = i == markers[-1]
                self.choice("montage_round", "montage_last_marker", i, (i,), last, witness)
                if last:
                    break
        self.rounds.append(dict(case=witness, unit=unit, half=half, parts=min(i+1, len(parts)), frames=frames))

    def montage(self, table):
        for number, (first, second, scene) in enumerate(table):
            for value in (2, 3):
                self.expect(f"pair {first} {second} {scene} {value}")
                for half, unit in enumerate((first, second)):
                    witness = ("montage", number, value, half)
                    extra = value % 100 < 3
                    self.choice("ending", "montage_rng", 2*number+half, (3,), extra, witness)
                    # 第二侧仍抽一次，两条出口均只播放一轮。
                    for step in range(2 if not half and extra else 1):
                        self.montage_round(unit, half, (*witness, step))
                self.expect("draws 2")

    def isolated(self):
        for i in range(3):
            for stage in (30, 26):
                self.expect(f"isolated {stage}")
                self.choice("ending", "stage", i, (26,), stage == 26, ("isolated", stage))
        for count in (0, 1):
            self.expect(f"isolated {count}")
            self.choice("credits", "roster_count", 0, (0,), count > 0, ("isolated", count))
        for outer in range(31, -1, -1):
            if outer:
                for count in (outer, outer+1):
                    self.expect(f"isolated {count}")
                    self.choice("credits", "roster_count", 32-outer, (outer,), count > outer,
                                ("isolated", count))
            for skip in (0, 1):
                self.expect(f"isolated {skip}")
                self.choice("credits", "credits_skip", 31-outer, (), bool(skip), ("isolated", skip))

    def finish(self):
        self.expect("done")
        if next(self.rows, None) is not None:
            raise ValueError("extra ending data")

    def summary(self):
        self.finish()
        groups = defaultdict(Counter)
        rows = []
        for (name, node, port), evidence in self.edges.items():
            kind = evidence[0]["kind"] if evidence else "not_observed"
            groups[name][kind] += 1
            rows.append(dict(flow=name, node=node, port=port, evidence=evidence))
        return dict(scope="Fast scene subgraphs, controlled inputs and isolated choices. No clock or full ending parity.",
                    groups=groups, cards=self.cards, rounds=self.rounds, lines=self.line, exits=rows)


def analyze(rows, table, inputs, data):
    from functools import lru_cache

    @lru_cache(None)
    def clip(unit):
        parts, header = figani_parts(data, unit*3+1)
        if not parts:
            raise ValueError(f"empty FIGANI clip {unit}")
        # 人物卡只读出场段。两侧交锋才要求整个片段不分段。
        return [(p["marker"], p["duration"]) for p in parts], header["intro"], header["split"]

    _, routes, decisions = inventory()
    check = EndingCheck(rows, routes, decisions, clip)
    check.expect("field result query: stage=0 result=0 caller=status actor=0")
    for stage, roster, budget, _ in inputs:
        check.credits(stage, roster, budget)
    check.montage(table)
    check.isolated()
    return check.summary()


def intro_lengths(data):
    """只用原版头部确定出场段上界，不能据此断言人物可加入名册。"""
    lengths, invalid = {}, []
    for unit in range(128):
        raw = archive_entry(data, 3*unit+1)
        if raw == b"\0\0\x0a" or (len(raw) >= 8 and raw[2] > raw[0]):
            invalid.append(unit)
            continue
        if len(raw) < 8 or not raw[0] or len(raw) < 8+4*raw[0]:
            raise ValueError(f"invalid attack header {unit}")
        lengths[unit] = raw[2]
    return lengths, invalid


def intro_gaps(summary, routes, lengths):
    """仅补给定两份名册未命中、其他原始资源允许到达的出口。"""
    for row in summary["exits"]:
        if row["evidence"] or row["flow"] == PREFIX+"montage_round":
            continue
        name = row["flow"]
        node = routes[name][2][row["node"]]
        if name != PREFIX+"card_first" or node["op"] != "branch_cin_credits_part":
            raise ValueError(f"unexpected uncovered ending branch: {row}")
        part, = node["args"]
        # 分支沿出场段从零递增。到达首个失败判断后，不会再进入后面的判断。
        for unit, count in lengths.items():
            if part <= count and (row["port"] == "yes") == (part < count):
                yield unit, part, count
                break


def check_intro_gaps(summary, data, folder, probe, receipt, recheck):
    _, routes, decisions = inventory()
    lengths, invalid = intro_lengths(data)
    plan = list(intro_gaps(summary, routes, lengths))
    if plan:
        requests = "".join(f"{unit} {part}\n" for unit, part, _ in plan).encode("ascii")
        rows, digest = capture(folder, probe, requests, dict(parent=receipt), recheck, extra=True)
        check = EndingCheck(rows, routes, decisions, None)
        check.expect("field result query: stage=0 result=0 caller=status actor=0")
        for unit, part, count in plan:
            check.expect(f"intro {unit} {part}")
            check.choice("card_first", "credits_part", part, (part,), part < count,
                         ("isolated", unit, part, count))
        check.finish()
        summary["intro_receipt"] = digest
        for row in summary["exits"]:
            edge = (row["flow"], row["node"], row["port"])
            if check.edges[edge]:
                if row["evidence"]:
                    raise ValueError("repeated credit branch")
                row["evidence"] = check.edges[edge]
                counts = summary["groups"][row["flow"]]
                counts["not_observed"] -= 1
                counts["isolated"] = counts.get("isolated", 0)+1
    if list(intro_gaps(summary, routes, lengths)):
        raise ValueError("credit length evidence missing")
    # 未走到的出口保留明细，限定到这份介质与片尾参数表，不能写成执行通过。
    for row in summary["exits"]:
        if not row["evidence"]:
            row["limit"] = ("not selected by either half of the 20 montage pairs"
                            if row["flow"] == PREFIX+"montage_round" else "outside the usable FIGANI intro lengths")
    summary["intro"] = dict(units=len(lengths), invalid=invalid, lengths=sorted(set(lengths.values())), tests=plan)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "probe", "output"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--recheck", action="store_true", help="复用同一次探针记录")
    parser.add_argument("--intro-probe", type=Path, help="仅补查出场段时使用的探针，缺省与主探针相同")
    parser.add_argument("pairs", type=Path, nargs=2, help="第 26 和第 29 关完整结局配对")
    args = parser.parse_args()
    exe, figani = ORIGINAL/"FD2.EXE", ORIGINAL/"FIGANI.DAT"
    binary, fixups = checked_image(exe, args.image)
    table = montage_table(exe.read_bytes(), binary)
    inputs = samples(args.pairs)
    identity = dict(executable=sha(exe), image=sha(args.image), fixups=fixups, figani=sha(figani),
                    definitions=inventory()[0], original=[s[3] for s in inputs[:2]])
    rows, receipt = capture(args.output, args.probe, payload(inputs), identity, args.recheck)
    data = figani.read_bytes()
    summary = analyze(rows, table, inputs, data)
    check_intro_gaps(summary, data, args.output/"intro", args.intro_probe or args.probe, receipt, args.recheck)
    print(json.dumps(dict(receipt=receipt, **summary), indent=2))


if __name__ == "__main__":
    main()
