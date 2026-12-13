"""Windows 解包和重建程序在同一活动档路径上冷启动两次。"""
import argparse
import json
import os
from pathlib import Path
import platform

from fd2_opening_window import OpeningCapture, ROOT, record_checkpoint_hashes
from fd2_opening_reload import navigation, resume, verify
from fd2_stage_replay import checked_runs_root
from fd2_opening_evidence import ORIGINAL, sha
from fd2_platform_save import validate_save_chain
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from run_original_comparison import hashes, running, title_templates
from run_original_end_turn import round_assets
from run_original_load import check_active_load_measurement, require_source_unchanged
from run_original_opening import measure_active_save


def launch(game, driver, directory, save, source, x, assets, titles):
    expected = source.read_bytes()
    stamp = save.stat().st_mtime_ns
    require_source_unchanged(save, expected, stamp)
    before = decode_save(source)
    steps = navigation(before, x)
    focus = (4 + 24*x, 28)
    directory.mkdir()
    report = dict(kind="sdl", collected=False, load_available=True, title_menu_count=3, inputs=[],
                  checkpoints=[], processes=[], exe_sha256=sha(game), driver_sha256=sha(driver),
                  cwd=str(ROOT), save_path=str(save), pre_start_save=sha(save), platform=platform.platform())
    media = hashes(ORIGINAL)
    stamps = {p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")}
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FD2SDL_")}
    env.update(FD2SDL_CONFIG="none", FD2SDL_TEST_AUDIO_QUIET="1", FD2SDL_SAVE_PATH=str(save))
    try:
        with running([str(game)], ROOT, env, directory / "game.log", driver, report["processes"]) as process:
            capture = OpeningCapture(driver, process, directory, report["inputs"])
            require_source_unchanged(save, expected, stamp)
            checkpoint, stamp = resume(capture, save, expected, assets, focus, report["checkpoints"], titles)
            measured = measure_active_save(capture, assets, checkpoint, report, focus, save, expected, stamp)
            report["comparison"] = check_active_load_measurement(before, measured, steps)
            report["measured_save_sha256"] = sha(save)
            written = save.stat().st_mtime_ns
            (directory / "measured.SAV").write_bytes(save.read_bytes())
        require_source_unchanged(save, (directory / "measured.SAV").read_bytes(), written)
        if sha(game) != report["exe_sha256"] or sha(driver) != report["driver_sha256"]:
            raise AssertionError("game or driver changed")
        record_checkpoint_hashes(directory, report)
        report["collected"] = True
    except Exception as error:
        report["error"] = repr(error)
        raise
    finally:
        report["original_unchanged"] = (media == hashes(ORIGINAL) and source.read_bytes() == expected and
                                        stamps == {p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")})
        report["collected"] &= report["original_unchanged"]
        (directory / "report.json").write_text(json.dumps(report, indent=2), encoding="utf8")
    return verify(directory, source, x, "sdl", game)


def run(game, driver, references, work):
    chain = validate_save_chain(*references)
    assets = round_assets(ORIGINAL)
    titles = title_templates(ORIGINAL / "FDOTHER.DAT")[3]
    work = work.resolve()
    if checked_runs_root(ROOT) not in work.parents or work.exists():
        raise ValueError("use a new directory under build/test-artifacts/runs")
    work.mkdir(parents=True)
    save = work / "FD2.SAV"
    # 只在第一次启动前写入初档。第二次启动仍使用同一文件，归档副本仅作比对。
    save.write_bytes(references[0].read_bytes())
    receipt = dict(game=str(game), game_sha256=sha(game), driver_sha256=sha(driver),
                   references=chain, save=str(save), attempts=[], passed=False)
    source = references[0]
    try:
        for i, x in enumerate((6, 5), start=1):
            directory = work / str(i)
            result = launch(game, driver, directory, save, source, x, assets, titles)
            receipt["attempts"].append(result)
            if result["output_sha256"] != chain[i]["sha256"] or sha(save) != chain[i]["sha256"]:
                raise AssertionError(f"save {i} differs from the reference at x={x-1}")
            source = directory / "measured.SAV"
        if validate_save_chain(*references) != chain:
            raise AssertionError("save references changed")
        receipt["passed"] = True
    finally:
        (work / "active-save.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf8")
    return receipt


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("game", "driver", "output"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--saves", type=Path, nargs=3, required=True, metavar=("SEED", "FIRST", "SECOND"))
    args = parser.parse_args()
    owned_job_required()
    summary = run(args.game.resolve(strict=True), args.driver.resolve(strict=True),
                  [p.resolve(strict=True) for p in args.saves], args.output)
    for row in summary["attempts"]:
        print(row["focus"], row["checkpoints"], row["output_sha256"])


if __name__ == "__main__":
    main()
