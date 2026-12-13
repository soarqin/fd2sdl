"""FD2 空档 START、逐页确认和首战首次保存。仅用本轮 Job 内的 HWND。"""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools"))

import original_reference
from fd2_opening_evidence import compare_runs, logical_frame, sha, verify_run
from fd2_windows_job import owned_job_required
from run_original_comparison import Capture, hashes, running, title_templates
from run_original_opening import build_pages, exercise, geometry, round_assets


class OpeningCapture(Capture):
    def frame(self):
        # 扫描中途换色可能只改变放大后的一行。仍停在同一等待点时取下一帧，
        # 保留原帧，不裁剪、不丢弃色差，也不补发按键。
        for attempt in range(5):
            frame = super().frame()
            raw = self.artifacts / f"window-{self.process.pid}-current.bmp"
            try:
                logical_frame(raw)
            except AssertionError:
                failed = self.artifacts / f"partial-scan-{time.monotonic_ns()}.bmp"
                shutil.copyfile(raw, failed)
                self.trace.append(dict(kind="partial_scan", pid=self.process.pid,
                                       file=failed.name, time=time.monotonic()))
                if attempt == 4:
                    raise
                continue
            return frame


def prepare_dosbox(original, work, mount, exe, bootstrap, *, audio=False):
    config = work / "dosbox.conf"
    captures = ""
    if audio:
        (work / "captures").mkdir()
        captures = f'captures={(work / "captures").as_posix()}\nshow recorded filename=false\n'
    config.write_text(
        "[sdl]\nfullscreen=false\noutput=surface\nshowmenu=false\nautolock=false\nwaitonerror=false\n"
        f"[dosbox]\nmachine=svga_s3\nmemsize=16\nquit warning=false\n{captures}[render]\naspect=false\nscaler=normal2x\n"
        f'[cpu]\ncore=normal\ncycles=fixed 20000\n[autoexec]\nmount c "{mount}"\nc:\nFD2.EXE\nexit\n',
        encoding="utf-8")
    profile = original_reference.build(original, exe, [config], ["mixer nosound=true"], bootstrap)
    original_reference.write_new(work / "profile.json", profile)
    for name, info in profile["resources"].items():
        shutil.copyfile(original / name, mount / name)
        if sha(mount / name) != info["sha256"]:
            raise AssertionError(f"bad copy: {name}")
    return [str(exe), "-conf", str(config), "-noconsole"]


@contextmanager
def capture_session(args, original, work, report, initial=None, *, audio_limit=None):
    env = dict(os.environ, FD2SDL_TEST_AUDIO_QUIET="1")
    audio = audio_limit or getattr(args, "audio_excerpt", None)
    for key in ("SDL_VIDEODRIVER", "SDL_AUDIODRIVER", "FD2SDL_FIELD_RNG_SEED",
                "FD2SDL_APP_PCM_CAPTURE_DIR", "FD2SDL_APP_PCM_CAPTURE_MAX_MS", "FD2SDL_APP_PCM_CAPTURE_QUIET"):
        env.pop(key, None)
    driver = args.driver.resolve(strict=True)
    exe = (args.dosbox or args.game).resolve(strict=True)
    report.update(exe_sha256=sha(exe), driver_sha256=sha(driver),
                  platform=platform.platform(), argv=sys.argv,
                  tools={str(path.relative_to(ROOT)): sha(path) for path in (
                      Path(__file__).resolve(), Path(sys.argv[0]).resolve(),
                      *(ROOT / "tools" / name for name in (
                          "fd2_opening_evidence.py", "run_original_comparison.py",
                          "run_original_opening.py", "run_original_load.py", "fd2_opening_oracle.py")))})
    with tempfile.TemporaryDirectory(dir=work, prefix="owned-") as temp:
        mount = Path(temp)
        save = mount / "FD2.SAV"
        if args.dosbox:
            command = prepare_dosbox(original, work, mount, exe, args.bootstrap, audio=bool(audio))
            cwd = work
        else:
            command = [str(exe)]
            cwd = ROOT
            env["FD2SDL_SAVE_PATH"] = str(save)
            if audio:
                from fd2_settlement_audio import mix_environment
                mix_environment(work, env, limit=audio_limit)
        if save.exists():
            raise AssertionError("expected empty save directory")
        if initial is not None:
            save.write_bytes(initial)
        report.update(cwd=str(cwd), save_path=str(save),
                      pre_start_save=sha(save) if initial is not None else None)
        with running(command, cwd, env, work / "game.log", driver, report["processes"]) as process:
            capture = OpeningCapture(driver, process, work, report["inputs"])
            yield capture, save
            stamp = save.stat().st_mtime_ns
        if sha(save) != report["measured_save_sha256"] or save.stat().st_mtime_ns != stamp:
            raise AssertionError("save changed on exit")
    if args.dosbox:
        original_reference.verify(work / "profile.json")
    if sha(exe) != report["exe_sha256"] or sha(driver) != report["driver_sha256"]:
        raise AssertionError("executable changed")
    record_checkpoint_hashes(work, report)


def record_checkpoint_hashes(work, report):
    """在进程清理后按同一规则固定实窗原图和逻辑帧的摘要。"""
    for point in report["checkpoints"]:
        if point.get("kind") == "wgc_transient":
            continue
        if "series_frame" in point:
            raw = Path(point["series_frame"]["path"])
        else:
            raw = work / (point["name"] + ".bmp")
        frame, size = logical_frame(raw)
        point.update(raw_size=size, raw_sha256=sha(raw), rgb_sha256=hashlib.sha256(frame.tobytes()).hexdigest())


def collect(args, original, work, report, assets, pages, expected):
    titles = title_templates(original / "FDOTHER.DAT")
    if len(pages) != 117 or expected["first_focus_world"] != [7, 14]:
        raise AssertionError("opening resource identity changed")
    with capture_session(args, original, work, report) as (capture, save):
        exercise(capture, assets, pages, titles, save, None, None, expected, report)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--dosbox", type=Path)
    source.add_argument("--game", type=Path)
    parser.add_argument("--bootstrap", type=Path)
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--reference", type=Path)
    destination = parser.add_mutually_exclusive_group(required=True)
    destination.add_argument("--output", type=Path)
    destination.add_argument("--runs", type=Path)
    args = parser.parse_args()
    if args.dosbox and not args.bootstrap:
        parser.error("--bootstrap is required when recording DOSBox-X")
    if args.game and not args.reference:
        parser.error("--reference is required when comparing SDL")
    owned_job_required()
    original = (ROOT / "original_game").resolve(strict=True)
    assets = round_assets(original)
    pages = build_pages(original, assets)
    expected = geometry(original)
    work = (args.output or args.runs).resolve()
    protected = [original]
    if args.game:
        args.reference = args.reference.resolve(strict=True)
        protected.append(args.reference)
        baseline = verify_run(args.reference, pages, expected, "original", None)
    if any(work == base or base in work.parents for base in protected):
        parser.error("output aliases read-only inputs")
    work.mkdir(parents=True, exist_ok=bool(args.runs))
    if args.runs:
        work = Path(tempfile.mkdtemp(dir=work, prefix="opening-"))
    print(work, flush=True)
    report = dict(kind="original" if args.dosbox else "sdl", collected=False,
                  title_menu_count=1, load_available=False, checkpoints=[], inputs=[], processes=[])
    before = hashes(original)
    stamps = {p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
    try:
        collect(args, original, work, report, assets, pages, expected)
        report["collected"] = True
    except Exception as exc:
        report["error"] = repr(exc)
        raise
    finally:
        report["original_unchanged"] = before == hashes(original) and stamps == {
            p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
        report["collected"] &= report["original_unchanged"]
        (work / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print(work, len(report["checkpoints"]), report["measured_save_sha256"])
    current = verify_run(work, pages, expected, report["kind"], args.game)
    if args.game:
        from analyze_fd2_opening_frames import check_opening, explain_opening
        result = compare_runs(args.reference, work, baseline, current)
        rows = explain_opening(args.reference, work, baseline[0], current[0], pages, assets)
        result.update(reconstructed=rows, regression_passed=check_opening(result, rows))
        result.update(original_report_sha256=sha(args.reference / "report.json"),
                      candidate_report_sha256=sha(work / "report.json"))
        (work / "comparison.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
        print("frame differences:", len(result["frame_differences"]),
              "save differences:", len(result["save_differences"]))
        return 0 if result["regression_passed"] else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
