"""从审计引用的取指文件重建离线复核包。只包含地址、长度、摘要和比较结果。"""

import argparse
from hashlib import sha256
import json
from pathlib import Path
from struct import iter_unpack, unpack_from
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED
import zlib


def checksum(raw):
    return sha256(raw).hexdigest()


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def verify(path):
    """只依赖 Python 标准库。不解压文件，不执行包内代码。"""
    with ZipFile(path) as archive:

        def read(name):
            return json.loads(archive.read(name))

        sums = read("checksums.json")
        check(sorted(archive.namelist()) == sorted([*sums, "checksums.json"]), "unlisted files")
        for name, h in sums.items():
            check(checksum(archive.read(name)) == h, name)
        summary = read("summary.json")
        if "comparison.json" in sums:
            comparisons = read("comparison.json")
            check(comparisons["audit"] == sums["summary.json"] and comparisons["rows"], "wrong comparison")
            for row in comparisons["rows"]:
                key = row["receipt"]
                case = summary[key.split("-")[0]]["cases"][key]
                check(row["passed"] and row["source"] == case["report_sha256"], key)
        for game, record in summary.items():
            identity = record["identity"]
            first = identity["base"]
            limit = first + identity["size"]
            guest, legacy, compact = {}, {}, {}

            def add(dest, pc, n):
                check(
                    1 <= n <= 15 and first <= pc < pc + n <= limit and dest.setdefault(pc, n) == n,
                    "invalid instruction",
                )

            for case, r in record["cases"].items():
                path = "guest/" + case + ".z"
                check(sums[path] == r["trace_sha256"], case)
                count = total = last = 0
                for pc, n, hits in iter_unpack("<IBI", zlib.decompress(archive.read(path))):
                    check(pc > last and hits > 0, case)
                    last = pc
                    total += hits
                    count += 1
                    add(guest, pc, n)
                    if case in record["compact"]:
                        compact[pc] = n
                check(count == r["instructions"] and total == r["fetches"], case)
            check(guest and compact == guest, "incomplete compact set")
            for case, h in record["legacy_traces"].items():
                path = "local/" + case + ".json"
                trace = read(path)
                check(sums[path] == h and trace["identity"] == identity and trace["starts"] > 0, case)
                for pc, n in trace["instructions"]:
                    add(legacy, pc, n)
                    check(guest.get(pc, n) == n, "conflicting lengths")
            for kind, pcs in (("guest", guest), ("legacy", legacy), ("merged", guest | legacy)):
                row = record[kind]
                covered = {x for pc, n in pcs.items() for x in range(pc, pc + n)}
                check((len(pcs), len(covered)) == (row["instructions"], row["code_bytes"]), "wrong totals")
                check(
                    round(len(covered) * 100 / identity["size"], 3) == row["object_percent"],
                    "wrong percentage",
                )
                for name, targets in read(game + "-tables.json").items():
                    group = row["tables"][name]
                    check(
                        group["missing"] == [i for i, pc in enumerate(targets) if pc not in pcs]
                        and group["hit"] == len(set(targets) & pcs.keys()),
                        "dispatch mismatch",
                    )
                if "ida" in row:
                    ins = dict(read(game + "-ida.json"))
                    boundary = int(row["ida"]["boundary"], 16)
                    for part in ("before_runtime", "from_runtime"):
                        selected = {a for a in ins if (a < boundary) == (part == "before_runtime")}
                        hit = selected & pcs.keys()
                        segment = row["ida"][part]
                        check(
                            len(hit) == segment["hit"]
                            and len(selected) == segment["total"]
                            and sum(ins[p] for p in hit) == segment["bytes_hit"]
                            and sum(ins[p] for p in selected) == segment["bytes_total"],
                            "IDA mismatch",
                        )
                print(game, kind, len(pcs), "PCs", len(covered), "/", identity["size"], "bytes")


def build(args):
    from report import ROOT, WORK, REFERENCES, TABLES, original

    check(WORK.resolve() == WORK and args.audit.resolve().is_relative_to(WORK), "unexpected work directory")
    report = (args.audit / "summary.json").read_bytes()
    summary = json.loads(report)
    sources = REFERENCES.with_name("recovered-pc") if args.recovered else REFERENCES
    dest = Path(tempfile.mkdtemp(dir=WORK, prefix="bundle-")) / "coverage.zip"
    sums = {}
    with ZipFile(dest, "x", ZIP_DEFLATED) as archive:

        def add(name, data):
            check(
                Path(name).name and ".." not in name and "\\" not in name and not name.startswith("/"), name
            )
            archive.writestr(name, data)
            sums[name] = checksum(data)

        add("summary.json", report)
        add("bundle.py", Path(__file__).read_bytes())
        if args.comparison:
            add("comparison.json", (args.comparison / "comparison.json").read_bytes())
        for game, row in summary.items():
            exe = ROOT / "original_game/FD2.EXE" if game == "fd2" else args.fdps / "FDPS.EXE"
            image, identity = original(game, exe)
            check(identity == row["identity"], "changed executable")
            tables = {name: unpack_from(f"<{n}I", image, va) for name, (va, n) in TABLES[game].items()}
            add(game + "-tables.json", json.dumps(tables).encode())
            if "ida" in row["guest"]:
                check(args.ida is not None, "supply --ida from the audit")
                static = json.loads((args.ida / (game + "-code.json")).read_bytes())
                add(game + "-ida.json", json.dumps(static["ins"]).encode())
            for case, info in row["cases"].items():
                check(Path(case).name == case, case)
                folder = sources / case
                check(checksum((folder / "report.json").read_bytes()) == info["report_sha256"], case)
                add("guest/" + case + ".z", (folder / "pc.z").read_bytes())
            for case, h in row["legacy_traces"].items():
                check(Path(case).name == case, case)
                for folder in reversed(args.legacy):
                    path = folder / case / "trace.json"
                    if path.exists() and checksum(path.read_bytes()) == h:
                        add("local/" + case + ".json", path.read_bytes())
                        break
                else:
                    raise ValueError(f"missing --legacy directory for {case}")
        archive.writestr("checksums.json", json.dumps(sums, indent=2))
    verify(dest)
    print(dest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--verify", type=Path)
    mode.add_argument("--audit", type=Path)
    parser.add_argument("--legacy", type=Path, action="append", default=[])
    parser.add_argument("--fdps", type=Path, default=Path("original_game/fdps"))
    parser.add_argument("--comparison", type=Path)
    parser.add_argument("--ida", type=Path)
    parser.add_argument("--recovered", action="store_true")
    args = parser.parse_args()
    if args.verify:
        verify(args.verify)
    else:
        build(args)
