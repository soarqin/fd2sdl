"""按未命中的实际分派入口和交互停顿选择特殊存档。"""

from struct import unpack_from
import sys

from battles import fd2_base
from fd2_save_checks import SLOT_BASE, ROSTER_SIZE, NO_TOWN
from guest import model
from routes import ARCHIVE, batch, scripted, ENTER, archived
from special import decode_save, ps_magic, META
from run import encode, sha


def deploy(stage):
    # field_manual_slot_load @0x2986f、field_town_selection_execute 的选项 2。
    # 手动槽 1 的名册来自同关，避免往另一关强加不存在的单位。
    path = fd2_base(stage)
    b = decode_save(path)
    at = SLOT_BASE + ROSTER_SIZE
    assert b[META + 2] == stage and 1 <= b[at + 1] <= 32
    new = bytearray(b)
    new[at] = stage
    if stage in NO_TOWN:
        route = scripted("e 4500 x 3500")
    else:
        route = scripted("e 5200 l 850 l 850 e 2500 e 3000")
    if b[at + 1] > (16 if stage < 27 else 20) or stage in NO_TOWN:
        route += scripted("e d e d e d e d e d e d e d e d e d e d e d e d e d e d e e e 4500")
    route += ENTER * (60 if stage == 1 else 30)
    source = dict(
        file=str(path), sha256=sha(path.read_bytes()), edits=[[at, b[at], stage]] if b[at] != stage else []
    )
    return dict(name=f"deploy-{stage:02}", fixture=encode(new), menu="load", route=route, source=source)


def village(name, save, seq):
    path = ARCHIVE / "fdps" / ("village-" + name) / (save + ".SAV")
    return dict(name="service-" + name, fixture=path, menu="load", route=scripted("u 1400 e 9500 " + seq))


def late():
    # 菜单需要等房屋缩放、肖像和文字全部显示后才能接收方向键。
    yield village("church-growth", "GROWTH", "r 1900 r 1900 e 9300 r 1200 e 2300 e 1800 e 35000 e e x")
    yield village(
        "church-services",
        "CHURCH",
        "r 2200 r 2200 e 9700 l 1300 e 2500 e 2400 r e s r e 3200 e e l e l e 2600 e e e u e 8000 r e x",
    )
    yield village("tavern-bonus", "BONUS", "r 2200 e 9600 e 3200 e 26000 s 4300 e e r e 2300 e 2200 x")
    yield village("shop-trade", "TRADE", "l 2400 e 10000 r e 2300 e 2200 e e e e x x r r e e e e e e l e x")
    yield village(
        "shop-equip", "EQUIP", "l 2400 e 10000 l e 2300 e d d e 1800 d e 1900 d d s x r e l x x r d r e e e"
    )
    yield dict(
        name="map-zoom",
        fixture=ARCHIVE / "fdps/event44-cross-disc-turn3/round3.SAV",
        route=[
            7400,
            ("f1", 240, 3400),
            ("tab", 170, 5500),
            "x",
            2400,
            ("tab", 180, 6500),
            "x",
            1400,
            "f1",
            4200,
            "s",
            3000,
            "d",
            1700,
            "f1",
            4000,
            "t",
            6000,
            "f1",
            3300,
            "x",
        ],
    )
    yield dict(
        name="cast-roll",
        fixture=ARCHIVE / "fdps/final-field/fixture.sav",
        route=ENTER * 4 + [6500] + [("enter", 85, 195)] * 760 + [88000, 55000],
    )
    for n in (13, 23):
        case = ps_magic(n)
        case.update(name=f"magic-field-{n}", route=scripted("1300 e 850 e 900 l 950 e 1300 e 1600 x x x"))
        yield case


def event_files():
    return sorted((ARCHIVE / "fd2/stage-opcodes").glob("*/fixture.sav"))


def events():
    import re

    # 只回放缺失的入口，已有 PC 集包括此前所有通过的原版游玩记录。
    from run import REFERENCE
    from struct import iter_unpack
    import json
    import zlib

    hits = set()
    for path in REFERENCE.glob("fd2-*/report.json"):
        if json.loads(path.read_bytes())["complete"]:
            hits.update(
                pc for pc, _, _ in iter_unpack("<IBI", zlib.decompress((path.parent / "pc.z").read_bytes()))
            )
    table = unpack_from("<85I", model("fd2")[1], 0x51B91)
    candidates = []
    for p in event_files():
        name = p.parent.name
        if name.startswith("opcode"):
            target = int(re.match(r"opcode(\d+)", name)[1])
        elif name in (
            "stage25-58",
            "chapter29-cell-75-notice",
            "chapter29-commander-72",
            "stage29-81-82-state2",
        ):
            target = {
                "stage25-58": 58,
                "chapter29-cell-75-notice": 75,
                "chapter29-commander-72": 72,
                "stage29-81-82-state2": 81,
            }[name]
        else:
            continue
        candidates.append((target, name))
    for target, name in sorted(candidates, reverse=True):
        if table[target] in hits:
            continue
        case = archived("fd2", "stage-opcodes/" + name, limit=16)
        case["name"] = "event-" + name
        case["route"] = [1200] + [(k, 75, max(gap, 660)) for k, hold, gap in case["route"][:-1]] + [1500]
        yield case
        for p in REFERENCE.glob("fd2-" + case["name"] + "-*/report.json"):
            if json.loads(p.read_bytes())["complete"]:
                hits.update(
                    pc for pc, _, _ in iter_unpack("<IBI", zlib.decompress((p.parent / "pc.z").read_bytes()))
                )


def idle():
    # 静止战场的待机动作和调色板由不同的时钟推进。先留两秒的无按键帧，再测试光标响应。
    for stage, folder in ((16, "opcode40-chapter17"), (29, "opcode80")):
        yield dict(
            name=f"idle-{stage}",
            fixture=ARCHIVE / "fd2/stage-opcodes" / folder / "fixture.sav",
            route=[23] * 96 + ["z", "e", "x"],
        )


if __name__ == "__main__":
    if sys.argv[1] == "town":
        result = batch("fdps", 2, late(), 9000)
    elif sys.argv[1] == "idle":
        result = batch("fd2", 1, idle(), 8000)
    elif sys.argv[1] == "events":
        result = batch("fd2", 1, events(), 8000)
    else:
        result = batch("fd2", 1, (deploy(int(s)) for s in sys.argv[1:]), 8000)
    raise SystemExit(int(bool(result)))
