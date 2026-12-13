"""首战首个 END 的独立读回检查。只接受自然开场、未移动角色的第 1 回合。"""
from pathlib import Path
import re

from PIL import Image, ImageChops

from fd2_opening_evidence import ORIGINAL, check_window_steps, logical_frame, read_capture, save_steps, sha
from fd2_save_checks import decode_save
from run_original_battle_animation import series_index
from run_original_battle_menu import match_indexed
from run_original_comparison import archive_entry, normalize
from run_original_end_turn import (META, STRIDE, UNITS, RoundOracle, check_round_phase_log, check_saved_round,
                                   round_number_template)
from run_original_player import sheet_frame


def verify_turn_two(before, after):
    result = check_saved_round(before, after, 937)
    if before[META:META+10] != bytes((1, 12, 0, 0, 13, 6, 14, 6, 1, 4)):
        raise AssertionError("not the unmoved natural first save")
    # 在此固定输入中原版仅移动 7 个可见敌人，没有战斗或奖励。
    # 原始落点由实际 DOSBox-X 回执提供。对保留字节不套用新建档规则。
    mutable = {META}
    moves = []
    for raw in (4, 5, 6, 7, 8, 10, 11):
        start = UNITS + STRIDE*raw
        old, new = list(before[start:start+2]), list(after[start:start+2])
        if (before[start+5] & 1 or before[start+6] != 0 or old == new or
                any(value >= 24 for value in new)):
            raise AssertionError(f"unexpected first END movement of enemy {raw}")
        moves.append(dict(actor=raw, start=old, end=new))
        mutable.update((start, start+1))
    for offset, (a, b) in enumerate(zip(before[:-4], after[:-4])):
        if a != b and offset not in mutable:
            raise AssertionError(f"unexpected first END write at {offset:#x}")
    result.pop("camera_comparison")
    result["moves"] = moves
    return result


def verify_sdl_sequence(text):
    check_round_phase_log(text)
    actors = list(map(int, re.findall(r"^field result query: stage=0 result=0 caller=ai actor=(\d+)$", text, re.M)))
    music = re.findall(r"^music request: stage=0 track=(-?\d+) reason=([\w-]+) ", text, re.M)
    if actors != [4, 5, 6, 7, 8, 10, 11]:
        raise AssertionError("unexpected SDL AI order")
    if music != [("-1", "continue-stop"), ("19", "continue"), ("-1", "phase-stop"), ("12", "enemy"),
                 ("-1", "phase-stop"), ("19", "player")]:
        raise AssertionError("unexpected SDL music requests")
    return dict(actors=actors, music_requests=music)


def phase_labels(original, assets):
    # 1a30b 的敌军/玩家标题使用 82/80 与共同的 81，零索引透明。
    sheet = archive_entry((original / "FDOTHER.DAT").read_bytes(), 5)
    labels = {}
    for index in (80, 81, 82):
        tile = sheet_frame(sheet, index, lmi=True)
        tile.putpalette([v | (v >> 6) for v in assets["palette"]])
        mask = tile.point(lambda i: 255 if i else 0, mode="L")
        labels[index] = tile.convert("RGB"), mask
    return labels


def phase_id(frame, labels):
    def matches(index, x):
        tile, mask = labels[index]
        area = frame.crop((x, 86, x + tile.width, 86 + tile.height))
        delta = ImageChops.difference(area, tile)
        return not any(ImageChops.multiply(band, mask).getbbox() for band in delta.split())

    if matches(81, 169):
        for label in (82, 80):
            if matches(label, 89):
                return label
    return None


def verify_phase_series(frames, original, assets, start_index, banner_index):
    labels = phase_labels(original, assets)
    seen = []
    for row in frames[start_index+1:banner_index]:
        path = Path(row["path"])
        with Image.open(path) as raw:
            label = phase_id(normalize(raw), labels)
        if label is None or seen and label == seen[-1]["resource"]:
            continue
        frame, _ = logical_frame(path)
        if phase_id(frame, labels) != label:
            raise AssertionError("changed phase title")
        seen.append(dict(resource=label, index=row["index"], sha256=row["sha256"],
                         wgc_timestamp_100ns=row["wgc_timestamp_100ns"]))
    if [s["resource"] for s in seen] != [82, 80]:
        raise AssertionError("expected ENEMY PHASE then PLAYER PHASE before round 002")
    return seen


def first_end_steps():
    yield "title", None
    yield "continue-selected", "UP"
    yield "restored", "ENTER"
    for option in ("escape", "no", "yes"):
        yield option + "-parent", "ENTER"
        yield option + "-end", "DOWN"
        yield option + "-default-yes", "ENTER"
        if option == "no":
            yield "no-selected", "RIGHT"
        if option != "yes":
            yield option + "-cancelled", "ESC" if option == "escape" else "ENTER"
    yield "round-002", "ENTER"
    yield "player-leader", None
    yield from save_steps()


def verify_first_end(directory, kind, game, source, assets):
    directory = directory.resolve(strict=True)
    report, receipts, exe_hash = read_capture(directory, kind, game)
    output = directory / "measured.SAV"
    if (report["kind"] != kind or not report["collected"] or not report["original_unchanged"] or
            report["exe_sha256"] != exe_hash or report["pre_start_save"] != sha(source) or
            report["measured_save_sha256"] != sha(output)):
        raise AssertionError("wrong END candidate or save")
    points = check_window_steps(report, receipts, list(first_end_steps()))
    continuous = report["continuous_wgc"]
    owner = report["processes"][0]["pid"]
    frames = series_index(directory / "action-series", continuous["summary"], continuous["ready"], owner)
    if not continuous["complete_raw_collection"] or frames != continuous["frames"]:
        raise AssertionError("incomplete or changed END series")
    armed = report["armed"]
    index = next(i for i, point in enumerate(points) if point["name"] == "round-002")
    trigger = receipts[-8]
    if (not points[index-1]["time"] <= armed["time"] <= trigger["time"] or
            continuous["ready"]["hwnd"] != trigger["delivery"]["hwnd"] or
            armed["series_frame"]["arrival_tick_ms"] > trigger["delivery"]["down_tick_ms"] or
            armed["series_frame"]["index"] >= points[index]["series_frame"]["index"]):
        raise AssertionError("END before WGC ready or missing automatic advance")
    for point in [armed, *points]:
        if "series_frame" in point:
            row = point["series_frame"]
            full = frames[row["index"]]
            if any(full[k] != row[k] for k in ("sha256", "pid", "hwnd", "path", "wgc_timestamp_100ns",
                                               "arrival_tick_ms")):
                raise AssertionError("END checkpoint does not belong to this session")
            path = Path(full["path"])
        else:
            path = directory / (point["name"] + ".bmp")
        frame, size = logical_frame(path)
        if point is armed:
            if not RoundOracle(assets, (148, 28)).buttons(frame, 0):
                raise AssertionError("END was not armed on YES")
            continue
        if sha(path) != point["raw_sha256"] or size != point["raw_size"]:
            raise AssertionError(f"changed END capture: {path}")
        if point["name"] == "round-002":
            expected = round_number_template(ORIGINAL / "FDOTHER.DAT", assets["palette"], 2, point["resource"])
            if not match_indexed(frame, expected, (120, 84))["ok"]:
                raise AssertionError("wrong round banner")
    plain = decode_save(output)
    state = verify_turn_two(decode_save(source), plain)
    state["titles"] = verify_phase_series(frames, ORIGINAL, assets, armed["series_frame"]["index"],
                                           points[index]["series_frame"]["index"])
    if kind == "sdl":
        state.update(verify_sdl_sequence((directory / "game.log").read_text(encoding="utf-8")))
    return points, plain, dict(directory=str(directory), frames=len(frames), checkpoints=len(points),
                                save_sha256=sha(output), state=state, report_sha256=sha(directory / "report.json"))
