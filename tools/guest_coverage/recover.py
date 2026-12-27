"""从原版介质和声明式测试条件重建输入。不会读取历史录制、存档副本或上次统计。"""

import argparse
from collections import defaultdict
from functools import lru_cache
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import pack_into

if __package__:
    from .templates import ROOT, fd2_units, fdps_units, validate
else:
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
            if not 0 < action[1] <= 120000 or not 0 < action[2] <= 120000:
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
            and key not in "d down e enter esc f1 f2 home l left r right s space t tab u up x z a".split()
        ):
            raise ValueError(token)
        result.extend([action] * n)
    return result


def roster(data, start, ids, actors, limit):
    if not 1 <= len(ids) <= limit:
        raise ValueError(f"invalid roster count {len(ids)}")
    for i, name in enumerate(ids):
        at = start + i * STRIDE
        data[at : at + STRIDE] = actors[name]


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
    for i, offset, value in scenario.get("templates", []):
        if not 0 <= i < meta[2] or not 0 <= offset < 26:
            raise ValueError("invalid map template")
        data[0x83 + 26 * i + offset] = value
    for i, value in scenario.get("flags", {}).items():
        if not 0 <= int(i) < 32:
            raise ValueError("invalid terrain flag")
        data[0x30A3 + int(i)] = value
    army = formations[scenario["formation"]]
    party = parties[scenario["party"]]
    roster(data, UNITS, army, actors, 96)
    roster(data, 0x8A3, party, actors, 32)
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
        if slot == 2:
            pack_into("<I", data, start + 0x9EC, int(scenario.get("claimed", False)))
        pack_into(
            "<BBI4B", data, start + ROSTER_SIZE, stage, len(party), scenario["gold"], *scenario["options"]
        )
    pack_into("<I", data, FILE_SIZE - 4, sum(data[:-4]))
    return crypt(data)


def recipe_path(game):
    if game not in ("fd2", "fdps"):
        raise ValueError(game)
    return Path(__file__).with_name("scenarios") / (game + ".json")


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
    return resources, spec["routes"]


def rebuild(game, home, name):
    resources, routes = inputs(game, home)
    return save_bytes(resources, routes[name])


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
        if not re.fullmatch(r"[a-z0-9_-]+", name):
            raise ValueError(name)
        raw = save_bytes(resources, case)
        script = route(case["keys"])
        if not script:
            raise ValueError(name)
        groups[case.get("disc", 1), case["cycles"], case.get("bonus", False)].append(
            (name, case, raw, script)
        )
    if not groups:
        raise ValueError("no matching routes")
    print(game, sum(map(len, groups.values())), "constructed routes", flush=True)
    if verify_only:
        return
    from guest import Game
    from run import capture

    failures = []
    for (disc, cycles, bonus), group in groups.items():
        with Game(game, disc, cycles, bonus_date=bonus) as g:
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
        selected = comparison_routes(game, inputs(game, home)[1]) if args.quick else args.case
        if selected:
            missing = set(selected) - inputs(game, home)[1].keys()
            if missing:
                parser.error(f"unknown routes {missing}")
        collect(game, home, selected, args.check)


if __name__ == "__main__":
    main()
