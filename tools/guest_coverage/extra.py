"""补充跨盘、日期限定、队员倒地结算和大地图移动分支。"""

from struct import pack_into
from guest import Game
from run import capture, decode_save, META
from routes import ENTER, batch, archived, scripted
from branches import village
from special import actor, fixture, ps_finish, ps_magic
from field import arrive, timed


def disc1():
    yield timed(25)
    for name in ("field-ai-mode11", "field-ai-quake", "field-ai-short-physical"):
        yield archived("fdps", name, limit=4, paced=True)
    # sub_39E70 在结算时遍历持久名册中的零 HP 队员。
    for stage in (3, 11):
        case = ps_finish(stage)
        path = case["source"]["file"]
        from pathlib import Path

        path = Path(path)
        data = bytearray(decode_save(path))
        for n in range(1, data[META + 1]):
            i = actor(n)
            if data[i + 6] == 2:
                data[i + 5] = 1
                pack_into("<H", data, i + 64, 0)
        data[META + 14] = 1
        yield fixture(path, data, f"losses-{stage}", scripted("e e e e 5000") + ENTER * 96)


def disc2():
    for n in (41, 47):
        case = arrive(n)
        case.update(
            name=f"landing-{n}",
            route=scripted("3400 e 2200 u 2100 e 7300 d 1700 e 4200") + ENTER * (115 if n == 41 else 20),
        )
        yield case
    case = timed(26)
    case.update(
        name="late-26",
        route=scripted("3000 e 1400 d 1400 e 2300 e 73000") + ENTER * 16 + [30000] + ENTER * 18,
    )
    yield case
    for spell in (1, 4, 8, 11, 16, 21, 24, 27, 28, 30, 31, 32, 35, 37, 39):
        case = ps_magic(spell)
        case.update(
            name=f"spell-full-{spell:02}",
            route=scripted("1350 e 720 e 870 l 750 e 2000 e 1750 e 15300 e e x x"),
        )
        yield case


def bonus():
    with Game("fdps", 2, 10000, bonus_date=True) as g:
        case = village("tavern-bonus", "BONUS", "r 2300 e 9700 e 5800 e 26000 s 3200 e e e x")
        case.update(name="wheel", require=(0x3652A,))
        capture(g, **case)


if __name__ == "__main__":
    failed = batch("fdps", 1, disc1(), 8000)
    failed.extend(batch("fdps", 2, disc2(), 9000))
    bonus()
    raise SystemExit(int(bool(failed)))
