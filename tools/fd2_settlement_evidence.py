"""独立复核首战末段、第 1 关重启与村民结算到酒店落盘。"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from fd2_opening_evidence import ORIGINAL, check_window_steps, logical_frame, read_capture, save_steps, sha, verify_run
from fd2_opening_oracle import build_pages, geometry, page_match
from fd2_reinforcement_evidence import resources as field_resources
from fd2_save_checks import decode_save
from fd2_transition_oracle import (DEPLOYMENT_COUNTS, NO_TOWN, ROSTER_SIZE, SLOT_BASE, SLOT_STRIDE,
                                   check_entry_measurement, entry_cache_classes, direct_save_notice,
                                   hotel_menu_match, measurement_step, notice_match, notice_resources, picker_image,
                                   picker_match, resources, town_images, write_manual_slot)
from run_original_comparison import archive_entry, compare, title_templates
from run_original_end_turn import META, STRIDE, UNITS, RoundOracle, round_assets
from run_original_transition import (prepare_state, reference_keys, reference_protocol, town_match,
                                      transition_match)
from run_original_load import check_active_load_measurement
from verify_fd2_reinforcements import check_series, compare_frames, resume_source, verify as verify_turn


LAST_TURN = "0f48feb687ef566ee394a5b7cd590bcb146b3207c69252d6a739e0d324e7681e"


def source_identity(path):
    # 历史第 14 回合是独立外来输入。不能把旧 EXE 的成长、战斗或截图计作本批结果。
    source = json.loads((path.parent/"provenance.json").read_text(encoding="utf8"))
    if (path.name != "turn-014.SAV" or sha(path) != LAST_TURN or source["case"] != "natural-stage0" or
            source["saves"][path.name] != LAST_TURN):
        raise AssertionError("unknown settlement fixture")
    current = source["current_media"]
    if (not {"FD2.EXE", "FDFIELD.DAT", "FDOTHER.DAT", "FDTXT.DAT"} <= current.keys() or
            any(Path(name).name != name or sha(ORIGINAL/name) != value for name, value in current.items())):
        raise AssertionError("wrong replay media")
    plain = decode_save(path)
    meta = archive_entry((ORIGINAL/"FDFIELD.DAT").read_bytes(), 1)
    if len(meta) != 937 or plain[:937] != meta or plain[META:META+10] != bytes((14, 27, 0, 4, 8, 7, 10, 3, 2, 5)):
        raise AssertionError("stage 0 metadata or active state mismatch")
    return dict(fixture_sha256=LAST_TURN, provenance_sha256=sha(path.parent/"provenance.json"),
                old_media=source["old_media"], replay_media=current)


def natural_identity(path, opening, first_end, segments, assets, data):
    """从本批空档开局复核至首战末档，不能把同名历史档或中断前缀接入本次链。"""
    from fd2_turn_evidence import verify_first_end

    verify_run(opening, build_pages(ORIGINAL, assets), geometry(ORIGINAL), "original", None)
    first = opening/"natural-stage0-measured.SAV"
    _, _, end = verify_first_end(first_end, "original", None, first, assets)
    saved, receipt = resume_source(segments, first_end/"measured.SAV", data, assets)
    if saved.resolve(strict=True) != path or sha(path) != receipt["save_sha256"]:
        raise AssertionError("settlement source differs from the last verified original save")
    plain = decode_save(saved)
    if (plain[META] < 7 or plain[META+1:META+3] != bytes((27, 0)) or
            plain[:937] != archive_entry((ORIGINAL/"FDFIELD.DAT").read_bytes(), 1) or
            plain[UNITS+5] & 1 or plain[UNITS+13*STRIDE+6] != 1):
        raise AssertionError("unexpected stage, party or retreat state before settlement")
    return dict(**receipt, opening_sha256=sha(opening/"report.json"), first_save_sha256=sha(first),
                first_end_sha256=end["report_sha256"], turn_reports=[sha(p/"report.json") for p in segments],
                turn=plain[META], fixture_sha256=receipt["save_sha256"])


def victory_inputs(reference):
    """只在参照同级目录按报告摘要定位各段，不执行报告里的命令或使用其中的输出路径。"""
    reference = reference.resolve(strict=True)
    root = reference.parent
    source = json.loads((reference/"report.json").read_text(encoding="utf8"))["source"]
    digests = [source["opening_sha256"], source["first_end_sha256"], *source["turn_reports"]]
    if len(digests) < 3 or len(set(digests)) != len(digests) or not 7 <= source["turn"] <= 14:
        raise ValueError("invalid victory source chain")
    found = {}
    for report in root.glob("*/report.json"):
        if report.resolve() != report:
            continue
        digest = sha(report)
        if digest in digests:
            if digest in found:
                raise ValueError(f"ambiguous prior recording {digest}")
            found[digest] = report.parent
    missing = [d for d in digests if d not in found]
    if missing:
        raise ValueError(f"missing prior recordings: {missing}")
    opening, first, *turns = [found[d] for d in digests]
    return opening, first, turns, turns[-1]/f"turn-{source['turn']:03d}.SAV"


def manual_state(before, measured):
    slot = measured[SLOT_BASE:SLOT_BASE+SLOT_STRIDE]
    state = dict(stage=slot[ROSTER_SIZE], count=slot[ROSTER_SIZE+1], roster=bytes(slot[:ROSTER_SIZE]),
                 resource=struct.unpack_from("<I", slot, ROSTER_SIZE+2)[0], options=bytes(slot[ROSTER_SIZE+6:ROSTER_SIZE+10]))
    if (state["stage"] != 1 or state["count"] != 5 or
            state["resource"] != struct.unpack_from("<I", before, META+10)[0] or
            state["options"] != bytes(before[META+i] for i in (15, 14, 16, 17)) or
            state["roster"][5*STRIDE:] != before[0x8a3+5*STRIDE:UNITS] or
            write_manual_slot(before, state, 0) != measured):
        raise AssertionError("wrong settlement stage, gold, settings or out-of-slot write")
    # 11506 按 text_id 同步。此末段由友军结束，五人没有装备、经验或等级变动。
    for i, (raw, identity) in enumerate(zip((0, 1, 2, 3, 12), (0, 9, 4, 30, 1))):
        record = state["roster"][i*STRIDE:(i+1)*STRIDE]
        expected = bytearray(before[UNITS+raw*STRIDE:UNITS+(raw+1)*STRIDE])
        expected[5] &= 1
        expected[34:40] = bytes(6)
        if not expected[5]:
            expected[64:66] = expected[66:68]
        expected[68:70] = expected[70:72]
        if record[6:9] != bytes((2, identity, identity)) or record != expected:
            raise AssertionError(f"unexpected persistent record at {i}")
    return state


class Settlement:
    trigger = "ENTER"
    manual_state = staticmethod(manual_state)

    def __init__(self, path, *, opening=None, first_end=None, segments=None):
        self.assets = round_assets(ORIGINAL)
        self.field = field_resources(ORIGINAL, self.assets)
        self.source = path
        self.identity = (natural_identity(path, opening, first_end, segments, self.assets, self.field)
                         if segments else source_identity(path))
        self.input_digest = self.identity["fixture_sha256"]
        self.before = decode_save(path)
        self.titles = title_templates(ORIGINAL/"FDOTHER.DAT")[3]
        self.focus = tuple(4 + 24*i for i in self.before[META+7:META+9])
        self.menu = RoundOracle(self.assets, self.focus)
        ids = [unit for _, unit in self.field["rosters"][7]]
        self.pages = build_pages(ORIGINAL, self.assets, stage_plan=((0, 12),), identities_by_stage={0: ids},
                                 text_identities_by_stage={0: {i: i for i in ids}},
                                 fragment_indices_by_stage={0: [8, 9]})
        if [p["fragment"] for p in self.pages] != [8]+[9]*15:
            raise ValueError("unexpected victory story")
        self.prepare_town(1)

    def prepare_town(self, stage):
        self.ui = resources(ORIGINAL, stage)
        self.picker = picker_image(self.ui, self.before, 0)
        if stage in NO_TOWN:
            self.notices = {410: direct_save_notice(ORIGINAL, self.ui)}
            return
        self.town = dict(towns=[town_images(ORIGINAL, self.ui, dict(stage=stage, roster=self.before[0x8a3:UNITS]), 0)])
        self.notices = {i: notice_resources(ORIGINAL, self.ui, i) for i in (585, 660)}

    def actions(self):
        yield "menu", "ENTER"
        yield "end", "DOWN"
        yield "yes", "ENTER"

    def steps(self):
        yield "title", None
        yield "continue-selected", "UP"
        yield "restored", "ENTER"
        yield from self.actions()
        yield "armed", None
        yield "story-00", self.trigger
        yield from self.after_first_page()

    def after_first_page(self):
        for number in range(1, len(self.pages)):
            yield f"story-{number:02d}", "ENTER"
        if getattr(self, "ui", {}).get("stage") in NO_TOWN:
            yield "direct-save", "ENTER"
            yield "picker", "ENTER"
            yield "saved", "ENTER"
            return
        yield "town", "ENTER"
        yield "greeting", "ENTER"
        yield "save-selected", "RIGHT"
        yield "picker", "ENTER"
        yield "saved", "ENTER"
        yield "reopened", "ENTER"

    def match(self, name, frame, after=None):
        if name in ("title", "continue-selected"):
            if compare(self.titles[0 if name == "title" else 2], frame)["ok"]:
                return dict(kind="title")
        elif name == "restored":
            return self.menu.closed_browse(frame)
        elif name in ("menu", "end"):
            return self.menu.menu(frame, 0 if name == "menu" else 3)
        elif name in ("yes", "armed"):
            return self.menu.buttons(frame, 0)
        elif name.startswith("story-"):
            return page_match(frame, self.pages[int(name[6:])], self.assets)
        elif name == "direct-save":
            choice = self.menu.buttons(frame, 0)
            notice = notice_match(frame, self.notices[410], self.assets)
            return dict(choice, notice=notice) if choice and notice else None
        elif name == "town":
            return town_match(frame, self.town, 0)
        elif name in ("greeting", "save-selected"):
            menu = hotel_menu_match(frame, self.ui, 0 if name == "greeting" else 1)
            notice = notice_match(frame, self.notices[585], self.assets)
            if menu and notice:
                return dict(menu, notice=notice)
        elif name == "saved":
            if self.ui["stage"] in NO_TOWN:
                return picker_match(frame, picker_image(self.ui, after, 0))
            return notice_match(frame, self.notices[660], self.assets)
        elif name in ("picker", "reopened"):
            return picker_match(frame, self.picker if name == "picker" else picker_image(self.ui, after, 0))
        else:
            raise ValueError(name)


def checked_image(point, raw):
    image, size = logical_frame(raw)
    if (sha(raw) != point["raw_sha256"] or size != point["raw_size"] or
            hashlib.sha256(image.tobytes()).hexdigest() != point["rgb_sha256"]):
        raise AssertionError("changed frame at " + point["name"])
    return image


def checked_capture(directory, kind, game, steps, source_hash, output, *, excerpt=None):
    report, rows, exe_hash = read_capture(directory, kind, game)
    if (report["kind"] != kind or not report["collected"] or not report["original_unchanged"] or
            report["exe_sha256"] != exe_hash or report["pre_start_save"] != source_hash or
            report["title_menu_count"] != 3 or report["load_available"] is not True or
            (sha(output) if output is not None else source_hash) != report["measured_save_sha256"]):
        raise AssertionError("wrong settlement candidate or archive")
    if excerpt:
        from fd2_settlement_audio import EXCERPTS, excerpt_steps
        steps = excerpt_steps(steps, excerpt)
        start = EXCERPTS[excerpt][1] if kind == "original" else None
    else:
        if "audio" in report:
            raise AssertionError("audio excerpt cannot replace a full settlement recording")
        start = None
    return report, check_window_steps(report, rows, steps, native_audio_after=start), rows[0]["delivery"]["hwnd"]


def verify_settlement(directory, kind, game, oracle, excerpt=None):
    directory = directory.resolve(strict=True)
    if "turn_reports" in oracle.identity:
        return verify_turn(directory, kind, game, oracle.source, oracle.field, oracle.assets, settlement=oracle)
    defeat = "defeat_slot" in oracle.identity
    terminal = oracle.identity.get("terminal", False)
    output = None if defeat or terminal else directory/"hotel.SAV"
    report, points, hwnd = checked_capture(directory, kind, game, list(oracle.steps()), oracle.input_digest, output,
                                           excerpt=excerpt)
    if report["source"] != oracle.identity:
        raise AssertionError("wrong source")
    after = None
    if defeat or terminal:
        if "slot" in report or (directory/"hotel.SAV").exists():
            raise AssertionError("unexpected save after defeat or ending")
        if terminal and not excerpt and points[-1]["time"]-points[-2]["time"] < 0.5:
            raise AssertionError("missing hold after terminal inputs")
    else:
        after = decode_save(output)
        state = oracle.manual_state(oracle.before, after)
        if report["slot"] != {k: state[k] for k in ("stage", "count", "resource")}:
            raise AssertionError("wrong slot")
    frames = check_series(directory, "finish", report, report["processes"][0]["pid"], hwnd)
    images = {}
    last = -1
    for point in points:
        name = point["name"]
        raw = directory/(name+".bmp")
        if name in ("armed", "story-00", "defeat", "game-over") or defeat and name.startswith("story-"):
            row = point["series_frame"]
            if "same_timestamp_as_frame" in row:
                if kind != "sdl" or not defeat or name != "defeat":
                    raise AssertionError("unexpected supplementary frame")
                from verify_fd2_defeat_frames import verified_defeat_sample
                index, raw = verified_defeat_sample(directory/"finish-series", frames,
                                                    report["continuous_wgc"]["summary"], row)
            else:
                index = row["index"]
                frame = frames[index]
                if any(frame[k] != row[k] for k in (
                        "sha256", "path", "hwnd", "pid", "wgc_timestamp_100ns", "arrival_tick_ms")):
                    raise AssertionError("invalid settlement series")
                raw = Path(frame["path"])
            if index <= last:
                raise AssertionError("invalid settlement series")
            last = index
        images[name] = checked_image(point, raw)
        hit = oracle.match(name, images[name], after)
        if not hit or any(point[k] != v for k, v in hit.items()):
            raise AssertionError("unexpected settlement response: " + name)
    summary = dict(directory=str(directory), report_sha256=sha(directory/"report.json"),
                   checkpoints=len(points), series_frames=len(frames), save_sha256=report["measured_save_sha256"])
    if excerpt:
        from fd2_settlement_audio import check_audio
        summary.update(wav=check_audio(directory, report, excerpt, points), result=excerpt+"_audio")
        if terminal:
            summary.update(cards=oracle.ending.check_cards(images))
        else:
            summary.update(slot=report["slot"])
    elif defeat:
        summary.update(result="defeat_return_title", defeat_slot=oracle.identity["defeat_slot"])
    elif terminal:
        summary.update(result="terminal_wait", held=points[-1]["time"]-points[-2]["time"],
                       cards=oracle.ending.check_cards(images))
    else:
        summary.update(slot=report["slot"])
    return summary, images


def verify_entry(directory, kind, game, receipt, prepared):
    directory = directory.resolve(strict=True)
    output = directory/f"stage{prepared['state']['stage']}-entry-measured.SAV"
    protocol = reference_protocol(prepared)
    direct = prepared.get("direct", False)
    keys = reference_keys(len(prepared["pages"]), direct, prepared["state"]["stage"], prepared["selection"])
    if len(keys) != len(protocol):
        raise AssertionError("missing entry key")
    steps = [("title", None)]+[(row["name"], key) for row, key in zip(protocol, keys)]
    report, points, _ = checked_capture(directory, kind, game, steps, receipt["save_sha256"], output)
    if (report["source"] != receipt or [row["slot"] for row in report["manual_saves"]] != ([] if direct else list(range(4))) or
            report["completed_save"]["sha256"] != sha(output)):
        raise AssertionError("invalid source or save chain")
    images = {p["name"]: checked_image(p, directory/(p["name"]+".bmp")) for p in points}
    if not compare(prepared["titles"][3][0], images["title"])["ok"]:
        raise AssertionError("missing title")
    plain = prepared["plain"]
    first, menu = None, RoundOracle(prepared["field_assets"], (0, 0))
    digests = []
    for point, expected in zip(points[1:], protocol):
        name = expected["name"]
        if "saved_slot" in expected:
            slot = expected["saved_slot"]
            path = directory/f"manual-slot-{slot}.SAV"
            plain = write_manual_slot(plain, prepared["state"], slot)
            if sha(path) != report["manual_saves"][slot]["sha256"] or decode_save(path) != plain:
                raise AssertionError(f"wrong bytes in slot {slot}")
            digests.append(sha(path))
        found = transition_match(images[name], expected, prepared, plain, menu)
        if not found or expected["kind"] != point["kind"]:
            raise AssertionError("unverified entry frame: " + name)
        if name == "entry-first-browse":
            first = found
            if any(report["entry_first_browse"][k] != value or point[k] != value for k, value in first.items()):
                raise AssertionError("entry focus changed")
            _, target = measurement_step(prepared["state"]["stage"], first["focus_screen"], 24)
            menu = RoundOracle(prepared["field_assets"], target,
                               cursor_frames=prepared["field_assets"].get("entry_cursor", ()))
    active = decode_save(output)
    count = prepared["geometry"]["active_count"]
    expected_cache = entry_cache_classes(prepared["state"], prepared["geometry"]["actors"])
    if tuple(active[UNITS+2:UNITS+count*STRIDE:STRIDE]) != expected_cache:
        raise AssertionError("wrong sprite cache order at entry")
    end = len(prepared["metadata"])
    if kind == "sdl" and active[end:0x8a3] != plain[end:0x8a3]:
        raise AssertionError("SDL overwrote the old metadata tail on fresh entry")
    measurement = check_entry_measurement(active, plain, prepared["state"], prepared["geometry"],
                                          first, prepared["metadata"], prepared["initialized"])
    if measurement != report["entry_measurement"]:
        raise AssertionError("changed entry save")
    return dict(directory=str(directory), report_sha256=sha(directory/"report.json"),
                checkpoints=len(points), entry_pages=len(prepared["pages"]), manual_sha256=digests,
                measurement=measurement, save_sha256=sha(output)), images


def prepare_reload(directory, oracle):
    receipt, _ = verify_settlement(directory, "original", None, oracle)
    if receipt.get("result", "hotel_saved") != "hotel_saved":
        raise AssertionError("cannot LOAD before a confirmed victory and hotel save")
    source = directory.resolve(strict=True)/"hotel.SAV"
    plain = decode_save(source)
    state = oracle.manual_state(oracle.before, plain)
    return source, receipt, prepare_state(ORIGINAL, plain, state, image=getattr(oracle, "image", None))


def restart_focus(state):
    # 只接受在首个可操作画面按预定路线测得的活动档。
    expected = {(1, 21, 1, 9, 13, 19, 14, 10, 1, 5), (1, 15, 2, 3, 18, 6, 22, 3, 4, 6),
                (1, 24, 3, 4, 10, 9, 16, 5, 6, 6), (1, 24, 3, 4, 10, 9, 16, 5, 6, 7),
                (1, 42, 4, 10, 14, 13, 19, 3, 5, 7), (1, 33, 5, 5, 18, 13, 22, 8, 4, 8),
                (1, 34, 6, 8, 25, 10, 31, 2, 6, 9),
                (1, 29, 7, 7, 31, 14, 36, 7, 5, 9), (1, 29, 7, 7, 31, 14, 36, 7, 5, 10),
                (1, 34, 8, 6, 27, 8, 33, 2, 6, 11), (1, 53, 9, 10, 34, 16, 40, 6, 6, 11),
                (1, 39, 10, 15, 9, 17, 10, 2, 1, 13), (1, 25, 11, 9, 42, 14, 44, 5, 2, 14),
                (1, 59, 12, 0, 13, 3, 16, 3, 3, 15), (1, 67, 13, 25, 28, 31, 33, 6, 5, 16),
                (1, 74, 14, 27, 39, 38, 44, 11, 5, 15), (1, 74, 14, 30, 39, 38, 44, 8, 5, 16),
                (1, 76, 15, 7, 1, 11, 7, 4, 6, 16), (1, 76, 15, 9, 2, 11, 7, 2, 5, 17),
                (1, 52, 16, 22, 30, 23, 35, 1, 5, 18), (1, 53, 16, 22, 30, 23, 35, 1, 5, 17),
                (1, 53, 17, 5, 6, 7, 8, 2, 2, 19), (1, 53, 17, 5, 6, 7, 8, 2, 2, 18),
                (1, 64, 18, 9, 31, 11, 36, 2, 5, 21), (1, 83, 19, 21, 31, 29, 35, 8, 4, 22),
                (1, 75, 20, 26, 16, 36, 17, 10, 1, 23), (1, 75, 20, 26, 16, 36, 17, 10, 1, 24)}
    expected.update((1, count, stage, cx, cy, x, y, x-cx, y-cy, n)
                    for stage, count, cx, cy, x, y in (
                        (21, 66, 16, 27, 22, 30), (22, 42, 14, 29, 18, 35),
                        (23, 20, 11, 13, 20, 18), (24, 62, 5, 37, 8, 43),
                        (25, 57, 9, 39, 14, 43), (26, 63, 9, 49, 14, 53),
                        (27, 34, 21, 16, 31, 21), (28, 76, 9, 55, 14, 59),
                        (29, 27, 16, 17, 22, 22)) for n in DEPLOYMENT_COUNTS[stage])
    if tuple(state[META:META+10]) not in expected:
        raise AssertionError("unverified restart focus")
    return tuple(4+24*v for v in state[META+7:META+9])


def restart_step(state):
    from fd2_wait_evidence import visible_actor_at
    x, y = restart_focus(state)
    # 避开卷屏边缘和有下邻遮挡的格子。
    stage = state[META+2]
    if stage == 19:
        # 29,35 四邻都有角色。经过主角，停在另一侧的空格。
        if visible_actor_at(state, (30, 35)) != 0:
            raise ValueError("missing intermediate leader")
        key, target = "RIGHT", (x+48, y)
    elif stage in (6, 16, 17):
        key, target = "RIGHT", (x+24, y)
    elif stage in (10, 12):
        key, target = "DOWN", (x, y+24)
    elif stage in (5, 7, 8, 9, 14, 15, 18, 21, 23, 24, 25, 26, 27, 28, 29):
        key, target = "UP", (x, y-24)
    else:
        key, target = "LEFT", (x-24, y)
    world = tuple(state[META+3+i]+(v-4)//24 for i, v in enumerate(target))
    if (visible_actor_at(state, world) is not None or
            stage < 16 and visible_actor_at(state, (world[0], world[1]+1)) is not None):
        raise ValueError("occupied restart measurement")
    return key, target


def resume_cursor(frames):
    # 重启时地形面板从左下角开始出现，可能盖住下格角色的脚。核对光标所在整格和叠入的头部。
    return [(phase, sprite.crop((0, 0, 24, 24))) for phase, sprite in frames]


def restart_leader(frame, assets):
    from fd2_transition_oracle import entry_browse
    return entry_browse(frame, assets, dict(stage=19, first_focus_world=(30, 35), camera=[21, 31]))


def restart_menu(assets, state, target):
    from run_original_player import lower_cursor_frames
    world = tuple(state[META+3+i]+(v-4)//24 for i, v in enumerate(target))
    _, frames = lower_cursor_frames(ORIGINAL, state, assets, world)
    return RoundOracle(assets, target, cursor_frames=resume_cursor(enumerate(frames)))


def verify_restart(directory, kind, game, receipt, assets, titles):
    directory = directory.resolve(strict=True)
    output = directory/"measured.SAV"
    stage = receipt["measurement"]["stage"]
    before = decode_save(Path(receipt["directory"])/f"stage{stage}-entry-measured.SAV")
    focus = restart_focus(before)
    key, target = restart_step(before)
    name = "measurement-"+key.lower()+"-empty"
    through = [("measurement-leader", "RIGHT")] if stage == 19 else []
    steps = [("title", None), ("continue-selected", "UP"), ("restored", "ENTER"), *through,
             (name, key), *list(save_steps())[1:]]
    report, points, _ = checked_capture(directory, kind, game, steps, receipt["save_sha256"], output)
    images = {p["name"]: checked_image(p, directory/(p["name"]+".bmp")) for p in points}
    menu = restart_menu(assets, before, target)
    if (report["source"] != receipt or not compare(titles[0], images["title"])["ok"] or
            not compare(titles[2], images["continue-selected"])["ok"] or
            not RoundOracle(assets, focus, cursor_frames=assets.get("resume_cursor", ())).closed_browse(images["restored"]) or
            (through and not restart_leader(images["measurement-leader"], assets)) or
            not menu.closed_browse(images[name]) or
            not menu.menu(images["measurement-parent"], 0) or
            not menu.menu(images["measurement-parent-upper"], 0) or
            not menu.secondary(images["measurement-secondary"], 0) or
            not menu.secondary(images["measurement-save-selected"], 1) or
            not menu.buttons(images["measurement-save-default-yes"], 0) or
            not menu.closed_browse(images["measurement-saved-browse"])):
        raise AssertionError("wrong restart source, menu or focus")
    plain = decode_save(output)
    route = [("RIGHT", (focus[0]+24, focus[1]))] if through else []
    check = check_active_load_measurement(before, plain, route+[(key, target)])
    if check != report["comparison"]:
        raise AssertionError("changed load measurement")
    return dict(directory=str(directory), report_sha256=sha(directory/"report.json"),
                checkpoints=len(points), comparison=check, save_sha256=sha(output),
                changed=differences(before, plain)), images


def differences(left, right):
    if len(left) != len(right):
        raise AssertionError("different save lengths")
    return [[hex(i), a, b] for i, (a, b) in enumerate(zip(left, right)) if a != b]


def village_options(parser):
    parser.add_argument("--audio-excerpt", choices=("hotel", "credits"))
    parser.add_argument("--archive-case", help="从 --source 指定的原版事件目录派生受控结算")
    parser.add_argument("--reinforcement", type=Path, help="第 18、21、24、25 关动作 46、50、56、61 的原版增援目录")
    parser.add_argument("--defeat-slot", choices=("0", "1", "2", "14", "15", "16", "17", "50", "51", "52", "53", "59", "64", "65", "15+59"),
                        help="指定退场对象，0 为主角。第 12 关 15 指 15–26，15+59 同时验两段判负。第 19 关 53 指 53–60")
    parser.add_argument("--opening", type=Path, help="本次空档开局原版实跑目录")
    parser.add_argument("--first-end", type=Path, help="从本次首存经 END 保存的第 2 回合目录")
    parser.add_argument("--resume-from", action="append", type=Path, help="按顺序复核本次后续各段原版实跑")
    parser.add_argument("--turns", type=Path, help="用经核验的第 4 回合档派生第 1 关受控胜利")
    parser.add_argument("--turn-game", type=Path, help="第 4 回合档来自 SDL 时指定当时的程序")
    parser.add_argument("--image", type=Path, help="已核验的 LE 重定位镜像，用于新增队员构造")
    parser.add_argument("--fill-bags", action="store_true", help="受控全救分支只填充玩家背包的空位")
    parser.add_argument("--victory", type=Path, help="从本次第 1 关胜利后的原版酒店档出阵")
    parser.add_argument("--next-entry", type=Path, help="读回本次第 2 关原版活动档")
    args = parser.parse_args()
    if args.audio_excerpt:
        from fd2_settlement_audio import EXCERPTS
        if (args.archive_case != EXCERPTS[args.audio_excerpt][0] or args.hotel or args.defeat_slot
                or not getattr(args, "recording", None) and not getattr(args, "output", None)):
            parser.error("audio excerpts require the matching settlement and a new capture directory or recording")
    if args.reinforcement and not args.archive_case:
        parser.error("--reinforcement requires --archive-case")
    if args.defeat_slot is not None:
        if not args.archive_case or args.hotel:
            parser.error("--defeat-slot requires an archive case without --hotel")
        if args.defeat_slot != "15+59":
            args.defeat_slot = int(args.defeat_slot)
    reference = getattr(args, "victory_reference", None)
    if args.archive_case:
        from fd2_stage_settlement import ROUTES
        if (args.archive_case not in ROUTES or not args.source or bool(args.hotel) != bool(args.image) or
                args.entry and not args.hotel or
                any((reference, args.opening, args.first_end, args.resume_from, args.turns, args.turn_game,
                     args.fill_bags, args.victory, args.next_entry,
                     getattr(args, "until", None), getattr(args, "village_from", None)))):
            parser.error("use --archive-case with --source and optionally --hotel plus --image for deployment")
        if bool(args.reinforcement) != ROUTES[args.archive_case].needs_arrival(args.defeat_slot):
            parser.error("expected reinforcement evidence for stage 18 or stage 21/24/25 recruitment or victory")
        if ROUTES[args.archive_case].terminal and args.hotel:
            parser.error("no deployment after a terminal ending")
        return args
    if reference:
        if not args.game or any((args.opening, args.first_end, args.resume_from, args.hotel, args.entry, args.until)):
            parser.error("--victory-reference is an independent SDL replay")
        args.opening, args.first_end, args.resume_from, args.source = victory_inputs(reference)
    if len({bool(args.opening), bool(args.first_end), bool(args.resume_from)}) != 1:
        parser.error("supply --opening, --first-end and --resume-from together for natural settlement")
    if args.entry and not args.hotel or args.victory and not args.turns or args.next_entry and not args.victory:
        parser.error("supply the preceding --hotel, --turns or --victory directory")
    if args.turns and (not args.entry or not args.image or getattr(args, "until", None)):
        parser.error("--turns requires --entry and --image and cannot be used with --until")
    if not args.turns and (args.turn_game or args.image or args.fill_bags):
        parser.error("--turn-game, --image and --fill-bags require --turns")
    return args


def prepare_route(args):
    """采集与重读使用同一条经逐段验证的输入链。"""
    if args.archive_case:
        from fd2_stage_settlement import StageVictory
        oracle = StageVictory(args.source, args.archive_case, args.defeat_slot, args.reinforcement)
        if args.hotel:
            from fd2_original_cpu import checked_image
            oracle.image, _ = checked_image(ORIGINAL/"FD2.EXE", args.image)
            source, receipt, prepared = prepare_reload(args.hotel, oracle)
            if args.entry:
                receipt, _ = verify_entry(args.entry, "original", None, receipt, prepared)
                source = args.entry.resolve(strict=True)/f"stage{prepared['state']['stage']}-entry-measured.SAV"
                restart_step(decode_save(source))
                field = prepared["field_assets"]
                cursors = field.get("entry_cursor", ())
                if prepared["state"]["stage"] >= 16:
                    cursors = resume_cursor(cursors)
                oracle.assets = dict(field, resume_cursor=cursors)
                return "restart", source, receipt, oracle, None
            return "deploy", source, receipt, oracle, prepared
        return "settle", oracle.source, oracle.identity, oracle, None
    source = args.source.resolve(strict=True)
    oracle = Settlement(source, opening=args.opening, first_end=args.first_end, segments=args.resume_from)
    for stage, town, entry in ((1, args.hotel, args.entry), (2, args.victory, args.next_entry)):
        if not town:
            return "settle", source, oracle.identity, oracle, None
        source, receipt, prepared = prepare_reload(town, oracle)
        if not entry:
            return "deploy", source, receipt, oracle, prepared
        receipt, _ = verify_entry(entry, "original", None, receipt, prepared)
        source = entry.resolve(strict=True)/f"stage{stage}-entry-measured.SAV"
        if stage == 2 or not args.turns:
            return "restart", source, receipt, oracle, None
        from fd2_village_evidence import VillageVictory
        oracle = VillageVictory(args, oracle)
        source = oracle.source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "recording", "candidate", "game", "hotel", "entry"):
        parser.add_argument("--"+name, type=Path, required=name in ("source", "recording"))
    args = village_options(parser)
    if bool(args.game) != bool(args.candidate):
        parser.error("supply --game with --candidate")
    mode, _, receipt, oracle, prepared = prepare_route(args)
    unchanged = args.defeat_slot is not None or oracle.identity.get("terminal")
    check, inputs, files = verify_settlement, [oracle], [] if unchanged else ["hotel.SAV"]
    if args.audio_excerpt:
        inputs.append(args.audio_excerpt)
    if mode == "deploy":
        check, inputs = verify_entry, [receipt, prepared]
        files = [] if prepared.get("direct") else [f"manual-slot-{i}.SAV" for i in range(4)]
        files.append(f"stage{prepared['state']['stage']}-entry-measured.SAV")
    if mode == "restart":
        check, inputs, files = verify_restart, [receipt, oracle.assets, oracle.titles], ["measured.SAV"]
    original, left = check(args.recording, "original", None, *inputs)
    result = dict(original=original, source=oracle.identity, scope="isolated replay, no audio or timing claim")
    if args.audio_excerpt:
        result.update(excerpt=args.audio_excerpt, scope="bounded recording, no timing or device output claim")
    if args.candidate:
        candidate, right = check(args.candidate, "sdl", args.game, *inputs)
        same_result = original.get("result") == candidate.get("result")
        if mode == "settle" and "turn_reports" in oracle.identity and original["result"] != "hotel_saved":
            files = ([f"turn-{oracle.before[META]+1:03d}.SAV"]
                     if original["result"].startswith("saved_turn_") else [])
        diffs = {name: differences(decode_save(args.recording/name), decode_save(args.candidate/name))
                 for name in files if same_result}
        frames = compare_frames(left, right)
        result.update(sdl=candidate, frames=frames, differences=diffs, same_result=same_result,
                      pair_equal=same_result and not (any(diffs.values()) or frames["different"] or
                                      frames["original_only"] or frames["sdl_only"]))
    print(json.dumps(result, indent=2))
    return 0 if result.get("pair_equal", True) else 1


if __name__ == "__main__":
    raise SystemExit(main())
