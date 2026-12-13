"""首战自然第 2 回合档出发，连续 END，逐页确认增援并保存到下一回合。"""
import argparse
import json
from pathlib import Path
import tempfile

from PIL import ImageChops

from fd2_opening_window import capture_session
from fd2_opening_evidence import ORIGINAL, sha, verify_run
from fd2_opening_oracle import build_pages, geometry, page_match
from fd2_opening_reload import resume
from fd2_reinforcement_evidence import (STAGE0_TURNS, BattleNotices, check_neighbor, check_turn, empty_neighbor,
                                        leader_focus, neighbor_oracle, resources, reward_key, verify_reward_writes)
from fd2_save_checks import decode_save
from fd2_turn_evidence import verify_first_end
from fd2_wait_evidence import Walk, route as walk_route, wait_save
from fd2_windows_job import owned_job_required
from run_g2_battle_check import series
from run_g4_detail_check import series_checkpoint
from run_original_battle_menu import match_indexed, wait_state, save_checkpoint
from run_original_comparison import hashes, title_templates
from run_original_end_turn import META, RoundOracle, round_assets, round_number_template
from run_original_load import require_source_unchanged
from run_original_opening import save_at_cursor
from run_original_result import result_templates
from verify_fd2_reinforcements import (compare_frames, counter_comparison, counter_variants, resume_source,
                                       verify as verify_turns, walk_source)


def walk(capture, save, initial, report, oracle, checkpoint, stamp):
    inputs = iter(walk_route(east=oracle.east))
    for name, key in inputs:
        if not key:
            break
        capture.key(key)
        checkpoint(name, lambda f: oracle.match(name, f))
    points = report["checkpoints"]
    report["walk"] = {}
    with series(capture, report["walk"], interval_ms=33, max_ms=45000, frame_limit=1350, prefix="walk") as scope:
        series_checkpoint(capture, scope, "armed", lambda f: oracle.match("armed", f), points,
                          timeout=4, uniform_pixels=True)
        require_source_unchanged(save, initial, stamp)
        for name, key in inputs:
            capture.key(key)
            series_checkpoint(capture, scope, name, lambda f: oracle.match(name, f), points,
                              timeout=8, uniform_pixels=True)
            require_source_unchanged(save, initial, stamp)
            if name == "acted":
                break
    for name, key in inputs:
        capture.key(key)
        checkpoint(name, lambda f: oracle.match(name, f))


def collect_turn(capture, save, initial, state, assets, data, report, titles, *, settlement=None):
    turn = state[META]
    prefix = f"end-{turn:03d}"
    points = report["checkpoints"]
    stamp = save.stat().st_mtime_ns
    item = dict(turn=turn, story=[], rewards=[], input_sha256=sha(save))
    report["turns"].append(item)
    east = turn == 3 and "--after-walk" in report["argv"]
    focus = (196, 28) if east else tuple(4 + 24*i for i in state[META+7:META+9])
    oracle = RoundOracle(assets, focus)

    def checkpoint(name, predicate, **options):
        point = wait_state(capture, name, predicate, points, **options)
        require_source_unchanged(save, initial, stamp)
        return point

    capture.key("ENTER")
    checkpoint(prefix + "-menu", lambda f: oracle.menu(f, 0))
    capture.key("DOWN")
    checkpoint(prefix + "-end", lambda f: oracle.menu(f, 3))
    capture.key("ENTER")
    checkpoint(prefix + "-yes", lambda f: oracle.buttons(f, 0))
    dialogs = data["by_turn"][turn]
    banners = {k: round_number_template(ORIGINAL / "FDOTHER.DAT", assets["palette"], turn+1, k)
               for k in (90, 91)}
    defeat = data["defeat"]
    notices = BattleNotices(ORIGINAL, assets, data, turn)

    def response(frame):
        if len(item["story"]) < len(dialogs):
            return page_match(frame, dialogs[len(item["story"])], assets)
        detail = notices.accept(frame)
        if detail or notices.pending:
            return detail
        if max(high for _, high in ImageChops.difference(defeat[0], frame).getextrema()) <= 3:
            return dict(kind="defeat", frame=0)
        if settlement is not None:
            found = settlement.match("story-00", frame)
            if found:
                return dict(found, kind="victory")
        for k, banner in banners.items():
            found = match_indexed(frame, banner, (120, 84))
            if found["ok"]:
                return dict(kind="round_banner", turn=turn+1, resource=k, **found)

    with series(capture, item, interval_ms=33, max_ms=120000, frame_limit=3600, prefix=prefix) as scope:
        series_checkpoint(capture, scope, prefix + "-armed", lambda f: oracle.buttons(f, 0), points,
                          timeout=4, uniform_pixels=True)
        require_source_unchanged(save, initial, stamp)
        capture.key("ENTER")
        while True:
            name = prefix + f"-response-{len(item['story']) + len(item['rewards']):02d}"
            _, detail = series_checkpoint(capture, scope, name, response, points, timeout=105, uniform_pixels=True)
            require_source_unchanged(save, initial, stamp)
            if detail["kind"] == "defeat":
                series_checkpoint(capture, scope, prefix + "-game-over",
                                  lambda f: dict(kind="game_over") if
                                  max(hi for _, hi in ImageChops.difference(defeat[1], f).getextrema()) <= 3
                                  else None, points, timeout=10, uniform_pixels=True)
                item["defeat"] = True
                break
            if detail["kind"] == "round_banner":
                item["next_turn"] = detail["turn"]
                break
            if detail["kind"] == "victory":
                item["victory"] = True
                break
            if detail["kind"] in ("reward_resource_wait", "retreat_wait", "villager_wait"):
                item["rewards"].append(reward_key(detail))
            else:
                item["story"].append([detail["fragment"], detail["token_offset"]])
            capture.key("ENTER")
    if item.get("victory"):
        return None
    if item.get("defeat"):
        title = capture.wait(titles[0], blank_transition=True, timeout=75)
        save_checkpoint(capture, prefix + "-return-title", title, {"kind": "title"}, points)
        require_source_unchanged(save, initial, stamp)
        report["measured_save_sha256"] = sha(save)
        return None
    frame, detail = checkpoint(prefix + "-control", lambda f: leader_focus(f, assets), timeout=30)
    moved = east or turn == 2 and "walk" in report
    target = empty_neighbor(frame, detail["focus_screen"], state, assets, data,
                            leader=(9 if east else 7, 12) if moved else None)
    item["save_target"] = target
    capture.key(target["key"])
    oracle = neighbor_oracle(target, assets, data)
    checkpoint(prefix + "-empty", oracle.closed_browse)
    measured = save_at_cursor(capture, checkpoint, report, oracle, save, initial, stamp, prefix+"-save")
    path = capture.artifacts / f"turn-{turn+1:03d}.SAV"
    path.write_bytes(save.read_bytes())
    if decode_save(path) != measured:
        raise AssertionError("changed save after measurement")
    item["state"] = check_turn(measured, turn+1, data, state)
    check_neighbor(target, item["state"])
    if moved:
        wait_save(measured, east=east)
    verify_reward_writes(state, measured, item["rewards"])
    if item["state"]["focus"] != target["world"]:
        raise AssertionError("saved cursor different from observed navigation")
    item["output_sha256"] = report["measured_save_sha256"] = sha(path)
    return measured


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--reference", type=Path)
    parser.add_argument("--first-end", type=Path)
    parser.add_argument("--counter-from", type=Path, help="从空档首胜记录反查第 5 或 7 回合，复跑反击奖励")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--walk-reference", type=Path, help="离线核验原版第 2 回合移动与待机，再复跑 SDL")
    kind = parser.add_mutually_exclusive_group(required=True)
    kind.add_argument("--dosbox", type=Path)
    kind.add_argument("--game", type=Path)
    parser.add_argument("--bootstrap", type=Path)
    parser.add_argument("--resume-sdl", type=Path, help="复核中断前的连续存档，独立重启 SDL")
    parser.add_argument("--until", type=int, choices=STAGE0_TURNS, default=7)
    parser.add_argument("--walk", action="store_true", help="第 2 回合先试走、取消、待机，检查存档禁用")
    parser.add_argument("--after-walk", type=Path, help="从原版移动待机后的第 3 回合档继续，向右两格后待机")
    parser.add_argument("--resume-from", action="append", type=Path, help="按顺序复核原版前段，从末档连续 END")
    args = parser.parse_args()
    owned_job_required()
    counter = None
    if args.counter_from:
        if (not args.game or args.until not in (6, 8) or args.reference or args.first_end or args.resume_from or
                args.walk_reference or args.after_walk or args.resume_sdl or args.walk):
            parser.error("--counter-from requires an independent SDL replay with --until 6 or 8")
        from fd2_settlement_evidence import victory_inputs
        args.reference, args.first_end, segments, _ = victory_inputs(args.counter_from)
        matches = [i for i, p in enumerate(segments) if (p/f"turn-{args.until:03d}.SAV").is_file()]
        if len(matches) != 1 or not matches[0]:
            parser.error("missing unique original counterattack recording")
        args.resume_from = segments[:matches[0]]
        counter = segments[matches[0]]
    if not args.reference or not args.first_end:
        parser.error("--reference and --first-end required")
    if args.dosbox and not args.bootstrap:
        parser.error("--bootstrap required for recording")
    if args.resume_sdl and not args.game:
        parser.error("--resume-sdl requires an SDL candidate")
    if args.resume_sdl and args.walk:
        parser.error("--walk requires a fresh turn 2")
    if args.after_walk and (args.walk or args.resume_sdl or args.until < 4):
        parser.error("--after-walk requires a separate run to turn 4 or later")
    if args.resume_from and (args.walk or args.after_walk or args.resume_sdl):
        parser.error("--resume-from cannot be combined with another route")
    if args.walk_reference and (not args.walk or args.until != 3 or not args.game):
        parser.error("--walk-reference requires --game --walk --until 3")
    if not args.output and not args.walk_reference and not counter:
        parser.error("--output is required for recording")
    assets = round_assets(ORIGINAL)
    verify_run(args.reference, build_pages(ORIGINAL, assets), geometry(ORIGINAL), "original", None)
    first = args.reference / "natural-stage0-measured.SAV"
    _, state, receipt = verify_first_end(args.first_end, "original", None, first, assets)
    source = args.first_end / "measured.SAV"
    data = resources(ORIGINAL, assets)
    data["defeat"] = result_templates(ORIGINAL, assets)["defeat"]
    titles = title_templates(ORIGINAL / "FDOTHER.DAT")[3]
    check_turn(state, 2, data)
    oracle = Walk(ORIGINAL, state, assets, data) if args.walk else None
    protected = [ORIGINAL, args.reference, args.first_end]
    if args.after_walk:
        source, receipt = walk_source(args.after_walk, source, data, assets)
        state = decode_save(source)
        oracle = Walk(ORIGINAL, state, assets, data)
        protected.append(args.after_walk)
    if args.resume_from:
        source, receipt = resume_source(args.resume_from, source, data, assets)
        state = decode_save(source)
        if state[META] >= args.until:
            parser.error("restart must include at least one new turn")
        protected.extend(args.resume_from)
    if args.walk_reference:
        original, expected = verify_turns(args.walk_reference, "original", None, source, data, assets)
        if "walk_frames" not in original or original["result"] != "saved_turn_3":
            parser.error("expected original move, WAIT and turn 3 Save")
        protected.append(args.walk_reference)
    if counter:
        original, expected = verify_turns(counter, "original", None, source, data, assets)
        if state[META]+1 != args.until or original["result"] != f"saved_turn_{args.until}":
            parser.error("expected one complete turn with reward and save")
        references = [(original, expected), *counter_variants(counter, source, data, assets)]
        protected.extend([args.counter_from, *segments])
        protected.extend(Path(summary["directory"]) for summary, _ in references[1:])
    if args.resume_sdl:
        prefix, _ = verify_turns(args.resume_sdl, "sdl", args.game, source, data, assets, prefix=True)
        start = prefix["last_saved_turn"]
        if start >= args.until:
            parser.error("restart must include at least one new turn")
        source = args.resume_sdl / f"turn-{start:03d}.SAV"
        state = decode_save(source)
        check_turn(state, start, data)
        receipt = dict(directory=str(args.resume_sdl.resolve()), report_sha256=prefix["report_sha256"],
                       save_sha256=prefix["turns"][-1]["save_sha256"], restart_turn=start)
        protected.append(args.resume_sdl)
    if not 1 <= args.until - state[META] <= 5:
        parser.error("a recording covers one to five turns, use --resume-from for longer routes")
    work = (args.output or ORIGINAL.parent/"build/test-artifacts/runs/fd2-walk").resolve()
    for path in protected:
        if work == path.resolve() or path.resolve() in work.parents:
            parser.error("output aliases a read-only source")
    work.mkdir(parents=True, exist_ok=not args.output)
    if not args.output:
        work = Path(tempfile.mkdtemp(dir=work, prefix="walk-"))
    print(work, flush=True)
    report = dict(kind="original" if args.dosbox else "sdl", collected=False, title_menu_count=3,
                  inputs=[], checkpoints=[], processes=[], load_available=True, turns=[], source=receipt)
    initial = source.read_bytes()
    before = hashes(ORIGINAL)
    stamps = {p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")}
    try:
        with capture_session(args, ORIGINAL.resolve(), work, report, initial) as (capture, save):
            focus = tuple(4+24*i for i in state[META+7:META+9])
            checkpoint, stamp = resume(capture, save, initial, assets, focus, report["checkpoints"], titles)
            if oracle:
                walk(capture, save, initial, report, oracle, checkpoint, stamp)
            while state[META] < args.until:
                state = collect_turn(capture, save, initial, state, assets, data, report, titles)
                if state is None:
                    print("defeat and return to title", flush=True)
                    break
                initial = save.read_bytes()
                print("turn", state[META], "actors", state[META+1], "party", state[META+9],
                      "story waits", len(report["turns"][-1]["story"]), sha(save), flush=True)
        report["collected"] = True
    except Exception as error:
        report["error"] = repr(error)
        raise
    finally:
        report["original_unchanged"] = before == hashes(ORIGINAL) and sha(source) == receipt["save_sha256"] and stamps == {
            p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")}
        report["collected"] &= report["original_unchanged"]
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf8")
    if not report["collected"]:
        raise AssertionError("unexpected source change")
    if args.walk_reference or counter:
        actual, images = verify_turns(work, "sdl", args.game, source, data, assets)
        if counter:
            before = decode_save(source)
            checks = [counter_comparison(before, assets, ref, (actual, images)) for ref in references]
            result = checks[0]
            result["scope"] = "same input; cursor, reward, HP and complete save against one original run"
            result["matched_reports"] = [c["original"]["report_sha256"] for c in checks if c["matched"]]
            result["regression_passed"] = bool(result["matched_reports"])
            result["alternatives"] = checks[1:]
            (work/"comparison.json").write_text(json.dumps(result, indent=2), encoding="utf8")
            if not result["regression_passed"]:
                raise AssertionError("no original run matches the counter reward, cursor and complete save")
            print("matched counter recording:", *result["matched_reports"])
            return
        frames = compare_frames(expected, images)
        same = original["turns"][0].get("save_sha256") == actual["turns"][0].get("save_sha256")
        result = dict(original=original, sdl=actual, frames=frames, save_equal=same,
                      scope="cancel, WAIT, disabled Save, turn 3 control and full save. Dynamic pixels recorded separately.")
        (work/"comparison.json").write_text(json.dumps(result, indent=2), encoding="utf8")
        if actual["result"] != original["result"] or frames["original_only"] or frames["sdl_only"]:
            raise AssertionError("different turns or resource sequence")
        if not same:
            raise AssertionError("different save after WAIT")


if __name__ == "__main__":
    main()
