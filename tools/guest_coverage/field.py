"""复用旧档的相邻触发格、回合和队伍资料。通过原版键盘路径重新命中分派目标。"""

import json
from struct import unpack_from
import sys

from guest import model, ROOT
from run import META, decode_save
from routes import ARCHIVE, batch, archived, scripted, ENTER
from special import actor, fixture, focus


def dispatch(event):
    return unpack_from("<I", model("fdps")[1], 0x601C4 + 4 * event)[0]


def arrive(event):
    directory = ARCHIVE / "fdps" / f"arrival-event-{event}"
    path = next(directory.rglob("dos/FDE.SAV"))
    info = json.loads((path.parent.parent / "report.json").read_bytes())["fixture"]
    unit = info["mover"]
    start = info["start"]
    goal = info.get("goal") or info["target"]
    direction = {(0, 1): "d", (0, -1): "u", (1, 0): "r", (-1, 0): "l"}[goal[0] - start[0], goal[1] - start[1]]
    data = bytearray(decode_save(path))
    i = actor(unit)
    if event == 13:
        # 原档里走向目标的是友军。选择旁边的空格结束本回合，让友军自行移动。
        assert list(data[i : i + 2]) == start and data[i + 6] == 1
        return fixture(
            path,
            data,
            "arrive-13",
            scripted("r 700 e 800 d 850 e 1800 e 26000") + ENTER * 25,
            require=(dispatch(event),),
        )
    assert list(data[i : i + 2]) == start and data[i + 6] == 2 and not data[i + 5] & 1
    data[i + 5] &= 127
    focus(data, unit, "fdps")
    route = scripted(f"950 e 820 {direction} 800 e 2600 d 750 e 2000")
    route += ENTER * (100 if event == 41 else 37 if event in (22, 38, 39, 47) else 13)
    return fixture(path, data, f"arrive-{event:02}", route, require=(dispatch(event),))


def timed(event):
    directory = ARCHIVE / "fdps" / f"turn-event-{event}"
    paths = sorted(directory.rglob("dos/FDE.SAV"))
    path = max(paths, key=lambda p: decode_save(p)[META])
    b = bytearray(decode_save(path))
    # 在镜头内选择确实无人占据的格子，防止调出队员状态框。
    units = [actor(n) for n in range(b[META + 1])]
    used = {tuple(b[i : i + 2]) for i in units if not b[i + 5] & 1}
    x, y = b[META + 3 : META + 5]
    cell = next((x + a, y + c) for c in range(3, 7) for a in range(5, 11) if (x + a, y + c) not in used)
    b[META + 5 : META + 7] = bytes(cell)
    b[META + 14] = 1
    route = scripted("870 e 830 d 900 e 1800 e 3100") + ENTER * 15
    if event in (19, 26):
        route += [30000] + ENTER * 14
    return fixture(path, b, f"round-{event:02}", route, require=(dispatch(event),))


def original_events(disc):
    arrivals = (4, 7, 12, 13, 16, 22) if disc == 1 else (27, 28, 29, 30, 35, 37, 38, 39, 45, 46)
    rounds = (3, 6, 9, 10, 14, 15, 17, 23, 24) if disc == 1 else (31, 36, 40, 44)
    for number in arrivals:
        yield arrive(number)
    for number in rounds:
        yield timed(number)


def items(disc):
    if disc == 1:
        yield dict(
            name="treasure",
            fixture=ARCHIVE / "fdps/stage1-handoff/stage2.SAV",
            route=scripted("1600 z 1300 z 1300 z 1800 e 1200 d d d d d e 6200 d 900 e 3600 l e e e e"),
        )
        yield dict(
            name="defeat",
            fixture=ARCHIVE / "fdps/first-battle-defeat/dos/FDE.SAV",
            route=scripted("1800 l 1000 e 1300 e 4300 d 950 e 12000 e e 10000 e e e 9000"),
        )
        return
    yield archived("fdps", "stage23-hidden-chest", limit=17, paced=True)
    for name in (
        "field-damage-b",
        "field-damage-c",
        "field-damage-d",
        "field-damage-e",
        "field-story-a",
        "field-story-b",
        "field-stat-items",
        "field-mp",
    ):
        if (ARCHIVE / "fdps" / name / "fixture.sav").is_file():
            yield archived("fdps", name, limit=27, paced=True)
    # sub_262A0 按物品属性选择效果，在原有药品位置替换编号，保留装备和使用者。
    for item in (183, 187, 214, 215, 216, 217, 218, 221):
        path = ARCHIVE / "fdps/field-stat-items/fixture.sav"
        b = bytearray(decode_save(path))
        i = actor(0)
        assert b[i + 14 : i + 16] == bytes([0, 214])
        b[i + 15] = item
        focus(b, 0, "fdps")
        route = scripted("1600 e 900 e 1300 r 900 e 1500 e 1300 d d e 2300 e 7800 e e x x")
        yield fixture(path, b, f"item-{item}", route)


def combat():
    for name in (
        "battle-and-equipment/short-physical-counter",
        "ai-stationary-recovery",
        "battle-and-equipment/flash-spell",
        "items/give-moved",
        "items/eqt-incompatible",
        "items/use-05",
        "items/use-08",
        "items/use-10",
        "items/use-13",
        "items/use-17",
        "items/use-19",
        "items/use-21",
        "items/use-23",
        "items/use-24",
    ):
        yield archived("fd2", name, limit=12, paced=True)

    # field_ai_unit_execute @0x13a9f 低四位选策略。保留原图、攻击范围和有效道具。
    for mode in (0, 1, 2, 3, 4, 6, 7, 8, 9, 10, 11):
        path = ROOT / "original_game/START.SAV"
        data = bytearray(decode_save(path))
        data[META + 14] = 1
        for n in range(4, data[META + 1]):
            i = actor(n)
            if n != 11:
                data[i + 5] |= 1
            else:
                data[i + 5] = 0
                data[i + 52] = mode
                data[i + 53 : i + 55] = bytes((data[actor(0) + 7], 15)) if mode == 3 else bytes((8, 14))
                if mode in (0, 4, 7, 10):
                    data[i : i + 2] = bytes((8, 14))
        yield fixture(path, data, f"strategy-{mode:02}", scripted("e 800 d 900 e 1200 e 14000 e e e e 3100"))


if __name__ == "__main__":
    disc = int(sys.argv[1])
    game = "fdps" if disc else "fd2"
    scenarios = items(disc) if sys.argv[2:] == ["items"] else original_events(disc) if disc else combat()
    raise SystemExit(int(bool(batch(game, disc or 1, scenarios, 8000))))
