"""从原始活动档构造清场、法术与敌方回合条件。"""

from struct import pack_into
import sys

from special import (
    ARCHIVE,
    ROOT,
    META,
    ENTER,
    actor,
    batch,
    decode_save,
    fixture,
    fd2_magic,
    scripted,
    ps_finish,
)


def fd2_base(stage):
    if stage == 0:
        return ROOT / "original_game/START.SAV"
    if stage == 1:
        return ARCHIVE / "fd2/early-stages/natural-town-load-v1/stage1-entry-measured.SAV"
    if stage in (10, 15, 19):
        name = {
            10: "fd2-stages-05-09/entry-opcode32-chapter10-01",
            15: "fd2-stages-10-14/entry-stage14-entry-02",
            19: "fd2-stages-15-19/entry-stage18-entry-02",
        }[stage]
        return ARCHIVE.parent / "runs" / name / f"stage{stage}-entry-measured.SAV"
    choices = []
    for f in sorted((ARCHIVE / "fd2/stage-opcodes").glob("*/fixture.sav")):
        d = decode_save(f)
        if d[META + 2] == stage:
            choices.append((d[META + 1], f))
    return max(choices)[1]


def victory(stage):
    # 沿用原档的出战队伍、地图、镜头和过关条件。只置敌方离场位，不冒充自然战斗结果。
    path = fd2_base(stage)
    data = bytearray(decode_save(path))
    assert data[META + 2] == stage
    for n in range(data[META + 1]):
        i = actor(n)
        if data[i + 6] == 0:
            data[i + 5] |= 1
        if data[i + 6] == 2:
            data[i + 5] &= 127
    route = scripted("z e x 1800") + ENTER * (66 if stage in (20, 21, 22, 24, 26, 28) else 27)
    return fixture(path, data, f"victory-{stage:02}", route)


def enemy(spell, full=False):
    # field_ai_action @0x13a9f。只留一个可行动敌人，置于两个玩家附近。
    path = ROOT / "original_game/START.SAV"
    d = bytearray(decode_save(path))
    d[META + 14] = int(full)
    for n in range(4, d[META + 1]):
        i = actor(n)
        if n != 11:
            d[i + 5] |= 1
            continue
        d[i : i + 2] = bytes((8, 14))
        d[i + 5] = 0
        d[i + 52] = 0
        d[i + 59] = 0
        d[i + 26 : i + 31] = ((1 << spell) if spell >= 0 else 0).to_bytes(5, "little")
        pack_into("<HHHH", d, i + 64, 1200, 1200, 680, 680)
    return fixture(
        path,
        d,
        f"ai-{spell if spell >= 0 else 'strike'}-{int(full)}",
        scripted("e d e e 15500 e e 4000 e e x"),
    )


def extended(game):
    if game == "fd2":
        yield dict(
            name="last-cast",
            fixture=ARCHIVE / "fd2/endings/stage29-final/fixture.sav",
            route=scripted("z e x 1800") + ENTER * 230 + [50000, 45000, 40000],
        )
        yield dict(
            name="opening-to-battle", fixture=ROOT / "original_game/FD2.SAV", menu="new", route=ENTER * 285
        )
        yield dict(
            name="overview",
            fixture=ROOT / "original_game/START.SAV",
            route=scripted("f1 1800 s 900 z f2 1400 e x r d e l e e e x x e r e e x x"),
        )
        for n in (24, 28, 1, 2, 4, 5, 6, 8, 16, 18, 25, 27, 33, 35):
            yield fd2_magic(n)
        for n in (-1, 0, 4, 8, 9):
            yield enemy(n)
    else:
        yield dict(
            name="ending-credits",
            fixture=ARCHIVE / "fdps/final-field/fixture.sav",
            route=ENTER * 4 + [6000] + ENTER * 300 + [36000, 36000],
        )
        yield dict(
            name="final-alternate",
            fixture=ARCHIVE / "fdps/stage26-bad-ending/fixture.sav",
            route=ENTER * 4 + [7000] + ENTER * 124 + [12000],
        )


if __name__ == "__main__":
    if sys.argv[1] == "fd2":
        raise SystemExit(int(bool(batch("fd2", 1, extended("fd2"), 8000))))
    if sys.argv[1] == "fdps":
        raise SystemExit(int(bool(batch("fdps", 2, extended("fdps"), 8000))))
    stages = list(map(int, sys.argv[2:]))
    if sys.argv[1] == "victory":
        raise SystemExit(int(bool(batch("fd2", 1, map(victory, stages), 8000))))
    raise SystemExit(int(bool(batch("fdps", int(sys.argv[1]), map(ps_finish, stages), 8000))))
