"""FD2 标题实窗，核对长按、松键和不同存档组合的菜单。"""
import argparse
import json
from pathlib import Path
import time

from fd2_opening_window import ROOT, capture_session, hashes, owned_job_required, sha, title_templates
import fd2_g3_prepare_oracle as saves
from fd2_g3_prepare_pages import load as load_assets
from fd2_transition_oracle import picker_image, picker_match
from run_f2_input_check import qpc_prediction
from run_original_battle_menu import save_checkpoint, wait_state, wait_title
from run_original_comparison import compare
from run_original_end_turn import META
from run_original_load import require_source_unchanged
from run_original_opening import title_menu_counts

FIRST_SAVE = "43d81842b791c70ac442c350775b7fd2c688354af858f65a62b20c898db31efe"
START_SAVE = "2c89019b2a83f5460354597e15e860c075951241beb5c9a3dcb6551bb7ca5310"


def fixture(original, mode, active):
    source = active if mode == "active" else original / "START.SAV"
    identity = FIRST_SAVE if mode == "active" else START_SAVE
    if not source or sha(source) != identity:
        raise ValueError("标题输入档不同")
    plain = saves.valid_container(saves.decode_save(source))
    if mode == "manual":
        # 标题只用活动关号 FF 判断没有可继续的活动快照，保留其余字节。
        changed = bytearray(plain)
        changed[META + 2] = 255
        plain = saves.checksum(changed)
    slots = [plain[saves.SLOT_BASE + i*saves.SLOT_STRIDE + saves.ROSTER_SIZE] for i in range(4)]
    count = 2 if mode == "manual" else 3
    if ((mode == "active") != (slots == [255]*4) or
            title_menu_counts(plain) != {"original": count, "sdl": count}):
        raise ValueError("标题夹具槽状态不符")
    return plain, dict(source=str(source), sha256=identity, slots=slots, stage=plain[META+2], menu_count=count)


def run_case(args, original, work, report):
    plain, report["fixture"] = fixture(original, args.mode, args.first_save)
    encoded = saves.crypt(plain)
    (work / "fixture.sav").write_bytes(encoded)
    count = report["fixture"]["menu_count"]
    templates = title_templates(original / "FDOTHER.DAT")[count]
    picker = picker_image(load_assets(original), plain, 0)
    points = report["checkpoints"]
    with capture_session(args, original, work, report, encoded) as (capture, save):
        stamp = save.stat().st_mtime_ns
        report["tools"].update({str(p.relative_to(ROOT)): sha(p) for p in (
            ROOT / "tools" / name for name in ("run_f2_input_check.py", "fd2_transition_oracle.py",
                                                "fd2_g3_prepare_oracle.py", "run_original_battle_menu.py"))})

        def check(name, index, *, startup=False, **timing):
            frame = wait_title(capture, templates[index], timeout=90) if startup else capture.wait(templates[index], timeout=4)
            require_source_unchanged(save, encoded, stamp)
            if [i for i, image in enumerate(templates) if compare(image, frame)["ok"]] != [index]:
                raise ValueError("无法唯一识别标题选择")
            save_checkpoint(capture, name, frame, dict(kind="title", selected=index, **timing), points)

        check("default", 0, startup=True)
        if args.mode == "mixed":
            for key, duration, expected in (("DOWN", 1176, 1), ("UP", 780, 0)):
                capture.key(key, hold_ms=duration)
                elapsed, count_predicted, margin = qpc_prediction(capture.trace[-1]["delivery"], duration)
                check(key.lower() + "-held", expected, duration_ns=elapsed,
                      predicted_makes=count_predicted, boundary_distance_ns=margin)
                time.sleep(0.65)
                check(key.lower() + "-released", expected)
            capture.key("UP", pulse_ms=80)
            check("up-short", 2)
            capture.key("DOWN", pulse_ms=80)
            check("down-short", 0)
            capture.key("ESC")
            check("escape", 0)
        capture.key("DOWN")
        check("load", 1)
        capture.key("ENTER")
        wait_state(capture, "picker", lambda frame: picker_match(frame, picker), points,
                   timeout=30, allow_low_color_resource=True)
        require_source_unchanged(save, encoded, stamp)
        report["measured_save_sha256"] = sha(save)
    job, = report["processes"]
    if job["exit_code"] != 0 or job["forced_cleanup"] or not job["cleaned"]:
        raise ValueError("未正常退出")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--dosbox", type=Path)
    target.add_argument("--game", type=Path)
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--bootstrap", type=Path)
    parser.add_argument("--mode", required=True, choices=("mixed", "manual", "active"))
    parser.add_argument("--first-save", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.dosbox and not args.bootstrap:
        parser.error("DOSBox-X requires --bootstrap")
    owned_job_required()
    original = (ROOT / "original_game").resolve(strict=True)
    work = args.output.resolve()
    base = (ROOT / "build/test-artifacts" / ("dosbox-reference/fd2" if args.dosbox else "runs")).resolve()
    if base not in work.parents or original in work.parents or original == work:
        parser.error("output must be in the correct evidence root")
    before = hashes(original)
    stamps = {p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
    work.mkdir(parents=True)
    report = dict(kind="original" if args.dosbox else "sdl", mode=args.mode, inputs=[], checkpoints=[],
                  processes=[], ok=False)
    print(work, flush=True)
    try:
        run_case(args, original, work, report)
        report["ok"] = True
    except Exception as exc:
        report["error"] = repr(exc)
        raise
    finally:
        report["original_unchanged"] = before == hashes(original) and stamps == {
            p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
        report["ok"] &= report["original_unchanged"]
        (work / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    if not report["ok"]:
        raise AssertionError("original files changed")
    print(report["mode"], report["kind"], [p.get("selected", p["kind"]) for p in report["checkpoints"]])


if __name__ == "__main__":
    main()
