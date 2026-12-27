"""原版读档后按正常菜单执行。构造只改动活动档副本，保留未知区和手动槽。"""

from struct import pack_into, unpack_from
import sys

from guest import ROOT, model
from run import META, UNITS, STRIDE, encode, decode_save, sha
from routes import ARCHIVE, DISPATCH, batch, scripted, ENTER


def actor(i):
    return UNITS + i * STRIDE


def focus(data, index, game):
    x, y = data[actor(index) : actor(index) + 2]
    cx, cy = data[META + 3 : META + 5]
    if game == "fdps" and not (cx <= x < cx + 13 and cy < y < cy + 8):
        cx = max(0, x - 5) if x < cx else max(cx, x - 11)
        cy = max(0, y - 4) if y <= cy else max(cy, y - 6)
        data[META + 3 : META + 5] = bytes((cx, cy))
    assert cx <= x < cx + 13 and cy <= y < cy + 8
    data[META + 5 : META + 7] = bytes([x, y])
    if game == "fd2":
        data[META + 7 : META + 9] = bytes([x - cx, y - cy])


def fixture(path, data, name, route, **options):
    base = decode_save(path)
    assert len(base) == len(data)
    if options.get("menu") == "load":
        funds = 0x312B + 2 * 0xA28 + 0xA02
        assert data[:funds] == base[:funds] and data[funds + 4 :] == base[funds + 4 :]
    else:
        # 允许调整已有定时槽的回合。事件号、触发侧、底图和队伍名册仍取自原档。
        allowed = {i for i in range(3, 51, 3) if base[i + 1] != 255}
        assert all(i in allowed or a == b for i, (a, b) in enumerate(zip(base[:UNITS], data[:UNITS])))
        assert data[0x312B:] == base[0x312B:]
    source = dict(
        file=str(path),
        sha256=sha(path.read_bytes()),
        edits=[[i, a, b] for i, (a, b) in enumerate(zip(base, data)) if a != b],
    )
    return dict(name=name, fixture=encode(data), route=route, source=source, **options)


def duel(data, game, player, enemy):
    # 取最后一击实录中同一朝向。换位时避开重叠，并保留原掉落和事件编号。
    i, j = actor(player), actor(enemy)
    assert data[i + 6] == 2 and data[j + 6] == 0 and data[i + 1] > 0
    target = bytes((data[i], data[i + 1] - 1))
    for n in range(data[META + 1]):
        k = actor(n)
        if k != j and not data[k + 5] & 1 and data[k : k + 2] == target:
            data[k : k + 2] = data[j : j + 2]
            break
    data[j : j + 2] = target
    data[i + 5] &= 0x7E
    data[j + 5] &= 0x7E
    data[i + 38] = 0
    pack_into("<H", data, j + 64, 1)
    for at, value in ((i + 55, 900), (i + 72, 960), (i + 76, 250), (j + 57, 1), (j + 74, 1), (j + 78, 0)):
        pack_into("<H", data, at, value)
    focus(data, player, game)


def fallen(stage):
    # sub_26180 取第 49 字节的掉落类型，sub_1D990 按 0x601c4 转入倒地事件。
    unit, event = {
        5: (12, 8),
        7: (14, 11),
        12: (37, 18),
        14: (16, 20),
        25: (86, 42),
        26: (16, 43),
        29: (12, 48),
    }[stage]
    path = (
        ARCHIVE
        / "fdps"
        / ("turn-event-10/turn4/dos/FDE.SAV" if stage == 7 else f"stage{stage - 1}-handoff/stage{stage}.SAV")
    )
    b = bytearray(decode_save(path))
    assert b[META + 2] == stage
    if stage == 25:
        # 原档尚未部署第 2 组。直接构造已部署且只剩末员的事件槽，使用本关敌军记录作载体。
        assert b[META + 1] == 80
        for n in range(80, 87):
            b[actor(n) : actor(n + 1)] = b[actor(16) : actor(17)]
            b[actor(n) + 49 : actor(n) + 52] = bytes([2, 42, 0])
            b[actor(n) + 5] |= 1
        b[META + 1] = 87
    if stage == 26:
        for n in (13, 14, 15):
            b[actor(n) + 5] |= 1
    if stage in (25, 26):
        b[0x30A3 + 18] = 0
    assert b[actor(unit) + 49 : actor(unit) + 52] == bytes([2, event, 0])
    duel(b, "fdps", 0, unit)
    b[META + 14] = 0
    route = scripted("e e e e 4000") + ENTER * (18 if stage != 29 else 34)
    target = unpack_from("<I", model("fdps")[1], 0x601C4 + 4 * event)[0]
    return fixture(path, b, f"fall-{stage:02d}", route, require=(target,))


def ps_finish(stage):
    names = {
        13: "handoff",
        15: "from-stage14",
        18: "from-ordinary",
        19: "from-stage18",
        20: "from-stage19",
        21: "reward",
        22: "trade",
        28: "from-stage27",
    }
    path = DISPATCH / f"stage{stage}-last-strike" / (names.get(stage, "FDE") + ".SAV")
    b = bytearray(decode_save(path))
    assert b[META + 2] == stage
    player = {2: 2, 16: 7, 18: 4, 19: 1, 20: 2, 21: 3, 22: 3, 24: 1, 27: 1}.get(stage, 0)
    focus(b, player, "fdps")
    b[META + 14] = 0
    b[actor(player) + 60] = 99
    route = scripted("e e e e 3300") + ENTER * 46 + ["esc"] + ENTER * 8
    return fixture(path, b, f"finish-{stage:02d}", route)


def fd2_magic(spell):
    # field_magic_battle_animation @0x2ff01 与地图效果表 0x51d01。
    # 借用同一角色的后期记录，使一次确认只能选到目标法术。
    path = ROOT / "original_game/START.SAV"
    donor = ROOT / "original_game/FD2.SAV"
    b = bytearray(decode_save(path))
    late = decode_save(donor)
    assert late[actor(1) + 7 : actor(1) + 9] == bytes([52, 9])
    i = actor(1)
    b[i : i + 80] = late[i : i + 80]
    b[i : i + 5] = bytes([7, 16, 1, 0, 0])
    b[i + 5] = 0
    b[i + 26 : i + 31] = (1 << spell).to_bytes(5, "little")
    b[i + 34 : i + 40] = bytes(6)
    support = spell in (13, 14, 15, 16, 17, 18, 19, 20, 21, 23, 24, 32, 33, 34, 35)
    if support:
        b[actor(0) : actor(0) + 2] = bytes([7, 15])
        pack_into("<H", b, actor(0) + 64, 8)
        if spell in (20, 21):
            b[actor(0) + 37] = 3
    else:
        b[actor(11) : actor(11) + 2] = bytes([7, 15])
        pack_into("<HH", b, actor(11) + 64, 1800, 1800)
    focus(b, 1, "fd2")
    seq = scripted("e e l e e e")
    if spell == 23:
        seq += scripted("r r e")
    seq += [8500] + ENTER * 6 + ["esc"]
    case = fixture(path, b, f"magic-{spell:02d}", seq)
    case["source"]["donor_sha256"] = sha(donor.read_bytes())
    return case


def ps_magic(spell):
    # sub_27840 和 sub_27C20 从五字节已习得掩码选择招式。
    path = ARCHIVE / "fdps/field-spell27/fixture.sav"
    data = bytearray(decode_save(path))
    assert data[META + 2] == 27 and data[actor(2) + 6] == 2
    caster = 2
    for slot in range(12):
        at = actor(slot)
        if data[at + 26 + spell // 8] & (1 << (spell % 8)):
            caster = slot
            break
    i = actor(caster)
    data[i + 26 : i + 31] = (1 << spell).to_bytes(5, "little")
    data[i + 5] &= 0x7E
    data[i + 38] = 0
    pack_into("<HH", data, i + 68, 600, 600)
    focus(data, caster, "fdps")
    data[META + 14] = 1
    route = scripted("e e l e e e 9500 e e e e x")
    return fixture(path, data, f"spell-{spell:02}", route)


def village(label, save, route):
    path = ARCHIVE / "fdps" / save
    data = bytearray(decode_save(path))
    # 手工槽 3。沿用原有名册、道具、等级和城镇，另准备充足的钱测试消费分支。
    start = 0x312B + 2 * 0xA28
    assert 0 < data[start + 0xA01] <= 32
    pack_into("<I", data, start + 0xA02, 60000)
    return fixture(path, data, "town-" + label, scripted("u e 2600 " + route), menu="load")


def cases(group):
    if group in ("state1", "state2"):
        stages = (5, 7, 12, 14) if group == "state1" else (25, 26, 29)
        samples = []
        for n in stages:
            case = dict(fallen(n), name=f"state-{n:02}", field=True)
            if n in (5, 26, 29):
                case["name"] = f"settled-{n:02}"
                case["route"] += ENTER * (28 if n == 5 else 21) + [4200]
            samples.append(case)
        return "fdps", int(group[-1]), samples
    if group == "early":
        return "fdps", 1, [fallen(n) for n in (5, 7, 12, 14)] + [ps_finish(n) for n in (2, 5, 10, 14)]
    if group == "late":
        return "fdps", 2, [fallen(n) for n in (25, 26, 29)] + [ps_finish(n) for n in (19, 22, 25, 28)]
    if group == "magic":
        return "fd2", 1, [fd2_magic(n) for n in (3, 7, 9, 10, 12, 13, 17, 20, 22, 23, 26, 32, 34)]
    if group == "spells":
        return "fdps", 2, [ps_magic(n) for n in (0, 5, 9, 14, 17, 20, 26, 29, 33, 34, 38)]
    if group == "town":
        return (
            "fdps",
            2,
            [
                village(
                    "growth",
                    "village-church-growth/GROWTH.SAV",
                    "r r e 1400 r e 1000 e e 12000 e e e e e x l e r e e",
                ),
                village(
                    "services",
                    "village-church-services/CHURCH.SAV",
                    "r r e 1500 l e e r x s r e x x l e l e x e u e r e x x l e r e e x",
                ),
                village("tavern", "village-tavern-bonus/BONUS.SAV", "r e 1200 e e s 12000 e e r e e x x e"),
                village(
                    "shop",
                    "event44-cross-disc-turn3/round3.SAV",
                    "l e 1200 e e e e e x r e e x x x r r r r e e l e e e e x x x",
                ),
            ],
        )
    raise ValueError(group)


if __name__ == "__main__":
    raise SystemExit(int(bool(batch(*cases(sys.argv[1]), cycles=8000))))
