"""五箱联动的 Windows 实窗对照。确认开箱或取消后停在本回合。"""
import argparse
import json
from pathlib import Path
import tempfile

from fd2_opening_window import ROOT, capture_session
from fd2_chest58_evidence import CHOICES, LinkedChests
from fd2_opening_evidence import ORIGINAL, sha
from fd2_stage_replay import checked_runs_root
from fd2_windows_job import owned_job_required
from run_g2_battle_check import series
from run_g4_detail_check import series_checkpoint
from run_original_battle_menu import save_checkpoint, wait_state, wait_title
from run_original_comparison import hashes
from run_original_load import require_source_unchanged
from verify_fd2_reinforcements import compare_frames


def collect(capture, save, oracle, report):
    stamp = save.stat().st_mtime_ns
    points = report["checkpoints"]
    title = wait_title(capture, oracle.titles[0])
    save_checkpoint(capture, "title", title, {"kind": "title"}, points)
    require_source_unchanged(save, oracle.initial, stamp)
    steps = iter(oracle.steps())
    next(steps)
    for name, key in steps:
        if name == "armed":
            break
        capture.key(key)
        wait_state(capture, name, lambda f: oracle.match(name, f), points,
                   timeout=45 if name == "closed" else 15)
        require_source_unchanged(save, oracle.initial, stamp)
    # 取消提示 412 会自动消失。确认连续采集已见同一选项，再触发并逐帧查找提示。
    short = oracle.choice in ("cancel", "no")
    with series(capture, report, interval_ms=16 if short else 33, max_ms=24000,
                frame_limit=1520 if short else 740, prefix="chest") as scope:
        series_checkpoint(capture, scope, "armed", lambda f: oracle.match("armed", f), points,
                          timeout=5, uniform_pixels=True)
        require_source_unchanged(save, oracle.initial, stamp)
        name, key = next(steps)
        capture.key(key)
        series_checkpoint(capture, scope, name, lambda f: oracle.match(name, f), points,
                          timeout=12, uniform_pixels=True)
        require_source_unchanged(save, oracle.initial, stamp)
    name, key = next(steps)
    if key:
        capture.key(key)
    wait_state(capture, name, lambda f: oracle.match(name, f), points)
    require_source_unchanged(save, oracle.initial, stamp)
    report["measured_save_sha256"] = sha(save)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("driver", "source"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--box", type=int, choices=range(5), required=True)
    parser.add_argument("--choice", choices=CHOICES, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--dosbox", type=Path)
    mode.add_argument("--game", type=Path)
    parser.add_argument("--bootstrap", type=Path)
    parser.add_argument("--reference", type=Path)
    parser.add_argument("--image", type=Path)
    parser.add_argument("--check-phases", action="store_true", help="核对开箱菜单、结果页和逐像素动态相位")
    args = parser.parse_args()
    owned_job_required()
    if bool(args.dosbox) != bool(args.bootstrap) or bool(args.game) != bool(args.reference):
        parser.error("use --dosbox with --bootstrap or --game with --reference")
    source = args.source.resolve(strict=True)
    runs = checked_runs_root(ROOT)
    refs = (ROOT/"build/test-artifacts/dosbox-reference/fd2").resolve(strict=True)
    if args.dosbox and not args.output:
        parser.error("recording requires --output")
    work = (args.output.resolve() if args.output else
            Path(tempfile.mkdtemp(dir=runs, prefix=f"chest58-{args.box}-{args.choice}-"))/"sdl")
    if ((refs if args.dosbox else runs) not in work.parents or source.parent in work.parents or
            any(work == src or src in work.parents for src in (ORIGINAL.resolve(), source))):
        parser.error("output must use a new, separate artifact directory")
    oracle = LinkedChests(source, args.box, args.choice)
    if args.game:
        ref = args.reference.resolve(strict=True)
        if refs not in ref.parents:
            parser.error("expected a DOSBox reference")
        original, left = oracle.verify(ref, "original", None)
        if args.check_phases:
            from fd2_window_regression import StageComparison
            comparison = StageComparison(args.game, args.image)
    work.mkdir(parents=True, exist_ok=False)
    print(work, flush=True)
    before = hashes(ORIGINAL)
    stamps = {p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")}
    report = dict(kind="original" if args.dosbox else "sdl", collected=False, title_menu_count=3,
                  inputs=[], checkpoints=[], processes=[], load_available=True, source=oracle.info)
    try:
        with capture_session(args, ORIGINAL.resolve(), work, report, oracle.initial) as (capture, save):
            collect(capture, save, oracle, report)
        report["collected"] = True
    except Exception as error:
        report["error"] = repr(error)
        raise
    finally:
        report["original_unchanged"] = before == hashes(ORIGINAL) and sha(source) == oracle.info["source_sha256"] and (
            stamps == {p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")})
        report["collected"] &= report["original_unchanged"]
        (work/"report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
    current, right = oracle.verify(work, report["kind"], args.game)
    if args.game:
        frames = compare_frames(left, right)
        result = dict(source=oracle.info, original=original, sdl=current, frames=frames,
                      scope="linked chest UI, same turn, unchanged file, no audio or memory read")
        (work/"pair.json").write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8")
        print(args.box, args.choice, current["fragment"], frames["paired"], len(frames["different"]))
        if args.check_phases:
            comparison.verify(work/"pair.json")
            return 0
        return int(bool(frames["different"] or frames["original_only"] or frames["sdl_only"]))
    print(args.box, args.choice, current["fragment"], current["opened"])
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
