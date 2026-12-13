"""首战自然第 10、11 回合的 FULL 战斗状态板、存档和原指令对照。

field_battle_unit_summary_draw @0x2facd（原 sub_2FACD）按阵营定位，
field_unit_summary_draw @0x18c6d 使用 FDOTHER[5] 帧 22 和姓名、等级、HP/MP。
两块 149×42 必须同时完整匹配。只检查本路线能从前后档确定身份的三个单位。
"""
import argparse
import json
from pathlib import Path
import struct

from PIL import Image

from analyze_fd2_opening_frames import rgb
from fd2_item_list_oracle import number, word_bar
from fd2_magic_list_oracle import fragment, glyphs
from fd2_opening_evidence import ORIGINAL, logical_frame, sha
from fd2_original_cpu import checked_image
from fd2_save_checks import decode_save
from fd2_settlement_evidence import Settlement, verify_settlement
from run_original_comparison import archive_entry, normalize
from run_original_end_turn import META
from run_original_player import sheet_frame
from verify_fd2_strikes import actor, compare, terrain


def render_panel(base, sheet, font, text, unit, hp):
    _, cap, mp, limit = struct.unpack_from("<4H", unit, 64)
    canvas = base.copy()
    word_bar(canvas, sheet, hp, cap, 21, 22, 23)
    word_bar(canvas, sheet, mp, limit, 21, 31, 26)
    number(canvas, sheet, unit[33], 132, 4, 31, 2)
    number(canvas, sheet, hp, 126, 21, 31 if hp == cap else 42, 3)
    number(canvas, sheet, mp, 126, 30, 31 if mp == limit else 42, 3)
    glyphs(canvas, font, fragment(text, unit[8]+1), 5, 4, 205)
    return rgb(canvas).tobytes()


def panels(plain, assets):
    other = (ORIGINAL/"FDOTHER.DAT").read_bytes()
    sheet, font = archive_entry(other, 5), archive_entry(other, 4)
    text = archive_entry((ORIGINAL/"FDTXT.DAT").read_bytes(), 0)
    base = sheet_frame(sheet, 22, lmi=True)
    base.putpalette(assets["palette"])
    if base.size != (149, 42) or plain[META] not in (10, 11):
        raise ValueError("wrong panel extent or turn")
    expected = {18: (0, 97), 13: (1, 3)}
    if plain[META] == 10:
        expected[26] = (1, 68)
    visible = {raw: tuple(unit[6:8]) for raw in range(plain[META+1])
               if not (unit := actor(plain, raw))[5] & 1 and unit[6] != 2}
    if visible != expected:
        raise ValueError("unexpected final combatants")
    result = {}
    for raw in visible:
        unit = actor(plain, raw)
        hp, cap = struct.unpack_from("<HH", unit, 64)
        if not 0 < hp <= cap <= 999:
            raise ValueError("unknown HP range")
        for value in range(hp+1):
            key = render_panel(base, sheet, font, text, unit, value)
            if key in result:
                raise ValueError("ambiguous combat status")
            result[key] = (raw, value)
    return result


def panel_pair(frame, table):
    enemy = table.get(frame.crop((0, 154, 149, 196)).tobytes())
    ally = table.get(frame.crop((171, 4, 320, 46)).tobytes())
    if enemy and ally and enemy[0] == 18 and ally[0] in (13, 26):
        return enemy[1], ally[0], ally[1]


def read_series(directory, table):
    report = json.loads((directory/"report.json").read_text(encoding="utf8"))
    rows = report["turns"][0]["continuous_wgc"]["frames"]
    found = []
    for row in rows:
        path = Path(row["path"])
        with Image.open(path) as raw:
            pair = panel_pair(normalize(raw), table)
        if pair is None or found and pair == found[-1]["panel"]:
            continue
        frame, _ = logical_frame(path)
        if sha(path) != row["sha256"] or panel_pair(frame, table) != pair:
            raise AssertionError("changed combat frame")
        found.append(dict(panel=pair, frame=row["index"], sha256=row["sha256"],
                          wgc_timestamp_100ns=row["wgc_timestamp_100ns"]))
    return found


def timeline(plain, after, rows):
    """只接受已取证的两名友军先后出手及敌方随后行动。数值逐帧读出。"""
    turn = plain[META]
    order = {10: [(13, 18), (18, 13), (26, 18), (18, 26), (18, 26)], 11: [(13, 18)]}
    participants = (18, 13, 26) if turn == 10 else (18, 13)
    hp = {i: struct.unpack_from("<H", actor(plain, i), 64)[0] for i in participants}
    previous = None
    result = []
    for row in rows:
        enemy, ally, value = row["panel"]
        if ally not in hp or ally == 18 or previous and row["frame"] <= previous["frame"]:
            raise AssertionError("unexpected ally or frame order")
        seen = {18: enemy, ally: value}
        changed = [i for i in seen if hp[i] != seen[i]]
        if previous is None or previous["panel"][1] != ally:
            if changed:
                raise AssertionError("missing opening panel or changed HP during switch")
        else:
            if len(changed) != 1 or seen[changed[0]] >= hp[changed[0]]:
                raise AssertionError("expected one visible HP decrease")
            target = changed[0]
            attacker = 18 if target == ally else ally
            result.append(dict(attacker=attacker, target=target, attacker_hp=hp[attacker],
                               before=hp[target], after=seen[target], frame=row["frame"]))
        hp.update(seen)
        previous = row
    if [(r["attacker"], r["target"]) for r in result] != order[turn]:
        raise AssertionError("unverified strike order")
    if turn == 10:
        for raw, remaining in hp.items():
            unit = actor(after, raw)
            if struct.unpack_from("<H", unit, 64)[0] != remaining or bool(unit[5] & 1) != (remaining == 0):
                raise AssertionError("last panel differs from saved HP or removal flag")
    elif hp[18] or after is not None:
        raise AssertionError("missing lethal hit before victory")
    return result


def possibilities(transitions):
    """逐击衔接上次返回的状态，另列无其他随机调用这一假设下的可行初值数量。"""
    states = {i: i for i in range(65536)}
    counts = []
    for step in transitions:
        states = {start: step[state] for start, state in states.items() if state in step}
        counts.append(len(states))
    return counts


def strike_pair(before, positions, event):
    pair = []
    for raw, hp in ((event["attacker"], event["attacker_hp"]), (event["target"], event["before"])):
        unit = bytearray(actor(before, raw))
        unit[:2] = actor(positions, raw)[:2]
        struct.pack_into("<H", unit, 64, hp)
        pair.append(bytes(unit))
    a, b = pair
    if abs(a[0]-b[0])+abs(a[1]-b[1]) != 1 or (a[5] | b[5]) & 1:
        raise AssertionError("unverified contact position")
    return a, b


def inspect_turn(args, turn, oracle, directories, cases):
    table = panels(oracle.before, oracle.assets)
    observations = {}
    for side, directory in zip(("original", "sdl"), directories):
        report, _ = verify_settlement(directory, side, args.game if side == "sdl" else None, oracle)
        if report["result"] != ("saved_turn_11" if turn == 10 else "hotel_saved"):
            raise AssertionError("unexpected outcome")
        after = decode_save(directory/"turn-011.SAV") if turn == 10 else None
        frames = read_series(directory, table)
        events = timeline(oracle.before, after, frames)
        for event in events:
            pair = strike_pair(oracle.before, after or oracle.before, event)
            event["case"] = list(cases).index(pair) if pair in cases else len(cases)
            cases.setdefault(pair, set()).add(event["after"])
        observations[side] = dict(frames=frames, events=events, report_sha256=report["report_sha256"],
                                  source_sha256=oracle.input_digest)
    return observations


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("opening", "first-end", "source", "recording", "candidate", "victory", "victory-sdl",
                 "game", "image", "probe"):
        parser.add_argument("--"+name, required=True, type=Path)
    parser.add_argument("--resume-from", required=True, action="append", type=Path)
    args = parser.parse_args()
    image, fixups = checked_image(ORIGINAL/"FD2.EXE", args.image)
    segments = list(args.resume_from)
    path = args.source
    cases, turns = {}, {}
    for n, dirs in ((10, (args.recording, args.candidate)), (11, (args.victory, args.victory_sdl))):
        oracle = Settlement(path.resolve(strict=True), opening=args.opening, first_end=args.first_end, segments=segments)
        if oracle.before[META] != n:
            raise AssertionError("wrong source turn")
        turns[n] = inspect_turn(args, n, oracle, dirs, cases)
        segments.append(dirs[0])
        path = dirs[0]/"turn-011.SAV"
    grid = archive_entry((ORIGINAL/"FDFIELD.DAT").read_bytes(), 0)
    attrs = archive_entry((ORIGINAL/"FDSHAP.DAT").read_bytes(), 1)
    rows, streams = [], []
    for i, ((a, b), observed) in enumerate(cases.items()):
        row, stream = compare(image, args.probe, f"final-{i}", a, b,
                              [terrain(grid, attrs, u) for u in (a, b)], observed_hp=observed)
        if set(stream) != observed:
            raise AssertionError("observed HP cannot result from the original calculation")
        rows.append(row)
        streams.append(stream)
    for sides in turns.values():
        for route in sides.values():
            steps = [streams[event["case"]][event["after"]] for event in route["events"]]
            route["seeds_with_no_intervening_draws"] = possibilities(steps)
    paths = [ORIGINAL/file for file in ("FD2.EXE", "FDOTHER.DAT", "FDTXT.DAT", "FDFIELD.DAT", "FDSHAP.DAT")]
    print(json.dumps(dict(fixups=fixups, cases=sum(r["seeds"] for r in rows), turns=turns, results=rows,
                          files={str(p): sha(p) for p in [*paths, args.game, args.image, args.probe]},
                          scope="full panel pairs and isolated strikes, no inference of runtime RNG state"), indent=2))


if __name__ == "__main__":
    main()
