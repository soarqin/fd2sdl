"""把 FD2 测试进程走过的出口对回三份冷定义。执行记录、画面一致与原版签核分开。"""
import argparse
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path

from audit_fd2_checkpoints import ROOT, flow_scope, load_json, sha

PORTS = ("next", "yes", "no", "cancel", "ack", "text_ready", "slot", "error")
CALLERS = {"stage": {"scene_flow_run_nodes", "run_stage_logic", "fd2_field_game_result_query_flow"},
           "common_event": {"common_event_advance"}, "preparation": {"prepare_service_execute"}}
MARK = "FD2FLOW\t"
# field_play_result_test.c 故意让合成的 STORY 叶失败。只能出现在该测试的 CTest 日志中。
STORY_FAILURE = MARK + "common_event_advance\ttest.result.common\tstory\tstory\t7\tfail"


def inventory(definitions_root=ROOT):
    files, routes, decisions = {}, {}, {}
    for domain in CALLERS:
        file = definitions_root / f"data/static/fd2/flows/{domain}.json"
        files[domain] = sha(file)
        data = load_json(file)
        for flow in data["flows"]:
            key = flow["id"]
            if key in routes:
                raise ValueError("duplicate flow name")
            routes[key] = domain, key, {n["id"]: n for n in flow["nodes"]}
            for branch in flow_scope(flow)["decisions"]:
                for port, target in branch["exits"].items():
                    decisions[key, branch["node"], port] = (domain, branch["operation"], target)
        for name, target in data["bindings"].items():
            if name in routes or routes[target][0] != domain:
                raise ValueError("duplicate or cross-domain binding")
            routes[name] = routes[target]
    return files, routes, decisions


def parse(line, routes):
    if MARK not in line:
        return None
    caller, name, node, op, number, target = line.split(MARK, 1)[1].rstrip("\r\n").split("\t")
    domain, key, nodes = routes[name]
    if caller not in CALLERS[domain] or number not in tuple(map(str, range(len(PORTS)))):
        raise ValueError("预检、未知调用点或非法端口")
    port = PORTS[int(number)]
    actual = nodes[node]
    if actual["op"] != op or actual["on"].get(port) != target:
        raise ValueError("所选出口与冷定义不符")
    return (key, node, port), (name, caller)


def window_log(folder, game, digest):
    """共用实窗和逐关回放都把游戏输出重定向到各自的 game.log。"""
    report = folder / "report.json"
    log = folder / "game.log"
    session = load_json(report)
    proc, = session["processes"]
    if (session["kind"] != "sdl" or not session["collected"] or not session["original_unchanged"] or
            session["exe_sha256"] != digest or proc["settings_identity"] != "none" or
            proc["command"] != [str(game), "--no-config"] or Path(proc["log"]) != log or
            not proc["cleaned"] or proc["exit_code"] != 0 or proc["forced_cleanup"] or
            log.resolve(strict=True) != log or report.resolve(strict=True) != report):
        raise ValueError(f"错误候选或未完成的实窗 {folder}")
    return log, dict(kind="window", game=digest, report=sha(report))


def capture(path, game, digest):
    pair = load_json(path)
    log, scope = window_log(path.parent, game, digest)
    if (Path(pair["sdl"]["directory"]) != path.parent or
            pair["sdl"]["report_sha256"] != scope["report"]):
        raise ValueError(f"错误候选或未完成的回放 {path}")
    scope.update(kind="stage", pair=sha(path), reference=pair["original"]["directory"],
                 pair_equal=pair.get("pair_equal"))
    return log, scope


def audit(sources, *, definitions_root=ROOT):
    files, routes, decisions = inventory(definitions_root)
    hits, errors, logs, fixtures = defaultdict(set), set(), [], []
    for path, scope in sources:
        raw = path.read_bytes()
        rows = set()
        result_prefix = None
        for line in raw.decode("utf-8-sig", errors="replace").splitlines():
            number, separator, command = line.partition(": Test command: ")
            if separator and number.isdecimal() and scope["kind"] == "log":
                program = command.replace("\\", "/").strip('"').rsplit("/", 1)[-1]
                result_prefix = number+": " if program in ("fd2_field_play_result_test.exe",
                                                            "fd2_field_play_result_test") else None
            if result_prefix and line == result_prefix + STORY_FAILURE:
                fixtures.append(dict(log=len(logs), test="field_play_result", edge=STORY_FAILURE))
                continue
            found = parse(line, routes)
            if found is None:
                continue
            edge, where = found
            if edge[2] == "error":
                errors.add((*edge, *where, len(logs)))
            elif edge not in decisions:
                raise ValueError(f"unregistered branch {edge}")
            else:
                hits[edge].add((*where, len(logs)))
                rows.add(edge)
        logs.append(dict(path=str(path), sha256=sha256(raw).hexdigest(), choices=len(rows), **scope))
    if not logs or not hits or len({row["path"] for row in logs}) != len(logs):
        raise ValueError("日志为空、没有分支记录或文件重复")
    total = Counter(v[0] for v in decisions.values())
    covered = Counter(decisions[k][0] for k in hits)
    entries = []
    for (key, node, port), (domain, op, target) in decisions.items():
        entries.append(dict(domain=domain, flow=key, node=node, operation=op, port=port, target=target,
                            evidence=[dict(binding=b, caller=c, log=i) for b,c,i in sorted(hits[key,node,port])]))
    return dict(definitions=files, logs=logs, summary={k: dict(total=n, observed=covered[k], missing=n-covered[k])
                for k,n in total.items()}, choices=entries, errors=sorted(errors),
                fixtures=fixtures, scope="process-level branch choices, no stage or parity sign-off")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--log", type=Path, action="append", default=[])
    parser.add_argument("--window", type=Path, action="append", default=[],
                        help="共用 SDL 实窗的回执目录，可多次指定")
    parser.add_argument("--replays", type=Path)
    parser.add_argument("--game", type=Path)
    parser.add_argument("--definitions-root", type=Path, default=ROOT,
                        help="与日志候选匹配的源码根目录，读取其 data/static/fd2/flows")
    args = parser.parse_args()
    if bool(args.replays or args.window) != bool(args.game):
        parser.error("use --game with --window or --replays")
    sources = [(p.resolve(strict=True), dict(kind="log")) for p in args.log]
    if args.game:
        game = args.game.resolve(strict=True)
        digest = sha(game)
        sources.extend(window_log(p.resolve(strict=True), game, digest) for p in args.window)
    if args.replays:
        pairs = sorted(args.replays.resolve(strict=True).rglob("pair.json"))
        if not pairs:
            parser.error("no stage replay pairs")
        sources.extend(capture(p, game, digest) for p in pairs)
    print(json.dumps(audit(sources, definitions_root=args.definitions_root), ensure_ascii=True, indent=2))


if __name__ == "__main__":
    main()
