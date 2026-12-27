"""在另一进程从原 EXE、逐例凭据及压缩取指表重新计算去重后的机器码覆盖。"""

import argparse
from functools import lru_cache
from hashlib import sha256
import json
import os
from pathlib import Path
from struct import iter_unpack, unpack_from
import sys
import tempfile
import zlib

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/platform")]
from fd2_save_checks import META, decode_save
from fdps.check_le import read_model, relocate
from original_coverage import TABLES, footprints
from original_trace import digest, original
from title_replay import TITLE_HASHES

BASE = 0x10000
ART = ROOT / "build/test-artifacts"
WORK = ART / "runs/original-pc"
REFERENCES = ART / "dosbox-reference/guest-pc"
# 第一段连续运行库函数的起点。仅用于定位缺口，不能据此认定后面的所有字节都是库或死代码。
# FD2 watcom_stack_check -> malloc；FDPS abs -> j___delay -> malloc。
LIBRARY_START = {"fd2": 0x3702F, "fdps": 0x3D364}


def checksum(data):
    return sha256(data).hexdigest()


def check(ok, message):
    if not ok:
        raise ValueError(message)


def read(path):
    return json.loads(path.read_bytes())


def local(path):
    if os.name == "nt" and path.startswith("/mnt/"):
        return Path(path[5] + ":" + path[6:])
    return Path(path)


@lru_cache(maxsize=None)
def asset(path):
    return digest(path)


def bits(pcs, size):
    # 位图保留指令起点，字节覆盖另作并集。共享尾部和重叠解码均不会重复记字节。
    data = bytearray((size + 7) // 8)
    for address in pcs:
        offset = address - BASE
        data[offset // 8] |= 1 << (offset % 8)
    return int.from_bytes(data, "little")


def compact(groups):
    """贪心选择能重现本批全部取指地址的路线，再删去组合后冗余的路线。"""
    remaining = 0
    for mask in groups.values():
        remaining |= mask
    chosen = []
    while remaining:
        key = max(groups, key=lambda k: (remaining & groups[k]).bit_count())
        remaining &= ~groups[key]
        chosen.append(key)
    for key in reversed(chosen[:]):
        unique = groups[key]
        for other in chosen:
            if other != key:
                unique &= ~groups[other]
        if not unique:
            chosen.remove(key)
    return chosen


def partition(instructions, hits, boundary):
    result = {}
    for name, part in (
        ("before_runtime", {pc for pc in instructions if pc < boundary}),
        ("from_runtime", {pc for pc in instructions if pc >= boundary}),
    ):
        observed = part & hits
        covered = sum(instructions[x] for x in observed)
        total = sum(instructions[x] for x in part)
        check(total > 0, "empty IDA partition")
        result[name] = dict(
            hit=len(observed),
            total=len(part),
            bytes_hit=covered,
            bytes_total=total,
            percent=round(100 * len(observed) / len(part), 3),
            byte_percent=round(100 * covered / total, 3),
        )
    return result


def waiting_for_disc(folder, record):
    # 实录中「请放入 Disk 1」提示框的内区，剔除背景和闪烁箭头。
    from PIL import Image

    if "FDPS2.cue" not in record["scenario"]["media"] or record["scenario"]["menu"] != "continue":
        return False
    if record["loaded"]["state"][0] >= 18:
        return False
    for frame in record["frames"][1:]:
        with Image.open(folder / frame["file"]) as png:
            crop = png.convert("RGB").crop((48, 129, 268, 183))
            if checksum(crop.tobytes()) == "f06630154d4aae20a3636aa48419236c8d3a5f7cce3e643dc0df5b80eaaef0bc":
                return True
    return False


class Audit:
    def __init__(self, name, home, binary):
        import capstone

        self.name, self.home = name, home.resolve()
        exe = home / (name.upper() + ".EXE")
        self.image, self.identity = original(name, exe)
        self.le, self.objects, _, self.raw, self.fix = read_model(exe.read_bytes())
        self.size = self.identity["size"]
        self.binary = digest(binary)
        self.observer = digest(Path(__file__).with_name("trace.inc"))
        self.engine = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_32)
        self.lengths = {}
        self.unwritten = {}
        if name == "fd2":
            self.required = read(ROOT / "docs/formats/original-reference.json")["files"]
        else:
            self.discs = read(ROOT / "docs/fdps/reference-identity.json")
            self.required = self.discs["installation"]

    def instruction(self, pc, size):
        if pc not in self.lengths:
            check(
                BASE <= pc < pc + size <= BASE + self.size and 1 <= size <= 15, f"invalid instruction {pc:#x}"
            )
            item = next(self.engine.disasm_lite(self.image[pc : pc + 15], pc, 1), None)
            check(item and item[1] == size, f"decode mismatch at {pc:#x}")
            self.lengths[pc] = size
        check(size == self.lengths[pc], f"conflicting sizes at {pc:#x}")

    @lru_cache(maxsize=None)
    def runtime(self, bases, cs, ds):
        check(len(bases) == 3 and cs and ds, "missing runtime mapping")
        spans = sorted((p, p + o.vsize) for p, o in zip(bases, self.objects, strict=True))
        check(
            spans[0][0] >= BASE
            and spans[-1][1] <= 0x1000000
            and all(a[1] <= b[0] for a, b in zip(spans, spans[1:])),
            "invalid runtime bases",
        )
        code = relocate(self.raw, self.fix, dict(enumerate(bases, 1)), ds)
        return checksum(code[BASE : BASE + self.size])

    def sources(self, cfg, folder):
        check(
            cfg["exe"] == self.identity
            and cfg["game"] == self.name
            and cfg["emulator"] == self.binary
            and cfg["observer"] == self.observer,
            "different probe or game",
        )
        check(cfg["protocol"] == 1 and "core=normal\n" in cfg["config"], "unknown capture protocol")
        key = checksum(json.dumps(cfg, sort_keys=True).encode())[:16]
        check(folder.name == f"{self.name}-{cfg['name']}-{key}", "incorrect scenario identity")
        required = {k: v["sha256"] for k, v in self.required.items()}
        if self.name == "fdps":
            base_save = required.pop("FDE.SAV")
            if not (isinstance(cfg["source"], dict) and "recipe" in cfg["source"]):
                check(asset(self.home / "FDE.SAV") == base_save, "wrong base save")
            (disc,) = [i for i in ("1", "2") if f'FDPS{i}.cue" -t iso' in cfg["config"]]
            for ext in ("cue", "bin"):
                required[f"FDPS{disc}.{ext}"] = self.discs["disc"][disc][ext]["sha256"]
        check(required.items() <= cfg["media"].items(), "reference files missing or changed")
        for name, h in cfg["media"].items():
            check(Path(name).name == name, "invalid media name")
            base = (
                self.home / "CD"
                if name.lower().endswith((".cue", ".bin")) and name.startswith("FDPS")
                else self.home
            )
            check(asset(base / name) == h, f"wrong media {name}")
        fixture = folder / "fixture.sav"
        plain = decode_save(fixture)
        check(digest(fixture) == cfg["fixture_sha256"], "wrong fixture")
        src = cfg["source"]
        if isinstance(src, str):
            check(asset(local(src)) == cfg["fixture_sha256"], "archived fixture mismatch")
        elif "recipe" in src:
            from recover import inputs, rebuild, recipe_path, route

            check(
                src["recipe"] == cfg["name"] and digest(recipe_path(self.name)) == src["sha256"],
                "different recovery recipe",
            )
            check(
                checksum(rebuild(self.name, self.home, cfg["name"])) == cfg["fixture_sha256"],
                "reconstructed fixture differs from the media",
            )
            case = inputs(self.name, self.home)[1][cfg["name"]]
            check(
                cfg["menu"] == case.get("menu", "continue")
                and cfg["route"] == route(case["keys"])
                and cfg["required"] == [int(pc, 16) for pc in case.get("require", [])]
                and cfg.get("field_snapshots", False) == case.get("field", False)
                and f"cycles=fixed {case['cycles']}\n" in cfg["config"]
                and ("DAY.COM" in cfg["config"]) == case.get("bonus", False)
                and (self.name != "fdps" or int(disc) == case["disc"]),
                "input recipe mismatch",
            )
        else:
            path = local(src["file"])
            check(asset(path) == src["sha256"], "save source mismatch")
            if "donor_sha256" in src:
                check(asset(self.home / "FD2.SAV") == src["donor_sha256"], "donor mismatch")
            patched = bytearray(decode_save(path))
            for i, a, b in src["edits"]:
                check(0 <= i < len(patched) - 4 and patched[i] == a and a != b, "invalid fixture edit")
                patched[i] = b
            check(patched[:-4] == plain[:-4], "unexplained changes to original save")
        return plain

    def guest(self, folder):
        from PIL import Image

        record = read(folder / "report.json")
        cfg = record["scenario"]
        check(
            record["complete"]
            and record["stopped"] == 0
            and record.get("exit_code", 0) == 0
            and record["pid"] > 0,
            "incomplete guest",
        )
        plain = self.sources(cfg, folder)
        m = record["mapping"]
        check(m["code_sha256"] == self.runtime(tuple(m["bases"]), m["cs"], m["ds"]), "LE program mismatch")
        files = record["files"]
        frames = record["frames"]
        check(
            {"fixture.sav", "pc.z", "guest.log", "title.png", "ready.png", "end.png"} <= files.keys(),
            "incomplete evidence",
        )
        for file, h in files.items():
            p = folder / file
            check(p.resolve() == p and p.parent == folder and digest(p) == h, f"bad capture file {file}")
        if "result.sav" in files:
            decode_save(folder / "result.sav")
        check(
            [frames[0]["name"], frames[1]["name"], frames[-1]["name"]] == ["title", "ready", "end"]
            and len({f["vga"] for f in frames[1:]}) > 1
            and frames[1]["unique"] < frames[-1]["unique"],
            "unconfirmed response",
        )
        with Image.open(folder / "title.png") as png:
            check(
                png.size == (320, 200)
                and checksum(png.convert("RGBA").tobytes())
                == TITLE_HASHES["fd2" if self.name == "fd2" else "with-save"][0],
                "unexpected title",
            )
        if cfg["menu"] == "continue":
            state = record["loaded"]["state"]
            check(
                state[:3] == [plain[META + 2], plain[META], plain[META + 1]]
                and state == frames[1]["state"]
                and len(record["loaded"]["actor_sha256"]) == 64,
                "incorrect loaded units",
            )
        if cfg.get("field_snapshots"):
            initial, *_, final = record["field"]
            check(
                checksum(bytes.fromhex(initial["actors"])) == record["loaded"]["actor_sha256"]
                and final["ms"] == frames[-1]["ms"],
                "invalid field snapshots",
            )
            for snap in record["field"]:
                check(
                    len(bytes.fromhex(snap["actors"])) == 80 * snap["count"]
                    and len(bytes.fromhex(snap["flags"])) == 32,
                    "invalid field data",
                )
        actions = record["actions"]
        entry = self.le.entry_eip + BASE
        check(actions[0][3:5] == [m["entry_ms"], entry], "wrong Watcom entry")
        tick, previous = 1, 0
        samples = {}
        for start, key, ms, end, trigger, count in actions:
            check(
                tick == start
                and 0 < end - start <= ms
                and count >= previous
                and (trigger or end == start + ms),
                "invalid input timeline",
            )
            tick, previous = end, count
            samples[tick] = count
        for frame in frames:
            check(
                frame["unique"] == samples[frame["ms"]] and files[frame["file"]] == frame["sha256"],
                "missing frame or conflicting instruction counter",
            )
        trace = record["trace"]
        check(files["pc.z"] == trace["sha256"], "incorrect PC file")
        hits, total, last = set(), 0, 0
        stream = zlib.decompress((folder / "pc.z").read_bytes())
        for pc, size, count in iter_unpack("<IBI", stream):
            check(pc > last and count > 0, "unsorted or empty hit")
            self.instruction(pc, size)
            hits.add(pc)
            last = pc
            total += count
        check(
            total == trace["sampled"]
            and len(hits) == trace["unique"] == previous
            and set([entry, *cfg["required"]]) <= hits,
            "handler or PC trace mismatch",
        )
        return hits, dict(
            report_sha256=digest(folder / "report.json"),
            trace_sha256=trace["sha256"],
            instructions=len(hits),
            fetches=total,
            guest_ms=tick,
            fixture=cfg["fixture_sha256"],
            initial=frames[1]["state"][:3],
            final=frames[-1]["state"][:3],
        )

    def previous(self, directories):
        # 同一用例只用最后一次指定的实测，允许只重跑变更涉及的探针。
        selected = {}
        for directory in directories:
            by_game = read(directory / "summary.json")
            check(bool(by_game) and by_game.keys() <= {"fd2", "fdps"}, "invalid legacy input")
            if self.name not in by_game:
                continue
            summary = by_game[self.name]
            check(summary["identity"] == self.identity, "other guest executable")
            check(len(summary["cases"]) == summary["total"], "incomplete baseline")
            for name, rec in summary["cases"].items():
                check(Path(name).name == name and name.startswith(self.name + "-"), "invalid case")
                selected[name] = (directory / name, rec)
        hits, cases = set(), {}
        for name, (folder, rec) in selected.items():
            data = read(folder / "case.json")
            check(
                data["status"] == rec["status"] == "passed"
                and data["exit_code"] == 0
                and data["tracer_sha256"] == digest(ROOT / "tools/original_trace.py"),
                f"failed baseline {name}",
            )
            for path, key in (("trace.json", "trace_sha256"), ("output.log", "log_sha256")):
                check(digest(folder / path) == data[key] == rec[key], f"stale {path} in {name}")
            for filename, h in data["inputs"].items():
                p = ROOT / filename
                if p.name == "fd2_le_relocated_relbase.bin":
                    check(h == self.identity["image_sha256"], "different temporary image")
                else:
                    check(asset(p) == h, f"rerun {name}: changed input {filename}")
            trace = read(folder / "trace.json")
            check(trace.get("sources"), f"no source identities for {name}")
            for source, h in trace["sources"].items():
                check(asset(ROOT / source) == h, f"rerun {name}: changed source {source}")
            pcs, span = footprints(trace, self.identity)
            check(len(pcs) == rec["instructions"] and len(span) == rec["code_bytes"], "baseline mismatch")
            for pc, n in trace["instructions"]:
                self.instruction(pc, n)
            hits |= pcs
            cases[name] = data["trace_sha256"]
            if name in ("fdps-fallen", "fdps-media-fallen"):
                for line in (folder / "output.log").read_text(encoding="utf8").splitlines():
                    item = json.loads(line)
                    missing = item["rows"][-1].get("unwritten", {})
                    check(
                        all(offsets == list(range(40, 49)) for offsets in missing.values()),
                        "unknown unit layout",
                    )
                    self.unwritten[str(item["stage"])] = dict(offsets=missing, log_sha256=data["log_sha256"])
        return hits, cases

    def summary(self, pcs, instructions):
        covered = {i for pc in pcs for i in range(pc, pc + self.lengths[pc])}
        tables = {}
        for name, (va, n) in TABLES[self.name].items():
            targets = unpack_from(f"<{n}I", self.image, va)
            tables[name] = dict(
                slots=n,
                distinct=len(set(targets)),
                hit=len(set(targets) & pcs),
                missing=[i for i, pc in enumerate(targets) if pc not in pcs],
            )
        out = dict(
            instructions=len(pcs),
            code_bytes=len(covered),
            object_percent=round(100 * len(covered) / self.size, 3),
            missing_bytes_to_80=max(0, (4 * self.size + 4) // 5 - len(covered)),
            tables=tables,
        )
        if instructions:
            matched = instructions.keys() & pcs
            # IDA 会把 9B WAIT 与相邻的 FNxxx 合并成 Fxxx。两条取指均有证据才签收合并项。
            split = {pc for pc in matched if instructions[pc] != self.lengths[pc]}
            for pc in split:
                check(
                    self.image[pc] == 0x9B
                    and self.lengths[pc] == 1
                    and pc + 1 in pcs
                    and 0xD8 <= self.image[pc + 1] <= 0xDF
                    and self.lengths[pc + 1] + 1 == instructions[pc],
                    f"IDA length conflict at {pc:#x}",
                )
            out["ida"] = dict(
                hit=len(matched),
                total=len(instructions),
                percent=round(100 * len(matched) / len(instructions), 3),
                split_wait=len(split),
                outside=len(pcs - matched) - len(split),
                boundary=hex(LIBRARY_START[self.name]),
                **partition(instructions, matched, LIBRARY_START[self.name]),
            )
        return out

    def run(self, root, legacy, ida, output):
        cases, groups, rejected, all_pcs = {}, {}, {}, set()
        for path in sorted(root.glob(self.name + "-*")):
            record = read(path / "report.json") if (path / "report.json").exists() else {}
            if not record.get("complete"):
                rejected[path.name] = record.get("error", "incomplete")
                continue
            try:
                pcs, row = self.guest(path)
                if self.name == "fdps" and waiting_for_disc(path, record):
                    rejected[path.name] = "waiting for disc 1"
                    continue
            except Exception as e:
                raise ValueError(f"invalid evidence {path.name}: {e}") from e
            cases[path.name] = row
            groups[path.name] = bits(pcs, self.size)
            all_pcs |= pcs
        check(cases, "no guest evidence")
        previous, old = self.previous(legacy)
        static = {}
        if ida:
            db = ida / (self.name + "-code.json")
            check(
                db.with_suffix(".bin").read_bytes() == self.image[BASE : BASE + self.size],
                "different IDA code",
            )
            static = dict(read(db)["ins"])
        combined = previous | all_pcs
        for label, pcs in (("guest", all_pcs), ("merged", combined)):
            (output / f"{self.name}-{label}.tsv").write_text(
                "va\tsize\n" + "".join(f"0x{pc:x}\t{self.lengths[pc]}\n" for pc in sorted(pcs)),
                encoding="ascii",
            )
        if static:
            (output / f"{self.name}-missing.tsv").write_text(
                "va\tsize\n"
                + "".join(f"0x{pc:x}\t{static[pc]}\n" for pc in sorted(static.keys() - combined)),
                encoding="ascii",
            )
        return dict(
            identity=self.identity,
            guest=self.summary(all_pcs, static),
            legacy=self.summary(previous, static),
            merged=self.summary(combined, static),
            guest_only=len(all_pcs - previous),
            legacy_only=len(previous - all_pcs),
            compact=compact(groups),
            cases=cases,
            legacy_traces=old,
            unwritten=self.unwritten,
            excluded=rejected,
            guest_ms=sum(row["guest_ms"] for row in cases.values()),
            excluded_as_dead=0,
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, default=REFERENCES)
    parser.add_argument(
        "--complete",
        action="store_true",
        help="require the full media recipe set and all active dispatch tables",
    )
    parser.add_argument(
        "--legacy", type=Path, action="append", default=[], help="original_coverage.py output, oldest first"
    )
    parser.add_argument("--ida", type=Path, help="optional matching IDA exports")
    parser.add_argument("--fdps", type=Path, default=Path(os.getenv("FDPS_INSTALL", "/mnt/d/DOS/FDPS")))
    parser.add_argument("--binary", type=Path, default=WORK / "sources/dosbox-0.74-3/src/dosbox")
    args = parser.parse_args()
    check(
        WORK.resolve() == WORK
        and not WORK.is_relative_to(args.fdps.resolve())
        and not WORK.is_relative_to((ROOT / "original_game").resolve()),
        "unsafe output directory",
    )
    output = Path(tempfile.mkdtemp(dir=WORK, prefix="audit-"))
    summary = {}
    print(output, flush=True)
    for name, home in (("fd2", ROOT / "original_game"), ("fdps", args.fdps)):
        record = Audit(name, home, args.binary).run(args.reference.resolve(), args.legacy, args.ida, output)
        summary[name] = record
        if args.complete:
            from recover import recipe_path

            required = read(recipe_path(name))["routes"]
            covered = {key[len(name) + 1 : -17] for key in record["cases"]}
            check(not required.keys() - covered, f"{name} incomplete: {sorted(required.keys() - covered)}")
            for key, table in record["guest"]["tables"].items():
                if key != "unused":
                    check(not table["missing"], f"{name} {key}: unobserved slots {table['missing']}")
        print(
            name,
            len(record["cases"]),
            len(record["compact"]),
            len(record["excluded"]),
            record["guest"]["object_percent"],
            record["merged"]["object_percent"],
            flush=True,
        )
    (output / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf8")


if __name__ == "__main__":
    main()
