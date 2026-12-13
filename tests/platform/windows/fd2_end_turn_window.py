"""同一份自然首存，CONTINUE → END 取消两次 → 确认一次 → 回合 002 → UI Save。"""
import argparse
import json
from pathlib import Path
import tempfile
from types import SimpleNamespace

from fd2_opening_reload import drive
from fd2_opening_evidence import ORIGINAL, sha, verify_run
from fd2_opening_oracle import build_pages, geometry
from fd2_turn_evidence import verify_first_end
from fd2_windows_job import owned_job_required
from run_g2_battle_check import series
from run_g4_detail_check import series_checkpoint
from run_original_battle_menu import match_indexed
from run_original_end_turn import (RoundOracle, browse_anywhere, round_assets,
                                   round_number_template, validate_initial)


def end_turn(capture, assets, report, checkpoint, focus):
    oracle = RoundOracle(assets, focus)
    banners = {n: round_number_template(ORIGINAL / "FDOTHER.DAT", assets["palette"], 2, n)
               for n in (90, 91)}

    def round_two(frame):
        for index, banner in banners.items():
            found = match_indexed(frame, banner, (120, 84))
            if found["ok"]:
                return {"kind": "round_banner", "turn": 2, "resource": index, **found}

    for option in ("escape", "no", "yes"):
        capture.key("ENTER")
        checkpoint(option + "-parent", lambda f: oracle.menu(f, 0))
        capture.key("DOWN")
        checkpoint(option + "-end", lambda f: oracle.menu(f, 3))
        capture.key("ENTER")
        checkpoint(option + "-default-yes", lambda f: oracle.buttons(f, 0))
        if option == "no":
            capture.key("RIGHT")
            checkpoint("no-selected", lambda f: oracle.buttons(f, 1))
        if option != "yes":
            capture.key("ESC" if option == "escape" else "ENTER")
            checkpoint(option + "-cancelled", oracle.closed_browse)

    # 同一个 WGC 会话先确认 YES 仍在，之后才发唯一肯定键，逐帧消费横幅。
    with series(capture, report, interval_ms=33) as scope:
        before = []
        series_checkpoint(capture, scope, "armed-yes", lambda f: oracle.buttons(f, 0), before, timeout=4)
        report["armed"] = before[0]
        capture.key("ENTER")
        series_checkpoint(capture, scope, "round-002", round_two, report["checkpoints"], timeout=40)
    _, leader = checkpoint("player-leader", lambda f: browse_anywhere(f, assets, leader=True), timeout=35)
    return leader["focus_screen"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("reference", "recording", "runs", "driver", "game"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--dosbox", type=Path)
    parser.add_argument("--bootstrap", type=Path)
    args = parser.parse_args()
    owned_job_required()
    assets = round_assets(ORIGINAL)
    verify_run(args.reference, build_pages(ORIGINAL, assets), geometry(ORIGINAL), "original", None)
    source = args.reference.resolve(strict=True) / "natural-stage0-measured.SAV"
    validate_initial(source, 0)
    recording, runs = args.recording.resolve(), args.runs.resolve()
    for directory in (recording, runs):
        if any(directory == base or base in directory.parents for base in (ORIGINAL.resolve(), source.parent)):
            parser.error("output aliases a read-only input")
    if recording == runs or recording in runs.parents or runs in recording.parents:
        parser.error("use separate reference and runs directories")
    summary = dict(source_sha256=sha(source), original_replayed=recording.exists(),
                   scope="END cancellation, phase titles, turn 2 control and full save",
                   excluded="full frame equality, timing, RNG and recorded audio")
    results = []
    for kind in ("original", "sdl"):
        if kind == "original":
            work = recording
            if not work.exists():
                if not args.dosbox or not args.bootstrap:
                    parser.error(f"missing DOSBox-X recording {work}")
                work.mkdir(parents=True)
        else:
            runs.mkdir(parents=True, exist_ok=True)
            work = Path(tempfile.mkdtemp(dir=runs, prefix="end-"))
        print(kind, work, flush=True)
        if kind == "sdl" or not summary["original_replayed"]:
            launch = SimpleNamespace(game=args.game, driver=args.driver, bootstrap=args.bootstrap,
                                     dosbox=args.dosbox if kind == "original" else None)
            report = dict(kind=kind, collected=False, load_available=True, title_menu_count=3,
                          checkpoints=[], inputs=[], processes=[])
            drive(launch, work, source, 6, assets, report, action=end_turn)
        points, plain, summary[kind] = verify_first_end(work, kind, args.game, source, assets)
        results.append((points, plain))
        print(kind, summary[kind]["frames"], "WGC frames,", summary[kind]["save_sha256"], flush=True)
    (left, native), (right, sdl) = results
    summary["frame_differences"] = [a["name"] for a, b in zip(left, right) if a["rgb_sha256"] != b["rgb_sha256"]]
    summary["save_differences"] = [[hex(i), a, b] for i, (a, b) in enumerate(zip(native, sdl)) if a != b]
    summary["save_equal"] = native == sdl
    (work / "comparison.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print("END checkpoint frame differences:", len(summary["frame_differences"]),
          "save differences:", len(summary["save_differences"]))
    return 0 if summary["save_equal"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
