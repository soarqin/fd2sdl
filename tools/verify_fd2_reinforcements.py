"""离线复核自然 END 证据，逐页检查原图、输入、读写链和战败返回。"""
import argparse
import hashlib
import json
from pathlib import Path

from PIL import Image, ImageChops

from fd2_opening_evidence import ORIGINAL, TEMPLATE_UNWRITTEN, check_window_steps, logical_frame, read_capture, sha
from fd2_opening_oracle import page_match
from fd2_reinforcement_evidence import (STAGE0_TURNS, VILLAGE_TURNS, BattleNotices, check_neighbor, check_turn,
                                        empty_neighbor, leader_focus, neighbor_oracle, resources, reward_key,
                                        verify_reward_writes, village_resources)
from fd2_save_checks import decode_save
from fd2_wait_evidence import Walk, route as walk_route, wait_save
from run_original_battle_animation import series_index
from run_original_battle_menu import match_indexed
from run_original_comparison import compare, title_templates
from run_original_end_turn import META, STRIDE, UNITS, RoundOracle, round_number_template, round_assets
from run_original_result import result_templates


def route(turns, *, walk=False, east=False, settlement=None):
    yield "title", None
    yield "continue-selected", "UP"
    yield "restored", "ENTER"
    if walk or east:
        yield from walk_route(east=east)
    for turn in turns:
        name = f"end-{turn['turn']:03d}"
        for key, suffix in (("ENTER", "menu"), ("DOWN", "end"), ("ENTER", "yes"), (None, "armed")):
            yield name+"-"+suffix, key
        for i in range(len(turn["story"])+len(turn.get("rewards", []))+1):
            yield name+f"-response-{i:02d}", "ENTER"
        if turn.get("victory"):
            if settlement is None or turn.get("defeat") or "next_turn" in turn or len(turns) != 1:
                raise AssertionError("invalid victory route")
            yield from settlement.after_first_page()
            return
        if turn.get("defeat"):
            yield name+"-game-over", None
            yield name+"-return-title", None
            return
        yield name+"-control", None
        yield name+"-empty", turn["save_target"]["key"]
        for key, suffix in (("ENTER", "parent"), ("UP", "parent-upper"), ("ENTER", "secondary"),
                            ("LEFT", "save-selected"), ("ENTER", "save-default-yes"), ("ENTER", "saved-browse")):
            yield name+"-save-"+suffix, key


def check_series(directory, name, turn, pid, hwnd):
    helper, recording = turn["series_helper"], turn["continuous_wgc"]
    job = helper["job"]
    folder = directory/(name+"-series")
    for key in ("ready", "summary"):
        if json.loads((folder/(key+".json")).read_text(encoding="utf8")) != recording[key]:
            raise AssertionError("changed WGC session receipt")
    if (not helper["cleaned"] or helper["forced_cleanup"] or not job["cleaned"] or
            any(job[key] for key in ("worker_exit", "timed_out", "residual", "forced", "result")) or
            not recording["complete_raw_collection"] or recording["ready"]["hwnd"] != hwnd or
            recording["ready"]["pid"] != pid or helper["summary"] != recording["summary"]):
        raise AssertionError("unverified WGC ownership or cleanup")
    frames = series_index(folder, recording["summary"], recording["ready"], pid, frame_limit=3600)
    if frames != recording["frames"]:
        raise AssertionError("changed WGC series")
    return frames


def saved_prefix(report, rows):
    """仅取失败前最后一次已落盘且返回浏览的区间。原失败回执原样保留。"""
    turns = report["turns"]
    if (report["kind"] != "sdl" or report["collected"] or not report.get("error") or
            not 2 <= len(turns) <= 5 or "output_sha256" in turns[-1] or
            turns[-1]["turn"] != turns[-2]["next_turn"] or
            turns[-1]["input_sha256"] != turns[-2]["output_sha256"]):
        raise AssertionError("no completed save followed by an interrupted turn")
    marker = f"end-{turns[-2]['turn']:03d}-save-saved-browse"
    boundary, = [i for i, pt in enumerate(report["checkpoints"]) if pt["name"] == marker]
    points = report["checkpoints"][:boundary+1]
    cutoff = points[-1]["time"]
    return (dict(report, turns=turns[:-1], checkpoints=points,
                 inputs=[r for r in report["inputs"] if r["time"] < cutoff]),
            [r for r in rows if r["time"] < cutoff])


def verify(directory, kind, game, source, data, assets, *, prefix=False, settlement=None, counter_archive=None):
    directory = directory.resolve(strict=True)
    report, rows, exe_hash = read_capture(directory, kind, game, traced_counter=counter_archive is not None)
    if counter_archive is not None:
        check_counter_recording(report, counter_archive, source)
    if prefix:
        report, rows = saved_prefix(report, rows)
    turns = report["turns"]
    if ((not prefix and not report["collected"]) or report["kind"] != kind or report["exe_sha256"] != exe_hash or
            not report["original_unchanged"] or not turns or len(turns) > 5 or
            report["pre_start_save"] != sha(source) or report["source"]["save_sha256"] != sha(source) or
            report["source"]["report_sha256"] != sha(source.parent / "report.json")):
        raise AssertionError("invalid reinforcement input or process identity")
    east = "--after-walk" in report["argv"]
    moved = "--walk" in report["argv"] or east
    if moved != ("walk" in report):
        raise AssertionError("missing or unexpected walk evidence")
    if settlement is not None and (report["source"] != settlement.identity or len(turns) != 1 or moved or
                                   report["title_menu_count"] != 3 or report["load_available"] is not True):
        raise AssertionError("wrong natural settlement input")
    points = check_window_steps(report, rows, list(route(turns, walk=moved, east=east, settlement=settlement)))
    by_name = {p["name"]: p for p in points}
    pid = report["processes"][0]["pid"]
    hwnd = rows[0]["delivery"]["hwnd"]
    state, digest = decode_save(source), sha(source)
    titles = title_templates(ORIGINAL / "FDOTHER.DAT")[3]
    defeat = result_templates(ORIGINAL, assets)["defeat"]
    summary = dict(directory=str(directory), report_sha256=sha(directory/"report.json"),
                   checkpoints=len(points), turns=[], result="ongoing")
    images = {}

    def read_point(point, path):
        image, size = logical_frame(path)
        if prefix:
            # 未正常完成时无退出后的 BMP 摘要。重读原件并核当时另存的无损图及各资源。
            with Image.open(directory/(point["name"]+".png")) as saved:
                if saved.size != image.size or saved.convert("RGB").tobytes() != image.tobytes():
                    raise AssertionError("changed interrupted-run frame: " + point["name"])
        elif (sha(path) != point["raw_sha256"] or size != point["raw_size"] or
              hashlib.sha256(image.tobytes()).hexdigest() != point["rgb_sha256"]):
            raise AssertionError("changed raw frame: " + point["name"])
        images[point["name"]] = image
        return image

    for point in points:
        if "series_frame" not in point:
            read_point(point, directory / (point["name"]+".bmp"))
    focus = tuple(4 + 24*i for i in state[META+7:META+9])
    if (not compare(titles[0], images["title"])["ok"] or
            not compare(titles[2], images["continue-selected"])["ok"] or
            not RoundOracle(assets, focus).closed_browse(images["restored"])):
        raise AssertionError("missing title CONTINUE or restored browse")
    if moved:
        oracle = Walk(ORIGINAL, state, assets, data)
        if east != oracle.east:
            raise AssertionError("wrong initial turn for movement")
        frames = check_series(directory, "walk", report["walk"], pid, hwnd)
        summary["walk_frames"] = len(frames)
        index = -1
        continuous = False
        for name, _ in walk_route(east=east):
            point = by_name[name]
            if name == "armed":
                continuous = True
            if continuous:
                row = point["series_frame"]
                frame = frames[row["index"]]
                if row["index"] <= index or any(row[k] != frame[k] for k in (
                        "sha256", "path", "hwnd", "pid", "wgc_timestamp_100ns", "arrival_tick_ms")):
                    raise AssertionError("invalid walk frame")
                index = row["index"]
                read_point(point, Path(frame["path"]))
            if name == "acted":
                continuous = False
            hit = oracle.match(name, images[name])
            if not hit or any(point[k] != v for k, v in hit.items()):
                raise AssertionError("unexpected walk response: " + name)
    for number, step in enumerate(turns, state[META]):
        name = f"end-{number:03d}"
        if step["turn"] != number or step["input_sha256"] != digest:
            raise AssertionError("broken turn save chain")
        check_turn(state, number, data)
        frames = check_series(directory, name, step, pid, hwnd)
        expected = data["by_turn"][number]
        if step["story"] != [[page["fragment"], page["token_offset"]] for page in expected]:
            raise AssertionError("missing or out-of-order arrival dialogue")
        result = dict(turn=number, series_frames=len(frames), story_waits=len(expected), source_sha256=digest)
        summary["turns"].append(result)
        last_index = -1

        def raw(suffix):
            nonlocal last_index
            point = by_name[name + "-" + suffix]
            row = point["series_frame"]
            frame = frames[row["index"]]
            if (row["index"] <= last_index or (not prefix and point["raw_sha256"] != frame["sha256"]) or
                    any(row[k] != frame[k] for k in ("sha256", "path", "hwnd", "pid", "wgc_timestamp_100ns",
                                                    "arrival_tick_ms"))):
                raise AssertionError("invalid or reordered WGC frame")
            last_index = row["index"]
            return read_point(point, Path(frame["path"]))

        walked = moved and number == turns[0]["turn"]
        focus = (196, 28) if walked and east else tuple(4 + 24*i for i in state[META+7:META+9])
        oracle = RoundOracle(assets, focus)
        if (not oracle.menu(images[name+"-menu"], 0) or not oracle.menu(images[name+"-end"], 3) or
                not oracle.buttons(images[name+"-yes"], 0) or not oracle.buttons(raw("armed"), 0)):
            raise AssertionError("unverified END confirmation")
        for i, page in enumerate(expected):
            if not page_match(raw(f"response-{i:02d}"), page, assets):
                raise AssertionError("incorrect dialogue resource")
        rewards = step.get("rewards", [])
        result["rewards"] = rewards
        notices = BattleNotices(ORIGINAL, assets, data, number)
        for i, record in enumerate(rewards, len(expected)):
            # 这里只重读按键后被接受的检查点，中间帧仍由 check_series 核验。
            notices.villager_page_open = False
            detail = notices.accept(raw(f"response-{i:02d}"))
            if not detail or record != reward_key(detail):
                raise AssertionError("invalid loot or counterattack reward")
        if notices.pending:
            raise AssertionError("incomplete level-up dialogue")
        response = raw(f"response-{len(expected)+len(rewards):02d}")
        if step.get("victory"):
            if rewards or not settlement.match("story-00", response):
                raise AssertionError("unexpected player rewards or missing first victory page")
            saved = directory/"hotel.SAV"
            after = decode_save(saved)
            slot = settlement.manual_state(state, after)
            if report["slot"] != {k: slot[k] for k in ("stage", "count", "resource")}:
                raise AssertionError("incorrect hotel slot receipt")
            for point_name, _ in settlement.after_first_page():
                hit = settlement.match(point_name, images[point_name], after)
                if not hit or any(by_name[point_name][k] != v for k, v in hit.items()):
                    raise AssertionError("unexpected settlement response: " + point_name)
            digest = sha(saved)
            result.update(victory_pages=len(settlement.pages), save_sha256=digest)
            summary.update(result="hotel_saved", slot=report["slot"], save_sha256=digest, series_frames=len(frames))
            break
        if step.get("defeat"):
            if number != turns[-1]["turn"] or not compare(defeat[0], response)["ok"]:
                raise AssertionError("expected first defeat frame")
            if not compare(defeat[1], raw("game-over"))["ok"]:
                raise AssertionError("expected complete GAME OVER")
            title = images[name+"-return-title"]
            if not compare(titles[0], title)["ok"]:
                raise AssertionError("title not restored")
            summary["result"] = "defeat_returned_title"
            result["return_title_seconds"] = (by_name[name+"-return-title"]["time"] -
                                              by_name[name+"-game-over"]["time"])
            break
        if step["next_turn"] != number+1 or not any(match_indexed(response, round_number_template(
                ORIGINAL/"FDOTHER.DAT", assets["palette"], number+1, k), (120, 84))["ok"] for k in (90, 91)):
            raise AssertionError("round advance not verified")
        control = leader_focus(images[name+"-control"], assets)
        if not control or control["focus_screen"] != by_name[name+"-control"]["focus_screen"]:
            raise AssertionError("missing player control before Save")
        target = empty_neighbor(images[name+"-control"], control["focus_screen"], state, assets, data,
                                leader=(9 if east else 7, 12) if walked else None)
        cursor = neighbor_oracle(target, assets, data)
        if (not cursor.closed_browse(images[name+"-empty"]) or
                not cursor.menu(images[name+"-save-parent"], 0) or
                not cursor.menu(images[name+"-save-parent-upper"], 0) or
                not cursor.secondary(images[name+"-save-secondary"], 0) or
                not cursor.secondary(images[name+"-save-save-selected"], 1) or
                not cursor.buttons(images[name+"-save-save-default-yes"], 0) or
                not cursor.closed_browse(images[name+"-save-saved-browse"])):
            raise AssertionError("unverified save menu transition")
        saved = directory/f"turn-{number+1:03d}.SAV"
        after = decode_save(saved)
        snapshot = check_turn(after, number+1, data, state)
        check_neighbor(target, snapshot)
        if walked:
            wait_save(after, east=east)
        changes = verify_reward_writes(state, after, rewards)
        if changes is not None:
            result["actor_changes"] = changes
        if (target["world"] != snapshot["focus"] or target != step["save_target"] or
                sha(saved) != step["output_sha256"] or snapshot != step["state"]):
            raise AssertionError("changed cursor, unit record, or turn archive")
        state, digest = after, sha(saved)
        result.update(save_sha256=digest, hp=[u["hp"] for u in snapshot["units"] if u["side"] == 2])
        if data.get("stage") == 1:
            result["villagers"] = snapshot["units"][5:11]
    if prefix:
        summary.update(result="interrupted", error=report["error"], last_saved_turn=state[META],
                       saved_prefix_only=True, exit_frame_digests_available=False)
    elif summary["result"] == "ongoing":
        argv = report["argv"]
        requested = int(argv[argv.index("--until")+1]) if "--until" in argv else 7
        if counter_archive is not None:
            requested = report["turn"]+1
        elif "--source" in argv and "turn_reports" in report["source"]:
            if len(turns) != 1 or report["source"]["turn"] != turns[0]["turn"]:
                raise AssertionError("unexpected settlement continuation")
            requested = turns[0]["turn"]+1
        valid = VILLAGE_TURNS if data.get("stage") == 1 else STAGE0_TURNS
        if requested not in valid or turns[-1]["next_turn"] != requested:
            raise AssertionError("missing final player turn")
        summary["result"] = f"saved_turn_{requested}"
    if digest != report["measured_save_sha256"]:
        raise AssertionError("final save changed")
    if len(images) != len(points):
        raise AssertionError("unverified checkpoint")
    # 同一序号可能分别为升级和战败。只配对语义相同的帧。
    for turn in turns:
        name = f"end-{turn['turn']:03d}"
        index = len(turn["story"])
        for actor, gain, fragment, value in turn.get("rewards", []):
            key = (f"villager-{index}-{actor}" if isinstance(fragment, list) else
                   f"retreat-{value}" if fragment == 7 else f"reward-{actor}-{gain}-{fragment}")
            images[f"{name}-{key}"] = images.pop(f"{name}-response-{index:02d}")
            index += 1
        outcome = "victory" if turn.get("victory") else "defeat" if turn.get("defeat") else "banner"
        images[f"{name}-{outcome}"] = images.pop(f"{name}-response-{index:02d}")
    return summary, images


def compare_frames(left, right):
    paired = left.keys() & right.keys()
    different = []
    for name in sorted(paired):
        delta = ImageChops.difference(left[name], right[name])
        if delta.getbbox():
            changed = sum(count for count, rgb in delta.getcolors(64000) if rgb != (0, 0, 0))
            different.append(dict(name=name, pixels=changed, bbox=delta.getbbox()))
    return dict(paired=len(paired), different=different, original_only=sorted(left.keys()-paired),
                sdl_only=sorted(right.keys()-paired))


def counter_cursor(field, image, position):
    """整块 24×30 同时匹配地形、光标、主角三种站姿，拒绝遮挡和不唯一的结果。"""
    from analyze_fd2_opening_frames import rgb

    camera = field.camera(image)
    if camera is None:
        raise AssertionError("unknown camera during counter reward")
    x, y = position
    sx, sy = 4 + 24*(x-camera[0]), 24*(y-camera[1])-2
    if not (4 <= sx <= 292 and 4 <= sy <= 82):
        raise AssertionError("counter reward focus is not fully visible above the dialog")
    observed = image.crop((sx, sy, sx+24, sy+30)).tobytes()
    base = field.ground(x, y, 30)
    matches = []
    for phase in range(3):
        for cursor, sprite in ((True, field.assets["leader_cursors"][phase]),
                               (False, field.icons_by_pose[0, 0, phase])):
            if rgb(field.draw(base, sprite)).tobytes() == observed:
                matches.append(dict(camera=list(camera), position=[sx, sy], phase=phase, cursor=cursor))
    if len(matches) != 1:
        raise AssertionError("unknown or ambiguous counter reward sprite")
    return matches[0]


def counter_check(before, assets, left, right):
    from analyze_fd2_opening_frames import Field

    turn = before[META]
    if turn not in (5, 7) or before[META+2] != 0 or before[UNITS+6:UNITS+8] != bytes((2, 0)):
        raise AssertionError("expected stage 0 leader on turn 5 or 7")
    field = Field(ORIGINAL, assets, 0)
    position = tuple(before[UNITS:UNITS+2])
    pages = range(489, 494) if turn == 5 else (432,)
    rows = []
    for fragment in pages:
        names = [k for k in left if k.startswith(f"end-{turn:03d}-reward-0-") and k.endswith(f"-{fragment}")]
        if len(names) != 1 or names[0] not in right:
            raise AssertionError("missing or ambiguous counter reward")
        name = names[0]
        a, b = (counter_cursor(field, images[name], position) for images in (left, right))
        rows.append(dict(name=name, original=a, sdl=b,
                         matched=a["cursor"] and b["cursor"] and a["camera"] == b["camera"]))
    return dict(world=position, pages=rows, matched=all(row["matched"] for row in rows))


def check_counter_recording(report, archive, source):
    """只接受同一输入、同一键序、只读跟踪的另一份原版 END 记录。"""
    from original_reference import load_json
    prior = load_json(archive/"report.json")
    rpc = report["rpc"]
    turn = report["turn"]
    if (report["kind"] != "original" or not report["ok"] or not report["same_keys"] or
            not report["battle_trace"] or "trace_error" in report or report["fixups"] != 7959 or
            not rpc["tcp_owner_verified"] or not rpc["closed"] or rpc["register_or_memory_writes_used"] or
            Path(report["archive"]).resolve(strict=True) != archive.resolve(strict=True) or
            report["exe_sha256"] != prior["exe_sha256"] or report["stage"] != 0 or turn not in (5, 7) or
            not report["pre_start_save"] == prior["pre_start_save"] == sha(source) or
            len(report["turns"]) != 1 or report["turns"][0]["turn"] != turn or
            report["turns"][0]["next_turn"] != turn+1):
        raise ValueError("wrong or incomplete traced counter recording")

    def keys(run):
        sequence = [event["key"] for event in run["inputs"] if "key" in event]
        return sequence[sequence.index("UP"):]

    if keys(prior) != keys(report):
        raise ValueError("different counter recording inputs")


def counter_save_matches(turn, original, candidate):
    """两档分别验校验和。仅第 5 回合组 5 新增的五份记录有原指令未写区，SDL 初值为零。"""
    if turn not in (5, 7):
        return False
    for plain in (original, candidate):
        if (len(plain) != 0x59cb or int.from_bytes(plain[-4:], "little") != sum(plain[:-4]) or
                plain[META:META+3] != bytes((turn+1, 23 if turn == 5 else 27, 0))):
            return False
    if turn == 7:
        return original == candidate
    expected = bytearray(original[:-4])
    for raw in range(18, 23):
        for offset in TEMPLATE_UNWRITTEN:
            expected[UNITS+raw*STRIDE+offset] = 0
    return expected == candidate[:-4]


def counter_variants(archive, source, data, assets):
    """从同一原版档案收取只读调试实录。预检在启动 SDL 前完成，不按候选结果挑样本。"""
    from original_reference import load_json
    turn = decode_save(source)[META]
    root = (ORIGINAL.parent/"build/test-artifacts/dosbox-reference/fd2").resolve(strict=True)
    for record in sorted((root/"event-hp-debug").glob(f"counter-{turn}-original-*/report.json")):
        if root not in record.resolve(strict=True).parents:
            raise ValueError("counter reference outside recording directory")
        report = load_json(record)
        if report.get("collected") is not True or Path(report["archive"]).resolve() != archive.resolve(strict=True):
            continue
        yield verify(record.parent, "original", None, source, data, assets, counter_archive=archive)


def counter_comparison(before, assets, reference, candidate):
    """光标、页序、奖励、HP 及整档必须同时匹配同一次原版实录。"""
    from fd2_settlement_evidence import differences
    original, expected = reference
    actual, images = candidate
    turn = before[META]
    frames = compare_frames(expected, images)
    output = f"turn-{turn+1:03d}.SAV"
    a, b = (decode_save(Path(run["directory"])/output) for run in (original, actual))
    cursor = counter_check(before, assets, expected, images)
    saves = counter_save_matches(turn, a, b)
    left, = original["turns"]
    right, = actual["turns"]
    matched = (original["result"] == actual["result"] == f"saved_turn_{turn+1}" and
               not frames["original_only"] and not frames["sdl_only"] and
               cursor["matched"] and saves and left["rewards"] == right["rewards"] and left["hp"] == right["hp"])
    return dict(original=original, sdl=actual, frames=frames, save_equal=a == b,
                counter_cursor=cursor, counter_save_matches=saves, differences=differences(a, b),
                matched=matched)


def same_outcome(original, sdl):
    """到达同一回合时仍可能有不同的退场、奖励或行动结果。"""
    if original["result"] != sdl["result"] or len(original["turns"]) != len(sdl["turns"]):
        return False
    fields = ("turn", "story_waits", "rewards", "hp", "villagers", "save_sha256")
    return all(a.get(key) == b.get(key)
               for a, b in zip(original["turns"], sdl["turns"]) for key in fields)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    start = parser.add_mutually_exclusive_group(required=True)
    start.add_argument("--first-end", type=Path)
    start.add_argument("--stage1-entry", type=Path, help="经核验的本轮第 1 关原版活动档目录")
    parser.add_argument("--recording", type=Path, required=True)
    parser.add_argument("--after-walk", type=Path, help="复核移动待机后保存的原版第 3 回合档再向右移动")
    parser.add_argument("--resume-from", action="append", type=Path, help="按顺序复核此前各段原版实跑，再从末档重启")
    parser.add_argument("--candidate", type=Path)
    parser.add_argument("--counter-cursor", action="store_true", help="加验首战第 5、7 回合反击奖励上的主角光标")
    parser.add_argument("--game", type=Path)
    parser.add_argument("--saved-prefix", action="store_true", help="只诊断中断前已存档的完整回合，始终报告失败")
    parser.add_argument("--restart", type=Path, help="另验从该前段末档重新 CONTINUE 的独立进程")
    args = parser.parse_args()
    if bool(args.game) != bool(args.candidate):
        parser.error("supply both --game and --candidate")
    if args.counter_cursor and (not args.candidate or args.saved_prefix or not args.first_end):
        parser.error("--counter-cursor requires a complete stage 0 pair")
    if (args.saved_prefix and not args.candidate) or (args.restart and not args.saved_prefix):
        parser.error("--restart requires --saved-prefix and a candidate")
    if args.stage1_entry and args.saved_prefix:
        parser.error("--saved-prefix only supports stage 0")
    source = args.stage1_entry/"stage1-entry-measured.SAV" if args.stage1_entry else args.first_end/"measured.SAV"
    assets = round_assets(ORIGINAL)
    data = village_resources(ORIGINAL, assets, decode_save(source)) if args.stage1_entry else resources(ORIGINAL, assets)
    if args.after_walk:
        if not args.first_end or args.saved_prefix or args.resume_from:
            parser.error("--after-walk requires --first-end without --saved-prefix")
        source, _ = walk_source(args.after_walk, source, data, assets)
    if args.resume_from:
        if args.saved_prefix:
            parser.error("--resume-from cannot be used with --saved-prefix")
        source, _ = resume_source(args.resume_from, source, data, assets)
    original, original_frames = verify(args.recording, "original", None, source, data, assets)
    result = dict(original=original, scope="ordered captures and save changes, no RNG or timing approval")
    if args.candidate:
        sdl, candidate_frames = verify(args.candidate, "sdl", args.game, source, data, assets, prefix=args.saved_prefix)
        result["sdl"] = sdl
        if ("walk_frames" in original) != ("walk_frames" in sdl):
            raise AssertionError("incompatible routes")
        if args.restart:
            saved = args.candidate/f"turn-{sdl['last_saved_turn']:03d}.SAV"
            result["sdl_restart"] = verify(args.restart, "sdl", args.game, saved, data, assets)[0]
        frames = compare_frames(original_frames, candidate_frames)
        result["frames"] = frames
        result["same_outcome"] = same_outcome(original, sdl)
        result["differences"] = {}
        for a, b in zip(original["turns"], sdl["turns"]):
            if "save_sha256" in a and "save_sha256" in b:
                file = f"turn-{a['turn']+1:03d}.SAV"
                left, right = (decode_save(d/file) for d in (args.recording, args.candidate))
                result["differences"][file] = [[hex(i), x, y] for i, (x, y) in enumerate(zip(left, right)) if x != y]
        result["pair_equal"] = (not args.saved_prefix and result["same_outcome"] and
                                not any(result["differences"].values()) and
                                not frames["different"] and not frames["original_only"] and not frames["sdl_only"])
        if args.counter_cursor:
            result["counter_cursor"] = counter_check(decode_save(source), assets, original_frames, candidate_frames)
            result["pair_equal"] &= result["counter_cursor"]["matched"]
    print(json.dumps(result, indent=2))
    return 0 if result.get("pair_equal", True) else 1


def resume_source(directories, source, data, assets, *, require_walk=False):
    if not directories:
        raise ValueError("missing prior turn recordings")
    for directory in directories:
        previous, _ = verify(directory, "original", None, source, data, assets)
        step = previous["turns"][-1]
        turn = step["turn"]+1
        if previous["result"] != f"saved_turn_{turn}" or "save_sha256" not in step:
            raise AssertionError("cannot resume a lost or incomplete turn")
        if require_walk and ("walk_frames" not in previous or turn != 3):
            raise AssertionError("expected original move, WAIT and turn 3 Save")
        source = directory/f"turn-{turn:03d}.SAV"
    return source, dict(directory=previous["directory"], restart_turn=turn,
                        report_sha256=previous["report_sha256"], save_sha256=step["save_sha256"])


def walk_source(directory, source, data, assets):
    return resume_source([directory], source, data, assets, require_walk=True)


if __name__ == "__main__":
    raise SystemExit(main())
