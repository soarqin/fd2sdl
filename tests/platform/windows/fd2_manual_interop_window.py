"""Windows 四槽互读。每次只运行一端，下一次冷启动使用对端的整档。"""
import argparse
import json
from pathlib import Path

from fd2_opening_window import ROOT, capture_session, hashes, owned_job_required, sha
from fd2_manual_interop import project, route, seed, transfer
from fd2_opening_evidence import check_window_steps, read_capture
from fd2_save_checks import decode_save
from fd2_transition_oracle import (hotel_menu_match, notice_match, notice_resources, picker_image,
                                   picker_match, resources, town_images)
from run_original_battle_menu import save_checkpoint, wait_state, wait_title
from run_original_comparison import compare, title_templates
from run_original_end_turn import round_assets
from run_original_load import require_source_unchanged, wait_measured_save
from run_original_transition import town_match


def prepare(original, plain, index):
    title, middle, hotel, end = project(plain, index)
    # 26152 在进城时只装载一次底图。265ec 每次重绘从当前关号取标记位置。
    entry = resources(original, title["stage"])
    towns = []
    for state in (title, hotel):
        layout = entry if state is title else resources(original, state["stage"])
        mixed = dict(layout, background=entry["background"])
        towns.append(dict(towns=[town_images(original, mixed, state, 0)]))
    assets = entry
    labels = title_templates(original/"FDOTHER.DAT")[3]
    field = round_assets(original)
    notices = {n: notice_resources(original, assets, n) for n in (585, 586, 478, 660)}

    def menu(frame, selected, fragment):
        commands = hotel_menu_match(frame, assets, selected)
        notice = notice_match(frame, notices[fragment], field)
        return dict(commands, notice=notice) if commands and notice else None

    def match(kind, value, data):
        if kind == "picker":
            page = picker_image(assets, data, value)
            return lambda frame: picker_match(frame, page)
        if kind == "town":
            return lambda frame: town_match(frame, towns[value], 0)
        if kind == "title":
            return lambda frame: dict(kind="title", selected=value) if compare(labels[value], frame)["ok"] else None
        if kind == "hotel":
            return lambda frame: menu(frame, *value)
        if kind in ("write", "load"):
            return lambda frame: notice_match(frame, notices[660 if kind == "write" else 478], field)
        raise ValueError(kind)

    steps = []
    for name, key, kind, value in route(index):
        if kind == "write":
            plain = middle if name == "title-copy-notice" else end
        steps.append((name, key, kind, match(kind, value, plain), plain))
    return labels[0], steps


def exercise(capture, save, initial, report, title, steps):
    guard = initial, save.stat().st_mtime_ns
    for name, key, kind, predicate, expected in steps:
        if key is None:
            frame = wait_title(capture, title, timeout=90)
            save_checkpoint(capture, name, frame, {"kind": "title"}, report["checkpoints"])
        else:
            capture.key(key)
            if kind == "write":
                actual = wait_measured_save(save, *guard)
                guard = save.read_bytes(), save.stat().st_mtime_ns
                snapshot = capture.artifacts / ("title.SAV" if name == "title-copy-notice" else "hotel.SAV")
                snapshot.write_bytes(guard[0])
                if actual != expected or decode_save(snapshot) != expected:
                    raise AssertionError(f"unexpected slot or container bytes at {name}")
                report["saves"][snapshot.name] = sha(snapshot)
            wait_state(capture, name, predicate, report["checkpoints"],
                       allow_low_color_resource=kind == "picker")
        require_source_unchanged(save, *guard)
    report["measured_save_sha256"] = sha(save)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    target = parser.add_mutually_exclusive_group(required=True)
    target.add_argument("--dosbox", type=Path)
    target.add_argument("--game", type=Path)
    parser.add_argument("--bootstrap", type=Path)
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--slot", type=int, choices=range(4), required=True)
    inputs = parser.add_mutually_exclusive_group(required=True)
    inputs.add_argument("--pairs", type=Path, nargs=3)
    inputs.add_argument("--previous", type=Path)
    args = parser.parse_args()
    if (args.dosbox and not args.bootstrap) or bool(args.pairs) != (args.slot == 0):
        parser.error("DOSBox-X requires --bootstrap. Use --pairs for slot 0, then --previous.")
    owned_job_required()
    original = (ROOT/"original_game").resolve(strict=True)
    work = args.output.resolve()
    base = ROOT/"build/test-artifacts"/("dosbox-reference/fd2" if args.dosbox else "runs")
    if base.resolve(strict=True) != base or base not in work.parents or original in work.parents or work == original:
        parser.error("use a fresh directory under the local evidence root")
    side = "original" if args.dosbox else "sdl"
    initial, source = (seed(args.pairs, side) if args.pairs else transfer(args.previous, side, args.slot))
    work.mkdir(parents=True)
    (work/"input.SAV").write_bytes(initial)
    title, steps = prepare(original, decode_save(work/"input.SAV"), args.slot)
    before = hashes(original)
    stamps = {p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
    report = dict(kind=side, slot=args.slot, source=source, verified=False, collected=False,
                  checkpoints=[], inputs=[], processes=[], saves={})
    path = work/"report.json"
    try:
        with capture_session(args, original, work, report, initial) as (capture, save):
            for tool in ("fd2_manual_interop", "fd2_transition_oracle", "run_original_transition"):
                file = ROOT/"tools"/(tool+".py")
                report["tools"][str(file.relative_to(ROOT))] = sha(file)
            exercise(capture, save, initial, report, title, steps)
        report["collected"] = True
    except Exception as exc:
        report["error"] = repr(exc)
        raise
    finally:
        report["original_unchanged"] = before == hashes(original) and stamps == {
            p.name: p.stat().st_mtime_ns for p in original.glob("*.SAV")}
        report["collected"] &= report["original_unchanged"]
        path.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    record, deliveries, exe = read_capture(work, side, args.game)
    if not record["collected"] or exe != record["exe_sha256"] or sha(work/"input.SAV") != record["pre_start_save"]:
        raise AssertionError("changed sources")
    points = check_window_steps(record, deliveries, [(name, key) for name, key, *_ in steps])
    report["verified"] = True
    path.write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
    print(side, args.slot, len(points), report["measured_save_sha256"])


if __name__ == "__main__":
    main()
