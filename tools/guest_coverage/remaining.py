"""针对常规路线难以到达的回合、邀请和终战事件准备活动档副本。"""

import sys
from struct import pack_into

from routes import ARCHIVE, ENTER, scripted, batch
from special import fixture, actor, duel
from field import dispatch, timed
from run import META, decode_save, crypt


def drop(event):
    if event == 49:
        # 实录终战单位 17 带有第二次倒地记录。恢复它并隐藏上次生成的最终形态。
        path = ARCHIVE / "fdps/final-field/fixture.sav"
        data = bytearray(decode_save(path))
        assert data[META + 1] == 19 and data[actor(17) + 5] & 1
        data[META + 1] = 18
        unit = 17
    else:
        path = ARCHIVE / "fdps/stage13-handoff/stage14.SAV"
        data = bytearray(decode_save(path))
        unit = 35
        if event == 2:
            # 30 个关卡未找到此槽的自然来源。仅改原版档中的一个掉落编号，测试孤立处理函数。
            assert data[actor(unit) + 50] == 21
            data[actor(unit) + 50] = 2
    assert data[actor(unit) + 49 : actor(unit) + 52] == bytes([2, event, 0])
    duel(data, "fdps", 0, unit)
    data[META + 14] = 0
    return fixture(
        path,
        data,
        f"isolated-drop-{event}" if event == 2 else f"drop-{event}",
        scripted("1400 e 950 e 970 e 870 e 4500") + ENTER * 36,
        require=(dispatch(event),),
    )


def turn(event):
    case = timed(event)
    from pathlib import Path

    path = Path(case["source"]["file"])
    b = bytearray(crypt(case["fixture"]))
    b[-4:] = decode_save(path)[-4:]
    # 只留下目标侧最后一名敌人，兼顾过关条件和原版 AI 行动时间。
    if event in (19, 26):
        enemies = [actor(i) for i in range(b[META + 1]) if b[actor(i) + 6] == 0 and not b[actor(i) + 5] & 1]
        for i in enemies[1:]:
            b[i + 5] |= 1
            pack_into("<H", b, i + 64, 0)
        b[enemies[0] + 52] = 4
    if event == 34:
        path = ARCHIVE / "fdps/turn-event-34/turn1/dos/FDE.SAV"
        b = bytearray(decode_save(path))
    return fixture(
        path,
        b,
        f"endturn-{event:02}",
        scripted("1300 e 1500 d 1600 e 1800 e 23000") + ENTER * 28 + [21000] + ENTER * 8,
        require=(dispatch(event),),
    )


def remainder(disc):
    if disc == 1:
        yield drop(21)
        yield drop(2)
        for event in (0, 5, 19):
            yield turn(event)
    else:
        yield drop(49)
        yield turn(34)
        yield turn(26)


def fd2():
    from guest import ROOT, model
    from special import focus
    from struct import unpack_from
    from run import REFERENCE
    import json
    import zlib
    from struct import iter_unpack

    table = unpack_from("<85I", model("fd2")[1], 0x51B91)
    reached = set()
    for p in REFERENCE.glob("fd2-*/report.json"):
        if json.loads(p.read_bytes())["complete"]:
            reached.update(
                pc for pc, _, _ in iter_unpack("<IBI", zlib.decompress((p.parent / "pc.z").read_bytes()))
            )
    base = ARCHIVE / "fd2/stage-opcodes"
    for code, unit in [(73, 0), (77, 1), (78, 3)]:
        path = base / "chapter29-drops/fixture.sav"
        b = bytearray(decode_save(path))
        focus(b, unit, "fd2")
        yield fixture(
            path,
            b,
            f"drop-{code}",
            scripted("1200 e 800 e 750 u 750 e 900 e 5500") + ENTER * 18,
            require=(table[code],),
        )
    plans = [(i, ROOT / "original_game/START.SAV") for i in range(4)]
    plans.append((6, ARCHIVE / "fd2/early-stages/natural-town-load-v1/stage1-entry-measured.SAV"))
    for event, source in [
        (31, "opcode30-31-linked-chapter9"),
        (63, "opcode62-63-chapter27"),
        (66, "opcode65-66"),
        (68, "opcode65-66"),
        (70, "opcode69"),
        (74, "chapter29-cell-75-schedule"),
        (79, "chapter29-drops"),
        (82, "stage29-81-82-state2"),
    ]:
        plans.append((event, base / source / "fixture.sav"))
    for code, path in plans:
        if table[code] in reached:
            continue
        b = bytearray(decode_save(path))
        slot = next(i for i in range(3, 51, 3) if b[i + 1] == code)
        if code <= 6:
            b[META] = b[slot]
        else:
            b[slot] = b[META]
        if code == 74:
            assert b[7] == 76
            b[6] = b[META] + 1
        b[META + 14] = 1
        used = {tuple(b[i : i + 2]) for i in map(actor, range(b[META + 1])) if not b[i + 5] & 1}
        x, y = b[META + 3 : META + 5]
        u, v = next((u, v) for u in range(4, 11) for v in range(2, 7) if (x + u, y + v) not in used)
        b[META + 5 : META + 9] = bytes((x + u, y + v, u, v))
        seq = scripted("1100 e 750 d 880 e 1300 e 4100") + ENTER * 22 + [15000] + ENTER * 9
        yield fixture(path, b, f"schedule-{code:02}", seq, require=(table[code],))


if __name__ == "__main__":
    disc = int(sys.argv[1])
    result = batch("fdps", disc, remainder(disc), 9000) if disc else batch("fd2", 1, fd2(), 8000)
    raise SystemExit(int(bool(result)))
