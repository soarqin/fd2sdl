"""首存双向互读。各从一端真实空档首存开始，由另一端读写，再由原端读写。"""
import argparse
import json
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace

from fd2_opening_window import capture_session
from fd2_opening_evidence import (ORIGINAL, check_window_steps, logical_frame, read_capture,
                                  save_steps, sha, verify_run)
from fd2_opening_oracle import build_pages, geometry
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from run_original_battle_menu import save_checkpoint, wait_state, wait_title
from run_original_comparison import hashes, title_templates
from run_original_end_turn import META, RoundOracle, round_assets
from run_original_load import check_active_load_measurement, require_source_unchanged
from run_original_opening import measure_active_save


STEPS = [("title", None), ("continue-selected", "UP"), ("restored", "ENTER"), *save_steps()]


def navigation(source, x):
    if x not in (6, 5) or source[META:META+10] != bytes((1, 12, 0, 0, 13, x, 14, x, 1, 4)):
        raise AssertionError("not at the expected first-turn empty cell")
    return [("LEFT", (4 + 24*(x-1), 28))]


def resume(capture, save, initial, assets, focus, points, titles, *, cursor_frames=()):
    stamp = save.stat().st_mtime_ns

    def checkpoint(name, predicate, **options):
        point = wait_state(capture, name, predicate, points, **options)
        require_source_unchanged(save, initial, stamp)
        return point

    title = wait_title(capture, titles[0])
    save_checkpoint(capture, "title", title, {"kind": "title"}, points)
    require_source_unchanged(save, initial, stamp)
    capture.key("UP")
    selected = capture.wait(titles[2])
    save_checkpoint(capture, "continue-selected", selected, {"kind": "title"}, points)
    require_source_unchanged(save, initial, stamp)
    capture.key("ENTER")
    checkpoint("restored", RoundOracle(assets, focus, cursor_frames=cursor_frames).closed_browse, timeout=45)
    return checkpoint, stamp


def drive(args, work, source, x, assets, report, *, action=None):
    initial = source.read_bytes()
    before = hashes(ORIGINAL)
    stamps = {p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")}
    titles = title_templates(ORIGINAL / "FDOTHER.DAT")[3]
    steps = navigation(decode_save(source), x)
    try:
        with capture_session(args, ORIGINAL.resolve(), work, report, initial) as (capture, save):
            focus = (4 + 24*x, 28)
            checkpoint, stamp = resume(capture, save, initial, assets, focus, report["checkpoints"], titles)
            if action is not None:
                focus = action(capture, assets, report, checkpoint, focus)
            plain = measure_active_save(capture, assets, checkpoint, report, focus, save, initial, stamp)
            report["measured_save_sha256"] = sha(save)
            (work / "measured.SAV").write_bytes(save.read_bytes())
            if action is None:
                report["comparison"] = check_active_load_measurement(decode_save(source), plain, steps)
        report["collected"] = True
    except Exception as error:
        report["error"] = repr(error)
        raise
    finally:
        report["original_unchanged"] = before == hashes(ORIGINAL) and stamps == {
            p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")} and source.read_bytes() == initial
        report["collected"] &= report["original_unchanged"]
        (work / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")


def verify(work, source, x, kind, game):
    report, deliveries, exe_hash = read_capture(work, kind, game)
    save = work / "measured.SAV"
    if (report["kind"] != kind or not report["collected"] or not report["original_unchanged"] or
            report["exe_sha256"] != exe_hash or report["pre_start_save"] != sha(source) or
            report["measured_save_sha256"] != sha(save)):
        raise AssertionError(f"invalid reload recording or wrong source: {work}")
    points = check_window_steps(report, deliveries, STEPS)
    for point in points:
        path = work / (point["name"] + ".bmp")
        if sha(path) != point["raw_sha256"] or logical_frame(path)[1] != point["raw_size"]:
            raise AssertionError(f"invalid capture: {path}")
    initial, current = decode_save(source), decode_save(save)
    result = check_active_load_measurement(initial, current, navigation(initial, x))
    if result != report["comparison"]:
        raise AssertionError("changed reload result")
    return dict(kind=kind, directory=str(work), checkpoints=len(points), source_sha256=sha(source),
                output_sha256=sha(save), focus=list(current[META+5:META+7]),
                changed=[[hex(i), a, b] for i, (a, b) in enumerate(zip(initial, current)) if a != b])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("game", "driver", "reference", "candidate", "recordings", "runs"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--dosbox", type=Path)
    parser.add_argument("--bootstrap", type=Path)
    args = parser.parse_args()
    if bool(args.dosbox) != bool(args.bootstrap):
        parser.error("supply both --dosbox and --bootstrap to collect missing recordings")
    owned_job_required()
    sources = {"original": args.reference.resolve(strict=True), "sdl": args.candidate.resolve(strict=True)}
    assets = round_assets(ORIGINAL)
    pages, expected = build_pages(ORIGINAL, assets), geometry(ORIGINAL)
    for kind, directory in sources.items():
        verify_run(directory, pages, expected, kind, args.game)
    runs, recordings = args.runs.resolve(), args.recordings.resolve()
    for directory in (runs, recordings):
        if any(directory == base or base in directory.parents for base in (ORIGINAL.resolve(), *sources.values())):
            parser.error("output aliases read-only input")
    runs.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(dir=runs, prefix="reload-"))
    print(root, flush=True)
    summary = dict(ok=False, routes={}, scope="CONTINUE, cursor LEFT, UI Save and full active archive only")
    try:
        for origin, directory in sources.items():
            source = directory / "natural-stage0-measured.SAV"
            name = "from-" + origin
            summary["routes"][name] = []
            for x, kind in zip((6, 5), ("sdl" if origin == "original" else "original", origin)):
                native = kind == "original"
                work = (recordings if native else root) / name
                if work.resolve() != work:
                    raise ValueError(f"unexpected link at {work}")
                replay = native and work.exists()
                if not replay:
                    if native and not args.dosbox:
                        raise FileNotFoundError(f"missing original recording: {work}")
                    work.mkdir(parents=True, exist_ok=False)
                    launch = SimpleNamespace(driver=args.driver, game=args.game, bootstrap=args.bootstrap,
                                             dosbox=args.dosbox if native else None)
                    report = dict(kind=kind, collected=False, load_available=True, title_menu_count=3,
                                  checkpoints=[], inputs=[], processes=[])
                    drive(launch, work, source, x, assets, report)
                entry = verify(work, source, x, kind, args.game)
                entry["replay"] = replay
                summary["routes"][name].append(entry)
                print(name, kind, "replay" if replay else "live", entry["focus"], entry["output_sha256"], flush=True)
                source = work / "measured.SAV"
        summary["ok"] = True
    finally:
        (root / "interop.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
