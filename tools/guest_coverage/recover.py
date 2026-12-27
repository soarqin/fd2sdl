"""从原版介质和声明式测试条件重建输入。不会读取历史录制、存档副本或上次统计。"""

import argparse
from collections import defaultdict
from functools import lru_cache
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import pack, pack_into

if __package__:
    from . import miles
    from .templates import ROOT, fd2_units, fdps_units, validate
else:
    import miles
    from templates import ROOT, fd2_units, fdps_units, validate
from fd2_save_checks import FILE_SIZE, META, SLOT_BASE, SLOT_STRIDE, ROSTER_SIZE, UNITS, STRIDE, crypt

# 63745b9 的记录使用整份输入清单的摘要。兼容它时仍要逐项核对存档、按键和必经入口。
FIRST_MANIFEST = {
    "fd2": "22f898b5b111ec024548821535ac06d9af7b93914908efd25c6feec572efc4f8",
    "fdps": "7b7e198e341e514d5bf5ad43a29831d0cee9c0ae11229a63922d90ab5c777827",
}

# 只给新档的有意义字段赋值。原版写入不完整的堆尾和缓存不参与输入定义。
FIELDS = {
    "x": (0, 1),
    "y": (1, 1),
    "facing": (3, 1),
    "walking": (4, 1),
    "flags": (5, 1),
    "side": (6, 1),
    "icon": (7, 1),
    "id": (8, 1),
    "spells": (26, 5),
    "kind": (31, 1),
    "job": (32, 1),
    "level": (33, 1),
    "atkUp": (34, 1),
    "defUp": (35, 1),
    "hitUp": (36, 1),
    "poison": (37, 1),
    "lock": (38, 1),
    "silence": (39, 1),
    "drop": (49, 1),
    "reward": (50, 2),
    "ai": (52, 1),
    "arg1": (53, 1),
    "arg2": (54, 1),
    "attack": (55, 2),
    "defense": (57, 2),
    "move": (59, 1),
    "xp": (60, 1),
    "target": (61, 1),
    "accuracy": (62, 2),
    "hp": (64, 2),
    "maxHp": (66, 2),
    "mp": (68, 2),
    "maxMp": (70, 2),
    "ap": (72, 2),
    "dp": (74, 2),
    "hit": (76, 2),
    "evade": (78, 2),
}


def unit(base, edits):
    if len(base) != STRIDE:
        raise ValueError("bad unit length")
    data = bytearray(base)
    for key, value in edits.items():
        if key == "items":
            for no, item in value.items():
                slot = int(no)
                if not 0 <= slot < 8:
                    raise ValueError("invalid inventory slot")
                flag, number = (
                    (128, 255) if item is None else (64 if str(item).startswith("+") else 0, int(item))
                )
                if item is not None and not 0 <= number < 255:
                    raise ValueError("invalid item")
                data[10 + slot * 2 : 12 + slot * 2] = bytes([flag, number])
        else:
            at, n = FIELDS[key]
            data[at : at + n] = value.to_bytes(n, "little")
    return bytes(data)


def route(script):
    """按键、毫秒等待、键/按住/松开间隔以及重复次数。"""
    result = []
    for token in script.split():
        value, _, times = token.partition("*")
        n = int(times or 1)
        if not 1 <= n <= 1000:
            raise ValueError(token)
        if "/" in value:
            key, hold, gap = value.split("/")
            action = [key, int(hold), int(gap)]
        else:
            action = int(value) if value.isdecimal() else value
        if isinstance(action, list):
            # 持续按住主键盘 1 或 2 时只拆分采样。trace.inc 仅在键值变化时发松键。
            if not 0 < action[1] <= 120000 or not (0 < action[2] <= 120000 or
                                                   (action[0] in ("1", "2") and action[2] == 0)):
                raise ValueError(token)
            key = action[0]
        elif isinstance(action, int):
            if not 0 < action <= 120000:
                raise ValueError(token)
            key = None
        else:
            key = action
        if (
            key is not None
            and key not in ("d down e enter esc f1 f2 home l left r right s space t tab u up x z a g "
                            "insert delete kpenter extra_lt_gt 1 2").split()
        ):
            raise ValueError(token)
        result.extend([action] * n)
    return result


# sub_29660 @0x29660 在首次到达标题前写出两套调色板混色表。
# 摘要来自空目录启动的 FDPS.EXE，四份结果也与安装版已有缓存逐字节一致。
PALETTE_CACHE = {
    "FMER1.TMP": "6d898b4e62fe3edede4ea8e7f0a13a25add4d048cbd466b7291db1bf600bd352",
    "FMER2.TMP": "32a26cf8059e2903267d849e10c62030a4a5ee1dccf01b30446ee15c62fc4940",
    "MER1.TMP": "370f8884cf29d0c30e76034d4c76a9395e6dca7e7bfbd618aaf0ba52c35db274",
    "MER2.TMP": "991eae6b72561098d6fc78d12737f6050745eb4634b0580e54142bb956fc7eab",
}


def palette_files(game, enabled):
    if enabled is False:
        return {}
    if game != "fdps" or enabled is not True:
        raise ValueError("invalid palette cache setting")
    return PALETTE_CACHE


# 无档开局只在进入首战后开始发送战场操作。原版控制器入口和章卡返回点分别为
# field_controller_input @0x117e7 和 sub_20C60 的 0x20e8c。
FIRST_BATTLE = {"fd2": (0x117e7, 1200), "fdps": (0x20e8c, 6400)}


def title_hashes(game, fresh, known):
    if game == "fdps":
        return known["empty" if fresh else "with-save"]
    if fresh:
        # 只有 START 的 320×200 标题。以原版显存及 DAC 转成 RGBA。
        return ("231f54b83b982d9650df49f186c32c84efde1eeb95096e9c71f6d6eb20f87877",)
    return known["fd2"]


def mdi_assets(game, home, ail_log, fd2_mdi):
    """仅为 FDPS 驱动诊断补齐两个已登记的 Miles 文件，不覆盖安装目录内的文件。"""
    if fd2_mdi is False:
        return {}
    if game != "fdps" or ail_log is not True or fd2_mdi is not True:
        raise ValueError("invalid MDI diagnostics")
    names = ("MDI.INI", "SBPRO2.MDI")
    if any(p.name.upper() in names for p in home.iterdir()):
        raise ValueError("MDI file already present in FDPS")
    pinned = json.loads((ROOT / "docs/formats/original-reference.json").read_bytes())["files"]
    base = (ROOT / "original_game").resolve(strict=True)
    files = {name: base / name for name in names}
    for name, path in files.items():
        if path.resolve(strict=True) != path or sha256(path.read_bytes()).hexdigest() != pinned[name]["sha256"]:
            raise ValueError(f"different MDI diagnostic asset: {name}")
    return files


# 只使用 DOSBox 0.74-3 的内置设备。保留游戏的 DIG.INI 和 MDI.INI。
SOUND_CARDS = {
    "absent": "[sblaster]\nsbtype=none\noplmode=none\n",
    "relocated": "[sblaster]\nsbbase=240\nirq=5\ndma=3\n",
}

# Watcom 的 __isindst 同时依赖年份、日序、时区和当日秒数。
# 固定在闰年，用 BIOS 时钟的 tick 值，避免用运行测试时的主机日期。
GUEST_TIMES = {
    "leap-day": (2, 29, 0x40000, "UTC0"),
    "julian-start": (3, 1, 0x10000, "EST5EDT,J60/2,J300/2"),
    "southern-end": (4, 7, 0x20000, "AEST-10AEDT-11,M10.1.0/2,M4.1.0/3"),
    "julian-summer": (7, 1, 0x10000, "EST5EDT,J60/2,J300/2"),
    "southern-start": (10, 6, 0xa0000, "AEST-10AEDT-11,M10.1.0/2,M4.1.0/3"),
    "year-end": (12, 31, 0x170000, "CET-01:00:00CEST-02:00:00,J60/02:00:00,J300/03:00:00"),
}


def diagnostic_config(card, calendar, ail_log, bonus_date=False, tz_rules=False):
    """只允许固定的模拟器配置和日期。配方不能提供程序字节或 DOS 命令。"""
    if card is None and calendar is None:
        return "", None
    if (ail_log is not True or bonus_date or tz_rules or
            card is not None and (not isinstance(card, str) or card not in SOUND_CARDS) or
            not isinstance(calendar, str) or calendar not in GUEST_TIMES):
        raise ValueError("invalid DOS diagnostic profile")
    month, day, ticks, _ = GUEST_TIMES[calendar]
    # INT 21h/AH=2Bh 设置 dos.date。0.74-3 不支持 AH=2Dh，用 INT 1Ah/AH=01h 设置 BIOS_TIMER。
    clock = (b"\xb9" + pack("<H", 1996) + bytes([0xba, day, month]) + bytes.fromhex("b42bcd21")
             + b"\xb9" + pack("<H", ticks >> 16) + b"\xba" + pack("<H", ticks & 0xffff)
             + bytes.fromhex("b401cd1ac3"))
    return SOUND_CARDS.get(card, ""), clock


def dos_settings(ail_log=False, no87=False, tz_rules=False, guest_time=None):
    """固定开关，不允许配方把任意命令写入 DOSBox 配置。"""
    if any(type(v) is not bool for v in (ail_log, no87, tz_rules)) or (tz_rules and not ail_log):
        raise ValueError("invalid DOS diagnostics")
    settings = ["set AIL_DEBUG=AIL.LOG", "set AIL_SYS_DEBUG=1"] if ail_log else []
    if no87:
        settings.append("set NO87=1")
    if tz_rules:
        # Watcom _parse_tz @0x47488 / 0x521cd 由 AIL 日志取时触发。
        settings.append("set TZ=CET-01:00:00CEST-02:00:00,M3.5.0/02:00:00,M10.5.0/03:00:00")
    if guest_time is not None:
        diagnostic_config(None, guest_time, ail_log, tz_rules=tz_rules)
        settings.append("set TZ=" + GUEST_TIMES[guest_time][3])
    return settings


def pulses(token):
    """一次操作实际发送的按键和时长，供采集与逐项时间线核对共用。"""
    if isinstance(token, int):
        return (("none", token),)
    key, hold, gap = (token, 80, 460) if isinstance(token, str) else token
    if key in ("1", "2") and gap == 0:
        return ((key, hold),)
    names = dict(e="enter", x="esc", s="space", l="left", r="right", u="up", d="down", z="z", t="tab")
    return ((names.get(key, key), hold), ("none", gap))


def roster(data, start, ids, actors, limit):
    if not 1 <= len(ids) <= limit:
        raise ValueError(f"invalid roster count {len(ids)}")
    for i, name in enumerate(ids):
        at = start + i * STRIDE
        data[at : at + STRIDE] = actors[name]


def edit_units(data, start, count, edits):
    for index, changes in edits.items():
        i = int(index)
        if not 0 <= i < count:
            raise ValueError("edit outside the active unit list")
        at = start + i * STRIDE
        data[at : at + STRIDE] = unit(data[at : at + STRIDE], changes)


def expand(base, changes):
    if isinstance(changes, list):
        return changes
    result = base[:]
    for i, token in changes.items():
        if not 0 <= int(i) < len(result):
            raise ValueError("invalid unit index")
        result[int(i)] = token
    return result


def prepare(game, home, recipes):
    if not __debug__:
        raise ValueError("assertions required")
    validate(home, game)
    actors = {}
    maps = []
    build = fd2_units if game == "fd2" else fdps_units
    for stage, (metadata, templates) in enumerate(build(home, actors)):
        maps.append(metadata)
        actors.update({f"m{stage}.{i}": a for i, a in enumerate(templates)})
    for name, (source, edits) in recipes["units"].items():
        if name in actors:
            raise ValueError(f"duplicate unit {name}")
        actors[name] = unit(actors[source], edits)
    parties = {}
    for name, (parent, changes) in recipes["parties"].items():
        parties[name] = expand(parties[parent] if parent else [], changes)
    formations = {}
    for name, (parent, changes) in recipes["formations"].items():
        formations[name] = expand(formations[parent] if parent else [], changes)
    return maps, actors, parties, formations


def save_bytes(resources, scenario):
    if scenario.get("menu") in ("first-save", "first-manual"):
        if scenario.get("base") != "new-game" or scenario.get("stage") != 0:
            raise ValueError("first save must start a new game")
        return b""
    maps, actors, parties, formations = resources
    data = bytearray(FILE_SIZE)
    for i in range(4):
        data[SLOT_BASE + i * SLOT_STRIDE + ROSTER_SIZE] = 255
    stage = scenario["stage"]
    if not 0 <= stage < len(maps):
        raise ValueError(stage)
    meta = maps[stage]
    data[: len(meta)] = meta
    for slot, turn in scenario.get("schedule", {}).items():
        i = int(slot)
        if not 0 <= i < 16 or meta[4 + i * 3] == 255:
            raise ValueError("invalid turn event")
        data[3 + i * 3] = turn
    # MAP 的 16 组宝箱记录位于 +0x53..+0x82。金钱只覆盖已有金钱箱的金额。
    for index, amount in scenario.get("chest_funds", {}).items():
        i = int(index)
        if not 0 <= i < 16 or meta[83 + i * 3] != 1 or not 0 <= amount <= 0x7fff:
            raise ValueError("invalid chest amount")
        pack_into("<H", data, 84 + i * 3, amount)
    # FDPS sub_184F0 @0x188d8 从已存的奖励记录读事件号，再调用 50 项事件表。
    for index, event in scenario.get("chest_events", {}).items():
        i = int(index)
        if not 0 <= i < 16 or not 0 <= event < 50 or index in scenario.get("chest_funds", {}):
            raise ValueError("invalid chest event")
        pack_into("<BH", data, 83 + i * 3, 2, event)
    for i, offset, value in scenario.get("templates", []):
        if not 0 <= i < meta[2] or not 0 <= offset < 26:
            raise ValueError("invalid map template")
        data[0x83 + 26 * i + offset] = value
    for i, value in scenario.get("flags", {}).items():
        if not 0 <= int(i) < 32:
            raise ValueError("invalid terrain flag")
        data[0x30A3 + int(i)] = value
    # 已登场的增援保留在阵尾。移动脚本按原始槽号寻址，离场的单位也不能压缩掉。
    army = [*formations[scenario["formation"]], *scenario.get("reinforcements", [])]
    party = parties[scenario["party"]]
    roster(data, UNITS, army, actors, 96)
    roster(data, 0x8A3, party, actors, 32)
    edit_units(data, UNITS, len(army), scenario.get("actors", {}))
    edit_units(data, 0x8A3, len(party), scenario.get("members", {}))
    pack_into(
        "<3B2B2B2BBI4B",
        data,
        META,
        scenario["turn"],
        len(army),
        stage,
        *scenario["camera"],
        *scenario["cursor"],
        *scenario["focus"],
        len(party),
        scenario["gold"],
        *scenario["options"],
    )
    if "slot" in scenario:
        slot = scenario["slot"]
        if slot not in (0, 2):
            raise ValueError("unsupported slot")
        start = SLOT_BASE + slot * SLOT_STRIDE
        roster(data, start, party, actors, 32)
        edit_units(data, start, len(party), scenario.get("members", {}))
        if slot == 2:
            pack_into("<I", data, start + 0x9EC, int(scenario.get("claimed", False)))
        pack_into(
            "<BBI4B", data, start + ROSTER_SIZE, stage, len(party), scenario["gold"], *scenario["options"]
        )
    if "second_stage" in scenario:
        # 旅馆读档拒绝无城镇关卡。第二槽只换章节，保留首槽的完整名册、选项和资金。
        other = scenario["second_stage"]
        if scenario.get("slot") != 0 or not 1 <= other < len(maps):
            raise ValueError("invalid second manual stage")
        start = SLOT_BASE + SLOT_STRIDE
        data[start : start + SLOT_STRIDE] = data[SLOT_BASE:start]
        data[start + ROSTER_SIZE] = other
    if "tavern_load" in scenario:
        # FDPS 从第三槽进入酒馆，再从第一槽读入另一支队伍。
        other, team = scenario["tavern_load"]
        if scenario.get("slot") != 2 or not 1 <= other < len(maps):
            raise ValueError("invalid tavern load")
        roster(data, SLOT_BASE, parties[team], actors, 32)
        pack_into("<BBI4B", data, SLOT_BASE + ROSTER_SIZE, other, len(parties[team]),
                  scenario["gold"], *scenario["options"])
    pack_into("<I", data, FILE_SIZE - 4, sum(data[:-4]))
    return crypt(data)


def recipe_path(game):
    if game not in ("fd2", "fdps"):
        raise ValueError(game)
    return Path(__file__).with_name("scenarios") / (game + ".json")


def extensions(game):
    return json.loads(recipe_path(game).with_name("extensions.json").read_bytes())[game]


def extend(routes, additions):
    result = routes.copy()
    for name, definition in additions.items():
        if name in routes or definition["base"] not in routes:
            raise ValueError(f"invalid derived route {name}")
        parent = routes[definition["base"]]
        # 只继承存档条件。旧操作的成功判据和取样位置不可自动带入。
        case = {k: v for k, v in parent.items() if k not in ("keys", "require", "field", "sample", "stop")}
        if not definition.get("keys") or not definition.get("require"):
            raise ValueError(f"missing input or checkpoint for {name}")
        if "stop" in definition:
            address, delay = definition["stop"]
            if address not in definition["require"] or not 0 < delay <= 120000:
                raise ValueError(f"invalid stop for {name}")
        result[name] = {**case, **definition}
    return result


def recipe_sources(game, name, case):
    # 单条路线以外的调整不影响本条。模板、队伍、关卡变化由生成后的存档摘要核对。
    data = json.dumps(case, sort_keys=True, separators=(",", ":")).encode()
    return {"recipe": name, "route_sha256": sha256(data).hexdigest()}, {
        "recipe": name,
        "sha256": FIRST_MANIFEST[game],
    }


@lru_cache(maxsize=2)
def inputs(game, home):
    spec = json.loads(recipe_path(game).read_bytes())
    resources = prepare(game, home, spec)
    return resources, extend(spec["routes"], extensions(game))


def rebuild(game, home, name):
    resources, routes = inputs(game, home)
    return save_bytes(resources, routes[name])


def empty_iso():
    """生成只有根目录的 ISO 9660 数据盘，供原版在找不到 PACK.VFS 后换盘。"""
    block, count = 2048, 24
    image = bytearray(count * block)
    volume = memoryview(image)[16 * block:17 * block]
    volume[:7] = b"\x01CD001\x01"
    volume[8:72] = b"".ljust(32) + b"EMPTY".ljust(32)
    volume[80:88] = pack("<I", count) + pack(">I", count)
    volume[120:132] = (pack("<H", 1) + pack(">H", 1)) * 2 + pack("<H", block) + pack(">H", block)
    volume[132:148] = pack("<I", 10) + pack(">I", 10) + pack("<I", 18) + bytes(4)
    volume[148:152] = pack(">I", 19)
    volume[190:813] = b" " * 623
    volume[813:881] = (b"0" * 16 + b"\0") * 4
    volume[881] = 1
    image[17 * block:17 * block + 7] = b"\xffCD001\x01"
    for sector, order in ((18, "<"), (19, ">")):
        pack_into(order + "BBIHBx", image, block * sector, 1, 0, 20, 1, 0)
    root = (b"\x22\0" + pack("<I", 20) + pack(">I", 20) + pack("<I", block) + pack(">I", block)
            + bytes((98, 1, 28, 0, 0, 0, 0, 2, 0, 0, 1, 0, 0, 1, 1)))
    volume[156:190] = root + b"\0"
    image[20 * block:20 * block + 68] = root + b"\0" + root + b"\1"
    return bytes(image)


def comparison_routes(game, routes):
    """从场景定义选出 37 个对照和 6 个启动、部署、过关及日期分支。"""
    if game == "fdps":
        return {
            name
            for name, case in routes.items()
            if case.get("field") and name not in ("state-05", "state-26", "state-29")
        } | {
            "new-game",
            "wheel",
            "objective-09",
        }
    by_stage = {}

    def order(name):
        return (
            not name.startswith("idle-"),
            not name.startswith("event-"),
            not name.startswith("magic-"),
            "victory-" in name,
            name,
        )

    for name in sorted(routes, key=order):
        case = routes[name]
        if case.get("menu", "continue") == "continue":
            by_stage.setdefault(case["stage"], name)
    if set(by_stage) != set(range(30)):
        raise ValueError("incomplete battle stages")
    return set(by_stage.values()) | {"deploy-01", "intro-25", "new-game"}


def collect(game, home, selected, verify_only):
    resources, routes = inputs(game, home)
    groups = defaultdict(list)
    for name, case in routes.items():
        if selected and name not in selected:
            continue
        if not selected and "base" in case:
            continue
        if not re.fullmatch(r"[a-z0-9_-]+", name):
            raise ValueError(name)
        raw = save_bytes(resources, case)
        script = route(case["keys"])
        if not script:
            raise ValueError(name)
        switches = tuple(case.get(flag, False) for flag in
                         ("bonus", "exit", "ail_log", "no87", "tz_rules", "swap_disc", "fd2_mdi", "empty_disc"))
        if any(type(v) is not bool for v in switches) or (switches[7] and (game != "fdps" or not switches[5])):
            raise ValueError(f"invalid guest switches in {name}")
        card, calendar = case.get("sound_card"), case.get("guest_time")
        diagnostic_config(card, calendar, switches[2], switches[0], switches[4])
        dos_settings(*switches[2:5], calendar)
        mdi_assets(game, home, switches[2], switches[6])
        palette_files(game, case.get("palette_cache", False))
        profile = case.get("miles")
        miles.settings(game, home, profile, switches[2], switches[6])
        groups[case.get("disc", 1), case["cycles"], *switches, card, calendar, profile].append((name, case, raw, script))
    if not groups:
        raise ValueError("no matching routes")
    print(game, sum(map(len, groups.values())), "constructed routes", flush=True)
    if verify_only:
        return
    from guest import Game
    from run import capture

    failures = []
    for environment, group in groups.items():
        (disc, cycles, bonus, observe_exit, ail_log, no87, tz_rules, swap_disc, fd2_mdi,
         empty_disc, card, calendar, profile) = environment
        with Game(game, disc, cycles, bonus_date=bonus, observe_exit=observe_exit,
                  ail_log=ail_log, no87=no87, tz_rules=tz_rules, swap_disc=swap_disc, fd2_mdi=fd2_mdi,
                  sound_card=card, guest_time=calendar, driver_profile=profile, empty_disc=empty_disc) as g:
            if g.home != home:
                raise ValueError("game source changed")
            for name, case, raw, script in group:
                try:
                    source, previous_source = recipe_sources(game, name, case)
                    capture(
                        g,
                        name,
                        raw,
                        script,
                        menu=case.get("menu", "continue"),
                        field=case.get("field", False),
                        sample=case.get("sample"),
                        first_input=case.get("first_input", False),
                        stop=case.get("stop"),
                        palette_cache=case.get("palette_cache", False),
                        source=source,
                        previous_source=previous_source,
                        require=[int(v, 16) for v in case.get("require", [])],
                    )
                except Exception as exc:
                    print("FAILED", game, name, repr(exc), flush=True)
                    failures.append(name)
    if failures:
        raise ValueError(f"unconfirmed routes {failures}")


def main():
    import os

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", choices=("fd2", "fdps"))
    choose = parser.add_mutually_exclusive_group()
    choose.add_argument("--case", action="append", help="route in the selected game")
    choose.add_argument("--extra", action="store_true", help="only run additional coverage scenarios")
    choose.add_argument("--quick", action="store_true", help="rebuild the 43 routes used to test recovery")
    parser.add_argument(
        "--check", action="store_true", help="only validate and construct every selected input"
    )
    parser.add_argument("--fdps", type=Path, default=Path(os.environ.get("FDPS_INSTALL", "/mnt/d/DOS/FDPS")))
    args = parser.parse_args()
    if args.case and not args.game:
        parser.error("--case needs --game")
    os.environ["FDPS_INSTALL"] = str(args.fdps.resolve())
    os.environ["FD_FROM_MEDIA"] = "1"
    for game in [args.game] if args.game else ("fd2", "fdps"):
        home = (ROOT / "original_game" if game == "fd2" else args.fdps).resolve(strict=True)
        selected = args.case
        if args.extra:
            selected = set(extensions(game))
            if not selected:
                continue
        if args.quick:
            selected = comparison_routes(game, json.loads(recipe_path(game).read_bytes())["routes"])
        if selected:
            missing = set(selected) - inputs(game, home)[1].keys()
            if missing:
                parser.error(f"unknown routes {missing}")
        collect(game, home, selected, args.check)


if __name__ == "__main__":
    main()
