"""在项目内重跑已登记的原版指令对照，按游戏合并取指地址和字节区间。"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
from struct import unpack_from
import subprocess
import sys
import tempfile
import time

from original_cases import fd2_cases, fdps_cases, media_cases
from original_trace import ROOT, digest, original

ARTIFACTS = ROOT / "build/test-artifacts"
ADDITIONS = {"fd2-callbacks", "fd2-stage-prefixes", "fdps-callbacks", "fdps-grid", "fdps-fallen"}
TABLES = {"fd2": {"result": (0x51b19, 30), "event": (0x51b91, 85), "unused": (0x51b91+85*4, 5),
                  "entry": (0x51d71, 30), "victory": (0x51de9, 30)},
          "fdps": {"event": (0x601c4, 50), "result": (0x6028c, 30), "victory": (0x60304, 30)}}


def footprints(trace, identity):
    if trace["identity"] != identity or not trace["instructions"] or trace["starts"] <= 0:
        raise ValueError("empty trace or wrong executable")
    pcs, covered = set(), set()
    base = identity["base"]
    for pc, size in trace["instructions"]:
        if (not 1 <= size <= 15 or pc < base or pc + size > base + identity["size"] or pc in pcs):
            raise ValueError(f"invalid original instruction {pc:#x}+{size}")
        pcs.add(pc)
        covered.update(range(pc, pc + size))
    return pcs, covered


def summarize(identity, cases, tables=None):
    """同一指令被多个关卡执行、相邻入口共享尾部时只记一次。"""
    pcs, covered = set(), set()
    rows = {}
    old_pcs, old_span = set(), set()
    for name in sorted(cases, key=lambda key: key in ADDITIONS):
        receipt = cases[name]
        row = rows[name] = dict(status=receipt["status"], added=name in ADDITIONS)
        if receipt["status"] != "passed":
            continue
        if "trace_sha256" in receipt:
            row.update(trace_sha256=receipt["trace_sha256"], log_sha256=receipt["log_sha256"])
        addresses, span = footprints(receipt["trace"], identity)
        row.update(instructions=len(addresses), code_bytes=len(span),
                   new_instructions=len(addresses - pcs), new_bytes=len(span - covered))
        pcs.update(addresses)
        covered.update(span)
        if name not in ADDITIONS:
            old_pcs.update(addresses)
            old_span.update(span)
    entries = {}
    for label, targets in (tables or {}).items():
        entries[label] = dict(slots=len(targets), distinct=len(set(targets)),
                              previous=len(set(targets) & old_pcs), hit=len(set(targets) & pcs),
                              missing=[i for i, pc in enumerate(targets) if pc not in pcs])
    return dict(identity=identity, cases=rows, instructions=len(pcs), code_bytes=len(covered),
                baseline_instructions=len(old_pcs), baseline_bytes=len(old_span),
                new_instructions=len(pcs - old_pcs), new_bytes=len(covered - old_span),
                entry_tables=entries,
                passed=sum(c["status"] == "passed" for c in rows.values()), total=len(rows))


def run_case(work, exe, identity, name, command):
    folder = work / name
    folder.mkdir()
    trace = folder / "trace.json"
    log = folder / "output.log"
    cmd = [sys.executable, "-B", str(ROOT / "tools/original_trace.py"), identity["game"],
           str(exe), str(trace), *map(str, command)]
    env = dict(os.environ, FD2SDL_CONFIG="none", FDPSSDL_CONFIG="none",
               TMP=str(folder), TEMP=str(folder), TMPDIR=str(folder), PYTHONUTF8="1")
    record = dict(command=cmd, status="failed", tracer_sha256=digest(ROOT / "tools/original_trace.py"),
                  inputs={str(arg): digest(ROOT / arg) for arg in command
                          if isinstance(arg, (str, Path)) and (ROOT / arg).is_file()})
    started = time.monotonic()
    try:
        with log.open("xb") as out:
            result = subprocess.run(cmd, cwd=ROOT, env=env, stdin=subprocess.DEVNULL, stdout=out,
                                    stderr=subprocess.STDOUT, timeout=900)
        record["exit_code"] = result.returncode
        result.check_returncode()
        data = json.loads(trace.read_bytes())
        pcs, _ = footprints(data, identity)
        record.update(status="passed", trace_sha256=digest(trace))
        print(f"{name}: {len(pcs)} instructions", flush=True)
    except (subprocess.SubprocessError, OSError, ValueError, KeyError) as exc:
        record["error"] = str(exc)
        print(f"{name}: FAILED {log}", flush=True)
    record.update(seconds=round(time.monotonic() - started, 3), log_sha256=digest(log))
    (folder / "case.json").write_text(json.dumps(record, indent=2), encoding="utf-8")
    if record["status"] == "passed":
        record["trace"] = data
    return record


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, required=True, help="directory containing the C probes")
    parser.add_argument("--fdps", type=Path, default=ROOT/"original_game/fdps", help="original installation")
    parser.add_argument("--reference", type=Path, default=ARTIFACTS/"dosbox-reference")
    parser.add_argument("--runs", type=Path, default=ARTIFACTS/"runs")
    parser.add_argument("--case", action="append", help="fd2-results, fdps-unit_inspect, ...")
    parser.add_argument("--from-media", action="store_true",help="use original media without archived captures")
    parser.add_argument("--jobs", type=int, default=1)
    args = parser.parse_args()
    saved = ROOT / "original_game"
    parent = ARTIFACTS / "runs"
    if parent.resolve() != parent or any(parent.is_relative_to(p.resolve()) for p in
                                         (saved, args.fdps, args.reference)):
        raise ValueError("unsafe test artifact directory")
    parent.mkdir(exist_ok=True, parents=True)
    work = Path(tempfile.mkdtemp(prefix="coverage-", dir=parent))
    print(work, flush=True)
    with tempfile.TemporaryDirectory(dir=work) as temp:
        return execute(args, saved, work, Path(temp))


def execute(args, saved, work, scratch):
    image = scratch / "fd2_le_relocated_relbase.bin"
    install, reference = args.fdps.resolve(), args.reference.resolve()
    runs = args.runs.resolve()
    if args.from_media:
        # 这些路径仅在枚举用例时标出依赖实录的命令，不能与当前工作目录的输出相交。
        reference, runs = scratch/"absent-recordings", scratch/"absent-pairs"
    games = {"fd2": (saved / "FD2.EXE", fd2_cases(args.bin.resolve(), image, reference / "fd2",
                                                   runs, work)),
             "fdps": (install / "FDPS.EXE", fdps_cases(install, reference / "fdps", scratch,
                                                        args.bin.resolve(), runs))}
    report = {}
    tables = {}
    pending = {}
    wanted = set(args.case or [])
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for game, (exe, commands) in games.items():
            if args.case and not any(c.startswith(game + "-") for c in wanted):
                continue
            code, identity = original(game, exe)
            tables[game] = {name: unpack_from(f"<{count}I", code, address)
                            for name, (address, count) in TABLES[game].items()}
            if game == "fd2":
                image.write_bytes(code)
            if args.from_media:
                commands = media_cases(game, commands, args.bin.resolve(), exe.parent, reference, runs)
            for key, command in commands:
                name = game + "-" + key
                if args.case and name not in wanted:
                    continue
                wanted.discard(name)
                if name in pending:
                    raise ValueError("duplicate case: " + name)
                pending[name] = pool.submit(run_case, work, exe, identity, name, command)
            report[game] = identity
    if wanted:
        raise ValueError(f"unknown coverage cases: {sorted(wanted)}")
    for game, identity in report.items():
        results = {k: job.result() for k, job in pending.items() if k.startswith(game + "-")}
        row = report[game] = summarize(identity, results, tables[game])
        row["source"] = "media" if args.from_media else "archive"
        print(game, row["passed"], "/", row["total"], row["instructions"], "instructions",
              row["code_bytes"], "/", identity["size"], "object 1 bytes")
    (work / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    failed = any(row["total"] != row["passed"] for row in report.values())
    if not args.case and not args.from_media:
        for game, row in report.items():
            for label, table in row["entry_tables"].items():
                if table["missing"]:
                    print(game, label, "unobserved slots", table["missing"])
                    failed = True
    return int(failed)


if __name__ == "__main__":
    sys.exit(main())
