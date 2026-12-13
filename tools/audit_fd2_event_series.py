"""按归档身份核对旧事件的双端连续 WGC，原检查点的缺图记录不变。"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
from zipfile import ZipFile

from audit_fd2_checkpoints import ROOT, load_json, manifest, sha


def verify_rows(ready, summary, rows, pid, hwnd):
    """时间戳允许相同，序号、时间顺序和捕获窗口必须一致。"""
    if (not rows or not ready["ready"] or not summary["ok"] or
            summary["backend"] != "WGC-HWND-session" or not summary["session_started"] or
            not summary["ready_published"] or len(rows) != summary["frames"] or
            summary["stop_reason"] not in ("stop", "time_limit") or
            ready["first_index"] != 0 or ready["wgc_timestamp_100ns"] != rows[0]["wgc_timestamp_100ns"] or
            summary["first_wgc_timestamp_100ns"] != rows[0]["wgc_timestamp_100ns"] or
            summary["last_wgc_timestamp_100ns"] != rows[-1]["wgc_timestamp_100ns"] or
            any((r["pid"], r["hwnd"]) != (pid, hwnd) for r in (ready, summary))):
        raise ValueError("unconfirmed WGC series")
    size = (ready["client_width"], ready["client_height"])
    if size not in ((640, 400), (960, 600)):
        raise ValueError("unexpected client size")
    last = arrival = 0
    for i, row in enumerate(rows):
        if (row["index"] != i or row["file"] != f"frame{i:05d}.png" or
                (row["pid"], row["hwnd"]) != (pid, hwnd) or
                (row["client_width"], row["client_height"]) != size or
                row["wgc_timestamp_100ns"] < last or row["arrival_tick_ms"] < arrival):
            raise ValueError(f"invalid WGC sample at {i}")
        last, arrival = row["wgc_timestamp_100ns"], row["arrival_tick_ms"]
    return size


def walk(value):
    if isinstance(value, dict):
        yield value
        for child in value.values():
            yield from walk(child)
    elif isinstance(value, list):
        for child in value:
            yield from walk(child)


def series(read, report, identity, *, retained=None):
    from fd2_opening_evidence import logical_frame
    ready, summary = (json.loads(read(name+".json")) for name in ("ready", "summary"))
    rows = [json.loads(line) for line in read("frames.jsonl").splitlines()]
    process, = report["processes"]
    pid = process["pid"]
    if (not report["sources_unchanged"] or not process["cleaned"] or process["forced_cleanup"] or
            sum(v == summary for v in walk(report)) != 1 or
            (identity and (pid != identity["pid"] or summary["hwnd"] != identity["hwnd"]))):
        raise ValueError("WGC receipt does not belong to the recorded run")
    size = verify_rows(ready, summary, rows, pid, summary["hwnd"])
    seen, rejected = [], []
    if retained is not None and (identity or report["ok"] or not retained or
                                 not retained <= {row["file"] for row in rows}):
        raise ValueError("invalid partial recording")
    digest = sha256()
    for row in rows:
        # 旧失败录制只封存了选定的帧。记录实际序号，不能计作连续通过。
        if retained is not None and row["file"] not in retained:
            continue
        raw = read(row["file"])
        digest.update(sha256(raw).digest())
        source = BytesIO(raw)
        source.name = row["file"]
        try:
            image, dimensions = logical_frame(source)
        except AssertionError as exc:
            if not str(exc).startswith("non-uniform integer scaling"):
                raise
            rejected.append([row["index"], "non-uniform"])
            continue
        if tuple(dimensions) != size:
            raise ValueError("different client dimensions")
        if all(lo == hi for lo, hi in image.getextrema()):
            rejected.append([row["index"], "blank"])
            continue
        seen.append((row["index"], row["arrival_tick_ms"], sha256(image.tobytes()).hexdigest()))
    return dict(pid=pid, hwnd=summary["hwnd"], size=size, frames=len(seen)+len(rejected),
                recorded=len(rows), retained=sorted(retained) if retained else None, stop=summary["stop_reason"],
                source_ok=report["ok"], same_process=bool(identity), samples=seen, rejected=rejected,
                sequence_sha256=digest.hexdigest())


def link_points(report, points, samples):
    """只认上一有效检查点和本次输入都已发生、本检查点已记录前的整帧。"""
    hits = []
    keys = [key["delivery"]["down_tick_ms"] for key in report["inputs"] if "key" in key]
    previous, remaining = 0, set(points)
    for marker in report["checkpoints"]:
        name = marker["name"]
        if "-wgc-retry-" in name:
            continue
        stop = round(marker["time"]*1000)
        if stop < previous:
            raise ValueError("disordered checkpoints")
        start = max(previous, max((t for t in keys if t < stop), default=0))
        previous = stop
        if name not in points:
            continue
        if name not in remaining:
            raise ValueError("repeated checkpoint label")
        remaining.remove(name)
        digest = points[name]
        matches = [index for index, ms, value in samples if start < ms <= stop and digest == value]
        if matches:
            hits.append(dict(name=name, start_ms=start, end_ms=stop, indices=matches, rgb=digest))
    if remaining:
        raise ValueError("missing checkpoint receipt")
    return hits


def indexed_cases(references, pairs):
    from PIL import Image
    for name, pair in pairs.items():
        extra = pair.get("normalized_only", [])
        if not extra:
            continue
        if pair["original"]["keys"] != pair["sdl"]["keys"]:
            raise ValueError("different input sequence")
        directory = (references/name).resolve(strict=True)
        candidate = Path(pair["sdl_directory"]).resolve(strict=True)
        if directory.parent != references or not candidate.is_relative_to((ROOT/"build/test-artifacts").resolve()):
            raise ValueError("unrelated evidence directory")
        files = manifest(directory)
        if (sha(directory/"SHA256SUMS") != pair["manifest_sha256"] or
                files["report.json"] != pair["original"]["report"] or
                sha(candidate/"report.json") != pair["sdl"]["report"] or
                files["fixture.sav"] != pair["fixture_sha256"] or
                sha(candidate/"fixture.sav") != pair["fixture_sha256"]):
            raise ValueError("different fixture or archive")
        report = load_json(directory/"report.json")
        points = {}
        for row in extra:
            png = row["name"]+".png"
            if (Path(png).name != png or row["name"] in points or files[png] != row["png_sha256"] or
                    sha(candidate/(row["name"]+".bmp")) != row["sdl_sha256"]):
                raise ValueError("unverified or repeated checkpoint")
            with Image.open(directory/png) as img:
                if img.size != (320, 200):
                    raise ValueError("different logical dimensions")
                points[row["name"]] = sha256(img.convert("RGB").tobytes()).hexdigest()
        owner = directory
        log = "report.json"
        if "retained_original_motion" in report:
            retained = report["retained_original_motion"]
            owner = Path(retained["path"]).resolve(strict=True)
            if owner.parent != references or sha(owner/"SHA256SUMS") != retained["manifest_sha256"]:
                raise ValueError("unrelated original motion")
            files = manifest(owner)
        elif "effect-source-report.json" in files:
            log = "effect-source-report.json"
        if files["fixture.sav"] != pair["fixture_sha256"]:
            raise ValueError("different motion fixture")
        source = load_json(owner/log)
        same = owner == directory and log == "report.json"
        for archive in sorted(owner.glob("*.zip")):
            with ZipFile(archive) as stream:
                names = stream.namelist()
                if len(names) != len(set(names)):
                    raise ValueError("duplicate archive entry")
                for key in names:
                    if not key.endswith("summary.json"):
                        continue
                    prefix = key.removesuffix("summary.json")
                    part = prefix.rstrip("/") or archive.stem.removesuffix("-wgc-original").removeprefix("wgc-")
                    part = {"effect": "cell-effect", "op72-formation-wgc": "attack-effect"}.get(part, part)
                    peer = (candidate/(part+"-series")).resolve(strict=True)
                    if peer.parent != candidate:
                        raise ValueError("unverified motion folder")
                    yield (name, pair, source, files[log], archive, files[archive.name], prefix, peer,
                           load_json(candidate/"report.json"), points if same else None)


def compare(job):
    name, pair, source, receipt, path, archive, prefix, peer, sdl, points = job
    with ZipFile(path) as stream:
        retained = None
        if prefix or path.name == "op72-formation-wgc.zip":
            retained = {v[len(prefix):] for v in stream.namelist() if v.startswith(prefix) and v.endswith(".png")}
        a = series(lambda key: stream.read(prefix+key), source, pair["original"] if points else None,
                   retained=retained)
    b = series(lambda key: (peer/key).read_bytes(), sdl, pair["sdl"])
    left = a.pop("samples")
    right = b.pop("samples")
    overlap = {v for _, _, v in left} & {v for _, _, v in right}
    links = link_points(source, points, left) if points else []
    comparison = {v["name"]: v for v in pair["normalized_only"]}
    for link in links:
        actual = comparison[link["name"]]
        link.update(kind=actual["kind"], pixels=actual["pixels"], sdl=actual["sdl_sha256"])
    return dict(case=name, stage=pair["stage"], actions=pair["actions"], segment=peer.name, fixture=pair["fixture_sha256"],
                archive=archive, receipt=receipt, original=a, sdl=b, shared_rgb=len(overlap), points=links)


def main():
    from verify_fd2_archived_events import combine
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reports", nargs="+", type=Path)
    parser.add_argument("--references", type=Path, required=True)
    parser.add_argument("--workers", type=int, choices=range(1, 9), default=2)
    args = parser.parse_args()
    pairs, inputs = combine(args.reports)
    jobs = list(indexed_cases(args.references.resolve(strict=True), pairs))
    if not jobs:
        raise ValueError("no paired motion")
    with ThreadPoolExecutor(max_workers=args.workers) as pool:
        rows = list(pool.map(compare, jobs))
    matched = {(r["case"], pt["name"]) for r in rows for pt in r["points"]}
    if len(matched) != sum(len(r["points"]) for r in rows):
        raise ValueError("ambiguous series for checkpoint")
    result = dict(scope="Additional WGC samples only. Historical failures and missing originals remain.",
                  cases=len({r["case"] for r in rows}), segments=len(rows), linked=len(matched),
                  exact=sum(not p["pixels"] for r in rows for p in r["points"]),
                  original_frames=sum(r["original"]["frames"] for r in rows),
                  sdl_frames=sum(r["sdl"]["frames"] for r in rows),
                  rejected=Counter(reason for r in rows for side in ("original", "sdl")
                                   for _, reason in r[side]["rejected"]),
                  inputs=inputs, rows=rows)
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
