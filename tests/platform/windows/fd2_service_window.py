"""FD2 教会复活、转职到酒店存档。每次只采一端，在独立目录保存回执。"""
import argparse
from pathlib import Path
from types import SimpleNamespace

from fd2_opening_window import ROOT, capture_session, hashes, owned_job_required, sha
from fd2_church_evidence import CANCEL_CASES, CASES, bind_growth, prepare_service
from run_original_battle_animation import CAPTURE_MAX_MS
import run_g3_prepare_check as service


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--dosbox", type=Path)
    target.add_argument("--game", type=Path)
    parser.add_argument("--bootstrap", type=Path)
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--scenario", required=True, choices=(*CASES, *CANCEL_CASES))
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.dosbox and not args.bootstrap:
        parser.error("--bootstrap is required for DOSBox-X")
    owned_job_required()
    original = (ROOT / "original_game").resolve(strict=True)
    work = args.output.resolve()
    base = (ROOT / "build/test-artifacts" / ("dosbox-reference/fd2" if args.dosbox else "runs")).resolve()
    if base not in work.parents or original in work.parents or original == work:
        parser.error("output must be a new directory under the correct evidence root")
    before = hashes(original)
    stamps = {p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
    prepared = prepare_service(ROOT, args.scenario)
    report = dict(scenario=args.scenario, kind="original" if args.dosbox else "sdl", ok=False,
                  checkpoints=[], inputs=[], processes=[], music=prepared["music_declaration"])
    bind_growth(prepared, report)
    audio = any("collector" in step for step in prepared["steps"])
    # 转职有多次成长确认。16 ms 时 SDL 在返回菜单前已触及 600 帧上限。
    interval = 40 if args.game and args.scenario.startswith("p4-") else 16
    collector = SimpleNamespace(driver=args.driver.resolve(strict=True),
                                sdl_audio_source="app-mix", animation_capture_interval_ms=interval)
    work.mkdir(parents=True)
    print(work, flush=True)
    service.write_json(work / "fixture-manifest.json", prepared["manifest"])
    service.write_json(work / "steps.json", prepared["steps"])
    (work / "fixture.sav").write_bytes(prepared["encoded"])
    try:
        with capture_session(args, original, work, report, prepared["encoded"],
                             audio_limit=CAPTURE_MAX_MS if audio else None) as (capture, save):
            report["tools"].update({str(p.relative_to(ROOT)): sha(p) for p in (
                ROOT / "tools" / name for name in ("fd2_church_evidence.py", "fd2_g3_prepare_oracle.py",
                    "fd2_g3_prepare_pages.py", "run_g3_prepare_check.py", "run_original_battle_animation.py",
                    "fd2_settlement_audio.py", "fd2_app_mix_capture.py"))})
            capture.g3_case_record = report
            guard = [prepared["encoded"], save.stat().st_mtime_ns]
            service.exercise(capture, prepared, save, guard, report, collector)
            report["measured_save_sha256"] = report["completed_save"]["sha256"]
            if save.read_bytes() != guard[0] or save.stat().st_mtime_ns != guard[1]:
                raise AssertionError("save changed after measurement")
        proc, = report["processes"]
        if not proc["cleaned"] or proc["forced_cleanup"] or proc["exit_code"] != 0:
            raise AssertionError("unclean shutdown")
        report["ok"] = True
    except Exception as exc:
        report["error"] = repr(exc)
        raise
    finally:
        report["original_unchanged"] = before == hashes(original) and stamps == {
            p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
        report["ok"] &= report["original_unchanged"]
        service.write_json(work / "report.json", report)
    if not report["ok"]:
        raise AssertionError("source changed")
    print(report["kind"], args.scenario, len(report["checkpoints"]), report.get("gains"),
          report["measured_save_sha256"])


if __name__ == "__main__":
    main()
