"""用旧结算存档分别核实原版判胜和下一关的入场。"""

from struct import unpack_from

from guest import model
from run import META, decode_save
from routes import ARCHIVE, DISPATCH, batch, scripted, ENTER
from special import actor, fixture, focus

EARLY = ARCHIVE / "fd2/early-stages"


def transfers():
    image = model("fd2")[1]
    wins = unpack_from("<30I", image, 0x51DE9)
    entries = unpack_from("<30I", image, 0x51D71)
    sources = {}
    for path in sorted(EARLY.glob("settle-*/hotel.SAV")):
        data = decode_save(path)
        sources.setdefault(data[0x3B2B], path)
        stage = data[META + 2]
        if stage not in (4, 7, 8, 9, 11, 25, 28) or "25-five" in str(path):
            continue
        # 酒店存档的活动区是通关前准备的同一战场。通过继续游戏重新触发结算。
        yield dict(
            name=f"clear-{stage:02}",
            fixture=path,
            route=scripted("1200 z 740 e 990 x 1500") + ENTER * 57,
            require=(wins[stage],),
        )
    for stage in (3, 5, 6, 8, 9, 11, 13, 14, 15, 16, 17, 21, 22, 23, 25, 26, 27, 28):
        path = sources[stage]
        data = decode_save(path)
        if stage in (22, 23, 27, 28):
            route = scripted("e 4500 x 3300")
        else:
            route = scripted("e 5000 l 700 l 700 e 2400 e 2400")
        if data[0x3B2C] > 16 or stage in (22, 23, 27, 28):
            # field_deployment_select_execute 每次确认后自动移到下一个未选成员。
            # 第 25 关最后一席留给必须出战的队员，先选 14 人，再右移 11 格确认。
            route += ENTER * (19 if stage >= 27 else 14 if stage == 25 else 15) + [1500]
            if stage in (16, 21, 25):
                route += ["right"] * ({16: 2, 21: 7, 25: 11}[stage])
        route += ENTER * 42
        yield dict(
            name=f"intro-{stage:02}", fixture=path, route=route, menu="load", require=(entries[stage],)
        )


def objectives():
    wins = unpack_from("<30I", model("fdps")[1], 0x60304)
    for stage, dir_name, unit, seq in (
        (2, "stage2-last-strike/unit2", 2, "e 1050 e 1100 e 1500 e 6000"),
        (7, "stage7-objective/FDE", None, "r 1400 e 2100 l 2100 e 11500"),
        (9, "stage9-exit/FDE", None, "e 4300 d 3600 e 4600 d 3200 e 12800"),
        (17, "stage17-special/FDE", 9, "e 900 e 1200 e 1300 e 7200"),
    ):
        path = DISPATCH / (dir_name + ".SAV")
        b = bytearray(decode_save(path))
        assert b[META + 2] == stage
        if unit is not None:
            i = actor(unit)
            assert b[i + 6] == 2
            x, y = b[i : i + 2]
            b[META + 3 : META + 5] = bytes((max(0, x - 6), max(0, y - 4)))
            focus(b, unit, "fdps")
        route = scripted("2200 " + seq) + ENTER * 84
        if stage == 9:
            route[3] = ("down", 190, 3250)
        yield fixture(path, b, f"objective-{stage:02}", route, require=(wins[stage],))


if __name__ == "__main__":
    failed = batch("fdps", 1, objectives(), 9000)
    failed.extend(batch("fd2", 1, transfers(), 8000))
    raise SystemExit(int(bool(failed)))
