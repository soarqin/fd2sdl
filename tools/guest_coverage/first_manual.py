"""从空档打完首战。按原程序的交回控制点推进，保持同一个 DOS 进程。"""

from hashlib import sha256

from guest_coverage.recover import pulses, route
from guest_coverage.report import check


def inputs(script):
    for token in route(script):
        for key, duration in pulses(token):
            yield key, duration, ()


def fdps_battle():
    # 解毒后退至 (15, 18)。sub_2BAE0 的下一轮读键或主循环接收战果。
    yield from inputs("1350 e/75/940 l/75/910 u/75/900*2 e/75/2150 r/75/1240 e/75/1520 e/75/1420 "
                      "d/75/1120*2 e/75/1420 l/75/1050 e/75/36500")
    yield from inputs("e/75/950 d/75/900*4 e/75/2600 d/75/870 e/75/40000")
    for _ in range(50):
        yield from inputs("e/75/980 e/75/1240 d/75/850 e/75/530")
        trigger = yield "none", 48000, (0x2bb3d, 0x29370)
        if trigger == 0x29370:
            return
        check(trigger == 0x2bb3d, "missing next FDPS turn")
        yield from inputs("1540")
    raise ValueError("first battle did not end")


def fd2_battle():
    # 前三回合向右、右、上各走四格。其他单位反击，同盟接手余下战斗。
    for turn in range(1, 31):
        if turn <= 3:
            direction = "r" if turn < 3 else "u"
            yield from inputs(f"e/75/1160 {direction}/75/610*4 e/75/2600 d/75/570 e/75/1300")
        yield from inputs("r/75/720 e/75/1200 d/75/650 e/75/1450 e/75/780")
        # 伤亡、升级和掉落会改变对白数量。只在 sub_16C57 的实际等键点确认。
        for _ in range(96):
            trigger = yield "none", 90000, (0x16cf3, 0x117e7, 0x11ab3, 0x26441, 0x22e5c)
            if trigger == 0x16cf3:
                yield from inputs("e/80/300")
            elif trigger == 0x26441:
                yield from inputs("1200")
                return
            elif trigger in (0x117e7, 0x11ab3):
                yield from inputs("1200")
                yield None, turn, ()
                break
            else:
                raise ValueError("FD2 first battle lost or not at a prompt")
        else:
            raise ValueError("too many prompts")
    raise ValueError("FD2 first battle did not end")


def play(game):
    if game == "fd2":
        yield from fd2_battle()
        return
    check(game == "fdps", "wrong manual start")
    yield from fdps_battle()
    # 胜利演出会吞掉一部分确认键。进入村庄后停止投键，等镜头稳定。
    for _ in range(550):
        for key, duration in (("enter", 80), ("none", 920)):
            if (yield key, duration, (0x3131b,)):
                yield "none", 8500, ()
                return
    raise ValueError("missing first village")


def drive(game, step, checkpoint):
    script = play(game)
    response = None
    while True:
        try:
            key, duration, watch = script.send(response)
        except StopIteration:
            return
        if key is None:
            checkpoint(duration)
            response = None
            continue
        response = step(key, duration, watch)
        check(not response or response in watch, "wrong battle checkpoint")


def capture(s, result, path):
    from run import state, checkpoint

    g = s.game
    history = result["campaign"] = []

    def sample(turn=None):
        v = state(s)
        check(v[0] == 0 and 0 < v[2] <= 96, "missing battle units")
        history.append(dict(ms=s.age, state=v, actors=s.linear(v[5], v[2] * 80).hex()))
        if turn:
            check(v[1] == turn + 1, f"interrupted after turn {turn} with {v[:5]}")

    def step(key, duration, watch):
        s.watch(watch)
        pc = s.step(duration, key)
        check(not (g.directory / g.save).exists(), "file created before reaching town")
        if pc in (0x2bb3d, 0x29370):
            sample()
        return pc

    sample()
    drive(g.name, step, sample)
    s.watch([])
    result["frames"].append(checkpoint(s, path, "village"))

    def read(pc):
        return int.from_bytes(s.memory(pc, 4), "little")

    if g.name == "fd2":
        from run import sample_state
        party = sample_state(s, "town")
        check(party["stage"] == 1 and 0 < party["count"] <= 32, "wrong FD2 town")
        party["roster"] = s.linear(read(0x53bf7), 2560).hex()
        result["party"] = party
        return
    count = read(0x64114)
    check(0 < count <= 32 and read(0x69cf4) == 1, "wrong first village")
    result["party"] = dict(stage=1, count=count, gold=read(0x643a4), flag=read(0x64110),
                           options=[s.memory(pc, 1)[0] for pc in (0x60158, 0x60010, 0x60008, 0x69d70)],
                           roster=s.linear(read(0x64108), 2560).hex())


def verify(record):
    cfg = record["scenario"]
    field, village = record["frames"][1:3]
    check(village["name"] == "village" and village["state"][0] == 1, "wrong village handoff")
    actions = iter(a for a in record["actions"] if field["ms"] <= a[0] < village["ms"])
    times = [field["ms"]]
    latest = field["ms"]

    def replay(key, duration, watch):
        nonlocal latest
        action = next(actions, None)
        check(action and action[1:3] == [key, duration], "wrong campaign input")
        latest = action[3]
        if action[4] in (0x2bb3d, 0x29370):
            times.append(action[3])
        return action[4]

    drive(cfg["game"], replay, lambda _: times.append(latest))
    rows = record["campaign"]
    check(not list(actions) and latest == village["ms"] and times == [q["ms"] for q in rows]
          and rows[0]["state"] == field["state"]
          and sha256(bytes.fromhex(rows[0]["actors"])).hexdigest() == record["first_field"]["actor_sha256"],
          "wrong campaign chronology")
    if cfg["game"] == "fd2":
        check(len(rows) >= 3 and village["state"][1] == len(rows)
              and [q["state"][1] for q in rows] == list(range(1, len(rows) + 1)) and
              all(q["state"][0] == 0 and len(bytes.fromhex(q["actors"])) == q["state"][2] * 80 for q in rows)
              and not any(q["state"][6] for q in rows) and village["state"][6] == 2, "wrong FD2 turn progression")
    else:
        # 前两回合按固定脚本解毒和撤退。从第 3 回合开始观察待机后的读键和胜利返回。
        expected = [1, *range(4, len(rows) + 2), len(rows) + 1]
        check(len(rows) > 2 and all(q["state"][:3] == [0, turn, 23] and len(bytes.fromhex(q["actors"])) == 23 * 80
                                    for turn, q in zip(expected, rows, strict=True))
              and rows[-1]["state"][6] == 2 and all(not q["state"][6] for q in rows[:-1]), "wrong first victory")
    party = record["party"]
    check(party["stage"] == 1 and 0 < party["count"] <= 32 and len(bytes.fromhex(party["roster"])) == 2560
          and len(party["options"]) == 4 and set(party["options"]) <= {0, 1}, "wrong party snapshot")
    return village["ms"]
