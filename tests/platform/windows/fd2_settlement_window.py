"""实窗重启、首战及第 1 关结算、酒店存读档与连续回合。"""
import argparse
import json
from pathlib import Path
import tempfile
import time

from fd2_opening_window import capture_session
from fd2_opening_evidence import ORIGINAL, sha
from fd2_opening_reload import resume
from fd2_settlement_evidence import (prepare_route, restart_focus, restart_step, restart_menu, restart_leader,
                                     verify_settlement, village_options)
from fd2_save_checks import decode_save
from fd2_reinforcement_evidence import VILLAGE_TURNS, check_turn, village_resources
from fd2_reinforcement_window import collect_turn
from fd2_windows_job import owned_job_required
from run_g2_battle_check import series
from run_g4_detail_check import series_checkpoint
from run_original_battle_menu import save_checkpoint, wait_state
from run_original_comparison import hashes
from run_original_end_turn import META, RoundOracle
from run_original_load import check_active_load_measurement, require_source_unchanged, wait_measured_save
from run_original_opening import save_at_cursor
from run_original_result import result_templates
from run_original_transition import exercise
from verify_fd2_defeat_frames import live_defeat_sample
from verify_fd2_reinforcements import compare_frames, resume_source


def settle(capture, save, initial, oracle, report, audio=None):
    points = report["checkpoints"]
    checkpoint, stamp = resume(capture, save, initial, oracle.assets, oracle.focus, points, oracle.titles,
                               cursor_frames=getattr(oracle, "resume_frames", ()))
    if audio:
        audio.checkpoint("restored")
    if "turn_reports" in oracle.identity:
        # 此处仍可能战败或进入下一回合。只在原资源的第一张胜利页实际出现后继续。
        report["turns"] = []
        oracle.field["defeat"] = result_templates(ORIGINAL, oracle.assets)["defeat"]
        collect_turn(capture, save, initial, oracle.before, oracle.assets, oracle.field, report,
                     oracle.titles, settlement=oracle)
        if report["turns"][0].get("victory"):
            finish_town(capture, save, initial, stamp, oracle, report, oracle.after_first_page())
        return
    commands = iter(list(oracle.steps())[3:])
    for name, key in commands:
        if not key:
            break
        capture.key(key)
        checkpoint(name, lambda f: oracle.match(name, f))
    # 战败完全显现后立即切换下一张，33 ms 抽样会跨过第一张的最后一帧。
    defeat = "defeat_slot" in oracle.identity
    with series(capture, report, interval_ms=16 if defeat else 33, max_ms=30000 if defeat else 90000,
                frame_limit=2700, prefix="finish") as scope:
        def response(name, timeout):
            extra = live_defeat_sample if name == "defeat" and report["kind"] == "sdl" else None
            series_checkpoint(capture, scope, name, lambda f: oracle.match(name, f), points,
                              timeout=timeout, uniform_pixels=True, between=extra)
            require_source_unchanged(save, initial, stamp)

        series_checkpoint(capture, scope, "armed", lambda f: oracle.match("armed", f), points,
                          timeout=5, uniform_pixels=True)
        require_source_unchanged(save, initial, stamp)
        name, key = next(commands)
        capture.key(key)
        response(name, 15 if defeat else 75)
        while defeat and name.startswith("story-"):
            name, key = next(commands)
            capture.key(key)
            response(name, 10)
        if name == "defeat":
            series_checkpoint(capture, scope, "game-over", lambda f: oracle.match("game-over", f), points,
                              timeout=10, uniform_pixels=True)
            require_source_unchanged(save, initial, stamp)
    if name == "defeat":
        title = capture.wait(oracle.titles[0], blank_transition=True, timeout=75)
        save_checkpoint(capture, "return-title", title, {"kind": "return-title"}, points)
        require_source_unchanged(save, initial, stamp)
        report["measured_save_sha256"] = sha(save)
        return
    if "timed_pages" in report:
        time_dialogue(capture, save, initial, stamp, oracle, report, commands)
    elif oracle.identity.get("terminal"):
        finish_ending(capture, save, initial, stamp, oracle, report, commands, audio)
    else:
        finish_town(capture, save, initial, stamp, oracle, report, commands)


def time_dialogue(capture, save, initial, stamp, oracle, report, commands):
    """只取缺时钟的相邻页。每段开头要先在同一 WGC 流中认出送键前页面。"""
    targets = report["timed_pages"]
    blocks = report["timed_series"] = []
    page = 0
    while page < targets[-1]:
        first = next(i for i in targets if i > page)
        while page+1 < first:
            name, key = next(commands)
            page += 1
            if (name, key) != (f"story-{page:02d}", "ENTER"):
                raise ValueError("unexpected dialogue step")
            capture.key(key)
            wait_state(capture, name, lambda f: oracle.match(name, f), report["checkpoints"], timeout=60)
            require_source_unchanged(save, initial, stamp)
        last = first
        for n in targets:
            if n > last+3 or n >= first+12:
                break
            if n > last:
                last = n
        label = f"timing-{first:02d}"
        block = dict(first=first, last=last, anchor=[])
        blocks.append(block)
        with series(capture, block, interval_ms=33, max_ms=100000, frame_limit=3200, prefix=label) as scope:
            current = f"story-{page:02d}"
            series_checkpoint(capture, scope, label+"-ready", lambda f: oracle.match(current, f),
                              block["anchor"], timeout=8, uniform_pixels=True)
            require_source_unchanged(save, initial, stamp)
            while page < last:
                name, key = next(commands)
                page += 1
                if (name, key) != (f"story-{page:02d}", "ENTER"):
                    raise ValueError("unexpected timed dialogue step")
                capture.key(key)
                down = report["inputs"][-1]["delivery"]["down_tick_ms"]
                series_checkpoint(capture, scope, name, lambda f: oracle.match(name, f),
                                  report["checkpoints"], timeout=60, uniform_pixels=True)
                if report["checkpoints"][-1]["series_frame"]["arrival_tick_ms"] <= down:
                    raise AssertionError("matched an old frame before advancing")
                require_source_unchanged(save, initial, stamp)
    report["measured_save_sha256"] = sha(save)


def finish_ending(capture, save, initial, stamp, oracle, report, commands, audio=None):
    for name, key in commands:
        if key:
            capture.key(key)
        if name == "terminal-held":
            time.sleep(0.6)
        # 先核首张人物卡，再允许一次按键。字幕按资源顺序等待，每张只取一次。
        timeout = 100 if name.startswith("credits-") else 60 if name.startswith("story-") else 45
        wait_state(capture, name, lambda frame: oracle.match(name, frame), report["checkpoints"],
                   timeout=timeout, allow_low_color_resource=name.startswith(("logo", "caption-", "terminal")))
        require_source_unchanged(save, initial, stamp)
        if audio:
            from fd2_settlement_audio import EXCERPTS
            audio.checkpoint(name)
            if name == EXCERPTS[audio.name][2]:
                break
    report["measured_save_sha256"] = sha(save)


def finish_town(capture, save, initial, stamp, oracle, report, commands):
    points = report["checkpoints"]
    measured = None
    for name, key in commands:
        capture.key(key)
        if name == "saved":
            measured = wait_measured_save(save, initial, stamp)
            initial, stamp = save.read_bytes(), save.stat().st_mtime_ns
            (capture.artifacts/"hotel.SAV").write_bytes(initial)
            report["measured_save_sha256"] = sha(save)
            state = oracle.manual_state(oracle.before, measured)
            report["slot"] = {k: state[k] for k in ("stage", "count", "resource")}
        wait_state(capture, name, lambda f: oracle.match(name, f, measured), points,
                   timeout=60 if name.startswith("story-") or name == "town" else 15,
                   allow_low_color_resource=name in ("picker", "reopened") or
                   (name == "saved" and 410 in oracle.notices))
        require_source_unchanged(save, initial, stamp)


def restart(capture, save, initial, oracle, report, state):
    focus = restart_focus(state)
    key, target = restart_step(state)
    checkpoint, stamp = resume(capture, save, initial, oracle.assets, focus, report["checkpoints"], oracle.titles,
                               cursor_frames=oracle.assets.get("resume_cursor", ()))
    route = []
    if state[META+2] == 19:
        capture.key("RIGHT")
        checkpoint("measurement-leader", lambda f: restart_leader(f, oracle.assets))
        route.append(("RIGHT", (focus[0]+24, focus[1])))
    capture.key(key)
    menu = restart_menu(oracle.assets, state, target)
    checkpoint("measurement-"+key.lower()+"-empty", menu.closed_browse)
    measured = save_at_cursor(capture, checkpoint, report, menu, save, initial, stamp)
    (capture.artifacts/"measured.SAV").write_bytes(save.read_bytes())
    report["measured_save_sha256"] = sha(save)
    report["comparison"] = check_active_load_measurement(state, measured, route+[(key, target)])


def advance(capture, save, initial, oracle, report, state, data, until):
    report["turns"] = []
    focus = tuple(4+24*i for i in state[META+7:META+9])
    resume(capture, save, initial, oracle.assets, focus, report["checkpoints"], oracle.titles)
    while state[META] < until:
        state = collect_turn(capture, save, initial, state, oracle.assets, data, report, oracle.titles)
        if state is None:
            print("village defeat and return to title", flush=True)
            break
        initial = save.read_bytes()
        print("village turn", state[META], "actors", state[META+1], "story", len(report["turns"][-1]["story"]),
              "losses", len(report["turns"][-1]["rewards"]), sha(save), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--driver", type=Path, required=True)
    parser.add_argument("--output", type=Path)
    start = parser.add_mutually_exclusive_group(required=True)
    start.add_argument("--source", type=Path)
    start.add_argument("--victory-reference", type=Path, help="以本轮空档首胜原版回执复跑 SDL 并核验酒店档")
    kind = parser.add_mutually_exclusive_group(required=True)
    kind.add_argument("--dosbox", type=Path)
    kind.add_argument("--game", type=Path)
    parser.add_argument("--bootstrap", type=Path)
    parser.add_argument("--hotel", type=Path, help="用本轮原版酒店档从标题 LOAD，验证四槽与第 1 关入场")
    parser.add_argument("--entry", type=Path, help="从本轮原版第 1 关活动档 CONTINUE 后再保存")
    parser.add_argument("--until", type=int, choices=VILLAGE_TURNS, help="第 1 关从活动档连续 END 至指定回合")
    parser.add_argument("--village-from", action="append", type=Path, help="按顺序复核第 1 关各段原版 END 后继续")
    parser.add_argument("--time-pages", type=int, nargs="+", help="结算翻页的目标页号，最后一处取证即停")
    args = village_options(parser)
    owned_job_required()
    if args.dosbox and not args.bootstrap:
        parser.error("--bootstrap required for recording")
    if args.until and not args.entry:
        parser.error("--until requires --entry")
    if args.village_from and not args.until:
        parser.error("--village-from requires --until")
    if not args.output and not args.victory_reference:
        parser.error("--output required for recording")
    mode, source, receipt, oracle, prepared = prepare_route(args)
    if args.time_pages is not None and (
            not args.archive_case or mode != "settle" or args.defeat_slot is not None or args.audio_excerpt or
            args.time_pages != sorted(set(args.time_pages)) or not 1 <= args.time_pages[0] or
            args.time_pages[-1] >= len(oracle.pages)):
        parser.error("--time-pages needs increasing nonzero pages of an archived victory")
    # 上游配对目录和本次输出可同属一批。实际原版存档与配对目录都必须保持只读。
    from fd2_stage_settlement import UPSTREAM
    origin = args.source.resolve(strict=True)
    protected = [ORIGINAL.resolve(), origin if args.archive_case in UPSTREAM else origin.parent, source.parent]
    protected.extend(p.resolve(strict=True) for p in (args.hotel, args.entry, args.turns,
                                                     args.victory, args.next_entry, args.opening, args.first_end,
                                                     *(args.resume_from or ())) if p)
    if args.until:
        state = decode_save(source)
        data = village_resources(ORIGINAL, oracle.assets, state)
        data["defeat"] = result_templates(ORIGINAL, oracle.assets)["defeat"]
        check_turn(state, 1, data)
        if args.village_from:
            protected.extend(d.resolve(strict=True) for d in args.village_from)
            source, receipt = resume_source(args.village_from, source, data, oracle.assets)
            state = decode_save(source)
        if not 1 <= args.until-state[META] <= 5:
            parser.error("each recording must advance one to five turns")
    if args.victory_reference:
        protected.append(args.victory_reference.resolve(strict=True))
        expected, left = verify_settlement(args.victory_reference, "original", None, oracle)
        if expected["result"] != "hotel_saved":
            parser.error("expected an original victory with a confirmed hotel save")
    work = (args.output or ORIGINAL.parent/"build/test-artifacts/runs/fd2-victory").resolve()
    for path in protected:
        if work == path or path in work.parents:
            parser.error("output aliases a read-only source")
    work.mkdir(parents=True, exist_ok=not args.output)
    if not args.output:
        work = Path(tempfile.mkdtemp(dir=work, prefix="victory-"))
    print(work, flush=True)
    report = dict(kind="original" if args.dosbox else "sdl", collected=False, title_menu_count=3,
                  inputs=[], checkpoints=[], processes=[], load_available=True, source=receipt)
    if args.time_pages is not None:
        report["timed_pages"] = args.time_pages
    original_bytes = source.read_bytes()
    initial = oracle.encoded if mode == "settle" and (args.turns or args.archive_case) else original_bytes
    before = hashes(ORIGINAL)
    stamps = {p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")}
    try:
        with capture_session(args, ORIGINAL.resolve(), work, report, initial) as (capture, save):
            if args.until:
                advance(capture, save, initial, oracle, report, state, data, args.until)
            elif mode == "restart":
                restart(capture, save, initial, oracle, report, decode_save(source))
            elif mode == "deploy":
                exercise(capture, prepared, save, [initial, save.stat().st_mtime_ns], report, record_title=True)
                report["measured_save_sha256"] = report["completed_save"]["sha256"]
            else:
                if args.audio_excerpt:
                    from fd2_settlement_audio import Excerpt
                    audio = Excerpt(capture, report, args.audio_excerpt)
                    report["tools"]["tools/fd2_settlement_audio.py"] = sha(
                        ORIGINAL.parent / "tools/fd2_settlement_audio.py")
                    try:
                        settle(capture, save, initial, oracle, report, audio)
                        audio.finish()
                    except BaseException:
                        audio.abort()
                        raise
                else:
                    settle(capture, save, initial, oracle, report)
        report["collected"] = True
    except Exception as exc:
        report["error"] = repr(exc)
        raise
    finally:
        report["original_unchanged"] = before == hashes(ORIGINAL) and source.read_bytes() == original_bytes and stamps == {
            p.name: p.stat().st_mtime_ns for p in ORIGINAL.glob("*.SAV")}
        report["collected"] &= report["original_unchanged"]
        (work/"report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf8")
    if not report["collected"]:
        raise AssertionError("unexpected source change")
    if args.victory_reference:
        actual, right = verify_settlement(work, "sdl", args.game, oracle)
        frames = compare_frames(left, right)
        same = expected["save_sha256"] == actual.get("save_sha256")
        comparison = dict(original=expected, sdl=actual, frames=frames, save_equal=same,
                          scope="victory dialogue, town, hotel write and full save, timing and pixels reported separately")
        (work/"comparison.json").write_text(json.dumps(comparison, indent=2), encoding="utf8")
        print("Victory frame differences:", len(frames["different"]), "identical hotel save:", same)
        if (not same or actual["result"] != "hotel_saved" or expected["slot"] != actual["slot"] or
                frames["original_only"] or frames["sdl_only"]):
            raise AssertionError("victory, hotel or save differs from the original")
    print(len(report["checkpoints"]), report.get("slot"), report["measured_save_sha256"])


if __name__ == "__main__":
    main()
