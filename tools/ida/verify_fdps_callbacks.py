"""FDPS.EXE 的回合表、事件处理和开局／两种结局的原指令复核。

0x2e0c0 按 MAP 的 16 个槽查 0x601c4。对照 SDL 使用的事件定义，
保留原指令对单位、状态和结果的写入。只记录外部演出和增援组的调用参数。
"""
from hashlib import sha256
from itertools import product
import json
from pathlib import Path
from struct import iter_unpack, pack, unpack_from
import subprocess
import sys

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP

from verify_fdps_stage17_victory import ACTORS, RETURN, ROOT, STACK, STRIDE, decode_save, machine
from fdps.index_inputs import iter_resources
from original_trace import original

TURN, RESULT, STATE, MAP = 0x69ce8, 0x69da0, 0x640d8, 0x400000
TABLE = 0x601c4


def word(cpu, at):
    return int.from_bytes(cpu.mem_read(at, 4), "little")


def put(cpu, at, value):
    cpu.mem_write(at, pack("<I", value))


def play(image, stage, units, entry, argument=0, *, turn=1, metadata=None, prior=0, state=bytes(32),
         funds=0, answers=()):
    cpu = machine(image, units, stage, len(units)//STRIDE)
    put(cpu, TURN, turn)
    put(cpu, RESULT, prior)
    put(cpu, 0x643a4, funds)
    cpu.mem_write(STATE, state)
    if metadata:
        cpu.mem_map(MAP, 0x1000)
        cpu.mem_write(MAP, bytes(metadata))
        put(cpu, 0x6013c, MAP)
    sp = STACK + 0xff00
    put(cpu, sp+4, argument)
    events, calls = [], []
    choices = iter(answers)
    handlers = {word(cpu, TABLE+4*i): i for i in range(50)}

    def observe(c, pc, size, _):
        if pc in handlers:
            events.append(handlers[pc])
            return
        stack = c.reg_read(UC_X86_REG_ESP)
        ret, a, b, d = unpack_from("<4I", c.mem_read(stack, 16))
        value = 0
        if pc == 0x17990:
            value = next(choices)
            calls.append(("answer", value))
        elif pc == 0x24d70:
            calls.append(("refresh", a))
        elif pc == 0x1ff60:
            calls.append(("text", b))
        elif pc == 0x23830:
            assert a == stage and d == 0, (a, b, d)
            calls.append(("group", b))
        elif pc == 0x21650:
            calls.append(("script", bytes(c.mem_read(a, 16)).split(b"\0")[0].decode("ascii").upper()))
        elif pc == 0x2d7c0:
            assert a % 24 == b % 24 == 0
            calls.append(("focus", a // 24, b // 24))
        elif pc == 0x23980:
            calls.append(("sync",))
        elif pc == 0x39e70:
            calls.append(("revive",))
        elif pc == 0x1ba40:
            calls.append(("ending",))
        elif pc == 0x3d370:
            calls.append(("delay", a))
        c.reg_write(UC_X86_REG_EAX, value & 0xffffffff)
        c.reg_write(UC_X86_REG_ESP, stack+4)
        c.reg_write(UC_X86_REG_EIP, ret)

    for pc in (*handlers, 0x1ff60, 0x23830, 0x21650, 0x2d7c0, 0x2beb0, 0x23980, 0x39e70, 0x1ba40, 0x3d370,
               0x205b0, 0x20820, 0x17990, 0x24d70, 0x1d6c0):
        cpu.hook_add(UC_HOOK_CODE, observe, begin=pc, end=pc)
    try:
        cpu.emu_start(entry, RETURN, count=250000)
    except Exception as error:
        raise ValueError((stage, turn, events, hex(cpu.reg_read(UC_X86_REG_EIP)), calls)) from error
    assert cpu.reg_read(UC_X86_REG_EIP) == RETURN and cpu.reg_read(UC_X86_REG_ESP) == sp + 4
    assert next(choices, None) is None
    return cpu, events, calls


def actors():
    # 每个槽保留不同坐标和策略高位，便于查错槽和写越界。
    units = bytearray(96 * STRIDE)
    for i in range(96):
        at = i*STRIDE
        units[at:at+2] = bytes((i % 13, i // 13))
        units[at+6] = 2
        units[at+52] = 0xaf
        units[at+10:at+26] = bytes((128, 255))*8
    return units


def strategy(units, first, end, mode=0):
    for i in range(first, end):
        at = STRIDE*i + 52
        units[at] = (units[at] & 0xf0) | mode


def turn_contract(tables, flows, stage, turn, side, code, units):
    def matches(table):
        return [row for row in tables[table]
                if (row["stage"], row["turn"], row["side"], row["event"]) == (stage, turn, side, code)]

    calls = []
    result = 0
    for row in matches("sequences"):
        if row["dialogue_before"]:
            calls.append(("text", row["dialogue_before"]))
        if row["group"]:
            calls.append(("group", row["group"]))
        for after in matches("followups"):
            for prefix in ("", "next_"):
                if after[prefix+"focus_frames"]:
                    at = after[prefix+"focus_slot"]*STRIDE
                    calls.append(("focus", *units[at:at+2]))
            strategy(units, after["release_first"], after["release_end"])
            strategy(units, after["release_second_first"], after["release_second_end"])
        if row["dialogue_after"]:
            calls.append(("text", row["dialogue_after"]))
        result = row["result"]
    for row in matches("steps"):
        if row["group"]:
            calls.append(("group", row["group"]))
        if row["focus_frames"]:
            calls.append(("focus", row["focus_x"], row["focus_y"]))
        if row["dialogue"]:
            calls.append(("text", row["dialogue"]))
        strategy(units, row["strategy_first"], row["strategy_end"], row["strategy_mode"])
    for row in matches("scripts"):
        calls.append(("script", f"ICON7-{row['script']}.DAT"))
        index = row["strategy_actor"]
        if index != 255:
            strategy(units, index, index+1, row["strategy_mode"])
    flow = flows.get(f"turn.{code}")
    if flow:
        nodes = {node["id"]: node for node in flow["nodes"]}
        key = flow["entry"]
        for _ in nodes:
            node = nodes[key]
            op, args, edge = node["op"], node["args"], "next"
            if op == "end":
                break
            if op == "turn_is":
                edge = "yes" if turn == args[0] else "no"
            elif op == "release":
                strategy(units, *args)
            elif op == "spawn_by_turn":
                calls.append(("group", (turn-args[0])//args[1]))
            elif op == "focus":
                calls.append(("focus", *args[:2]))
            else:
                raise ValueError(op)
            key = node["on"][edge]
        else:
            raise ValueError("turn event did not terminate")
    return calls, result


def turns(image, maps, tables, flows):
    rows = []
    for stage in range(30):
        data = maps[f"FIELD.VFS/MAP{stage:02}.DAT"]
        slots = [(t, e, s) for t, e, s in iter_unpack("BBB", data[3:51]) if t != 255]
        for turn, side in sorted({(t, s) for t, _, s in slots} | {(0, 0)}):
            expected = actors()
            cpu, events, calls = play(image, stage, expected, 0x2e0c0, side, turn=turn, metadata=data)
            wanted = [e for t, e, s in slots if (t, s) == (turn, side)]
            assert events == wanted, (stage, turn, events, wanted)
            steps, result = [], 0
            for code in wanted:
                commands, result = turn_contract(tables, flows, stage, turn, side, code, expected)
                steps.extend(commands)
            assert calls == steps, (stage, turn, calls, steps)
            assert word(cpu, RESULT) == result and cpu.mem_read(STATE, 32) == bytes(32), (stage, turn, result)
            assert cpu.mem_read(ACTORS, len(expected)) == expected, (stage, turn, "strategy")
            rows.append(dict(stage=stage, turn=turn, side=side, events=events, calls=calls))
    assert sum(len(r["events"]) for r in rows) == 78
    return rows


def arrivals(image, tables):
    """逐个分派，比较刷新、增援和对白的顺序，以及返回时的完整单位区和地图标志。"""
    rows = []

    def check(row, units, expected, calls, flags, *, actor=0, answers=(), funds=0, change=0, prior=None):
        stage, event = row["stage"], row["event"]
        state = bytearray(32) if prior is None else prior
        final = state.copy()
        for index, value in flags.items():
            final[index] = value
        pc = unpack_from("<I", image, TABLE+4*event)[0]
        cpu, events, actual = play(image, stage, units, pc, actor, funds=funds, answers=answers, state=bytes(state))
        assert events == [event] and actual == calls, (stage, event, actual, calls)
        assert word(cpu, 0x643a4) == funds+change and cpu.mem_read(STATE, 32) == final, (event, flags)
        assert cpu.mem_read(ACTORS, len(units)) == expected, (stage, event, "actor changes")
        rows.append(dict(stage=stage, event=event, actor=actor, side=units[STRIDE*actor+6],
                         calls=actual, funds=funds, flags=flags))

    for row in tables["arrivals"] + tables["arrival_strategies"] + tables["arrival_scripts"]:
        for side in range(3):
            units = actors()
            units[6] = side
            expected, calls, flags = units.copy(), [], {}
            if row.get("mover_side", 255) in (255, side) and row.get("mover_sides", 7) & (1 << side):
                if row["state_byte"] != 255:
                    flags[row["state_byte"]] = 1
                if "group_before" in row:
                    if row["group_before"]:
                        calls.append(("group", row["group_before"]))
                    if row["focus_frames"]:
                        for prefix in ("", "next_"):
                            calls.append(("focus", row[prefix+"focus_x"], row[prefix+"focus_y"]))
                    if row["dialogue"]:
                        calls.append(("text", row["dialogue"]))
                    if row["group_after"]:
                        calls.append(("group", row["group_after"]))
                    strategy(expected, row["release_first"], row["release_end"])
                elif "script" in row:
                    calls.append(("script", "ICON7-3.DAT"))
                    strategy(expected, row["strategy_first"], row["strategy_end"], row["strategy_mode"])
                    slot = row["goal_actor"]
                    strategy(expected, slot, slot+1)
                    expected[slot*STRIDE+53:slot*STRIDE+55] = bytes((row["goal_x"], row["goal_y"]))
                else:
                    for prefix in ("", "second_"):
                        strategy(expected, row[prefix+"first"], row[prefix+"end"], row[prefix+"mode"])
            check(row, units, expected, calls, flags)
        if row["state_byte"] != 255:
            prior = bytearray(32)
            prior[row["state_byte"]] = 1
            check(row, units, units, [], {}, prior=prior)

    # 第 7 关每次撤离先递增计数，最后一人按已救人数发放奖励。
    departure, = tables["arrival_departures"]
    for actor, n in product((15, 18), range(1, 5)):
        units, prior = actors(), bytearray(32)
        prior[17] = n-1
        for i in range(15, 19):
            units[i*STRIDE+5] = int(i != actor)
        expected = units.copy()
        expected[actor*STRIDE+5] = 1
        calls = [("text", 28+actor-15)]
        if n > 1:
            calls.append(("text", 32 if actor < 17 else 33))
            expected[19*STRIDE+10:19*STRIDE+12] = bytes([0, (200, 218, 221)[n-2]])
        check(departure, units, expected, calls, {17: n}, actor=actor, prior=prior)

    for row in tables["landing_events"]:
        event = row["event"]
        choices = [(None, ())]
        if event == 22:
            choices += [(88, (0,)), (88, (1,)), (89, (-1,)), (89, (0, 0)), (89, (0, 1))]
        if event == 39:
            choices = [(None, (answer,)) for answer in (0, 1, -1)]
        for item, answers in choices:
            units = actors()
            units[8] = row["character"]
            if item is None and row["required_item"] != 255:
                item = row["required_item"]
            if item is not None:
                units[10:12] = bytes([0, item])
            expected, calls, flags, change = units.copy(), [], {}, 0
            pc, replies = row["first"], iter(answers)
            for _ in range(row["end"]-row["first"]):
                if pc == row["end"]:
                    break
                step = tables["landing_steps"][pc]
                pc += 1
                op = step["op"]
                if op == "spawn":
                    calls.append(("group", step["group"]))
                elif op == "focus":
                    calls.append(("focus", step["x"], step["y"]))
                elif op in ("dialogue", "choice"):
                    calls.append(("text", step["fragment"]))
                    if op == "choice":
                        answer = next(replies)
                        calls.append(("answer", answer))
                        if answer:
                            pc = step["refused_step"]
                elif op == "latch":
                    flags[step["state_byte"]] = 1
                elif op == "strategy":
                    strategy(expected, step["first"], step["end"] or 96, step["mode"])
                elif op == "show_last_actor":
                    expected[95*STRIDE+5] = step["flags"]
                elif op == "check_item":
                    if step["item"] != item:
                        pc = step["missing_step"]
                elif op == "jump":
                    pc = step["step"]
                elif op == "funds":
                    change += step["amount"] * (-1 if step["debit"] else 1)
                elif op == "grant":
                    expected[10:12] = bytes([0, step["item"]])
                elif op == "remove":
                    expected[10:12] = bytes([128, 255])
                elif op == "exchange":
                    expected[10:12] = bytes([0, step["grant_item"]])
                    calls.append(("refresh", 0))
                elif op == "refresh_stats":
                    calls.append(("refresh", 0))
                else:
                    raise ValueError(op)
            assert pc == row["end"]
            check(row, units, expected, calls, flags, answers=answers, funds=30000, change=change)
    assert len({row["event"] for row in rows}) == 19
    return rows


def isolated_defeat(image):
    # sub_36CD0 @0x36cd0 在表中占槽 2。30 关的已确认触发源没有使用它。
    # 单独检验以往胜负值的覆盖顺序，不把强制入口计作地图触发或 SDL 验收。
    entry = unpack_from("<I", image, TABLE + 2*4)[0]
    assert entry == 0x36cd0
    units = actors()
    for prior in (0, 1, 2):
        cpu, events, calls = play(image, 2, units, entry, prior=prior)
        assert events == [2] and not calls and word(cpu, RESULT) == 1
        assert cpu.mem_read(ACTORS, len(units)) == units
    return dict(event=2, entry=entry, results=[1, 1, 1], map_trigger=False)


def outcomes(image, reference, probe, generated=None):
    results = []
    for stage, name, last, digest in (
        (0, "first-victory-and-transition/dos/FDE.SAV", 3, "964eebe97bbd94930d8e001f8dae1d07fffd90a476053521d2b2800fa53d8e79"),
        (26, "stage26-good/fixture.sav", 12, "6c5605c699170850250f69efbf70c26f79f5fb11cb870eb9513dbecce549f736"),
        (26, "stage26-bad-ending/fixture.sav", 12, "3e7f7e6fecf881f1e912d4643abd9789f9cc1670b9676545bf8f4bae97b78b52"),
        (29, "final-field/fixture.sav", 18, "8ba521828af036db9870d9f7150eb4a1edeec22de5d87d17a0019c77c01baf62"),
    ):
        if generated is not None:
            name, digest = generated[stage, "bad-ending" in name]
        path = reference / name
        assert sha256(path.read_bytes()).hexdigest() == digest
        saved = decode_save(path)
        assert saved[0x30c5] == stage
        units = saved[0x12a3:0x12a3+saved[0x30c4]*STRIDE]
        gate = unpack_from("<I", image, 0x6028c+stage*4)[0]
        victory = unpack_from("<I", image, 0x60304+stage*4)[0]
        sdl = iter(subprocess.check_output([probe, path], timeout=20).decode("ascii").splitlines())
        for leader, boss, ally, prior in product(range(2), range(2), range(2 if not stage else 1), range(3)):
            field = bytearray(units)
            field[5] |= leader
            field[last*STRIDE+5] |= boss
            field[2*STRIDE+5] |= ally
            cpu, _, calls = play(image, stage, field, gate, prior=prior)
            expected = prior
            if stage == 0:
                if not prior:
                    expected = 1 if leader else 2 if boss else 0
                if ally:
                    expected = 1
            elif stage == 26:
                expected = 1 if leader else 2 if boss else prior
            elif leader:
                expected = 1
            assert calls == ([("text", 15)] if ally else [])
            assert word(cpu, RESULT) == expected and cpu.mem_read(ACTORS, len(field)) == field, (stage, leader, boss, ally, prior)
            # 第 29 关从倒地事件继承结果，其他两关用未决状态进入。其余前置值只查原指令。
            if prior == (2 if stage == 29 and boss else 0):
                row = next(sdl)
                assert row == f"{leader} {boss} {ally} {expected} {15 if ally else 0}", (stage, row)
        assert next(sdl, None) is None
        field = bytearray(units)
        field[last*STRIDE+5] = 1
        field[last*STRIDE+64:last*STRIDE+66] = bytes(2)
        cpu, _, calls = play(image, stage, field, victory, prior=2)
        if stage:
            for at in range(0, len(field), STRIDE):
                if not field[at+6]:
                    field[at+64:at+66] = bytes(2)
        if stage == 0:
            field[26] |= 1
            steps = [("sync",), ("script", "WIN00.DAT"), ("revive",)]
        elif stage == 29:
            steps = [("sync",), ("script", "WIN29.DAT"), ("ending",), ("delay", 30000), ("script", "GOODEND.DAT")]
        elif "bad-ending" in name:
            steps = [("script", "WIN26.DAT"), ("ending",)]
        else:
            for actor, item in ((0, 179), (3, 220)):
                bag = actor*STRIDE+10
                slot = next(i for i in range(bag, bag+16, 2) if not field[i] & 128 and field[i+1] == item)
                field[slot:bag+14] = field[slot+2:bag+16]
                field[bag+14] = 128
            steps = [("script", "WINGA26.DAT"), ("revive",)]
        assert calls == steps, (name, calls, steps)
        assert cpu.mem_read(ACTORS, len(field)) == field, (name, "victory actors")
        if ("ending",) in steps:
            assert cpu.mem_read(0x643eb, 1) == b"\x01"
        else:
            assert word(cpu, 0x69cf4) == stage+1
        results.append(dict(stage=stage, fixture=name, sha256=digest, gate=gate, victory=victory, calls=calls))
    return results


def verify(install, reference, probe, *, generated=None):
    image, _ = original("fdps", install/"FDPS.EXE")
    identity = json.loads((ROOT/"docs/fdps/reference-identity.json").read_bytes())["installation"]
    field = install/"FIELD.VFS"
    assert sha256(field.read_bytes()).hexdigest() == identity[field.name]["sha256"]
    maps = dict(iter_resources(field, ".DAT"))
    base = ROOT / "data/static/fdps"
    tables = json.loads((base/"tables/fdps_turn_events.json").read_bytes())
    flows = json.loads((base/"flows/field_turn.json").read_bytes())["flows"]
    timed = turns(image, maps, tables, {flow["id"]: flow for flow in flows})
    landing = arrivals(image, tables)
    fallen = set()
    for stage in range(30):
        data = maps[f"FIELD.VFS/MAP{stage:02}.DAT"]
        assert len(data) == 131 + 26*data[2]
        for index in range(data[2]):
            kind, value = unpack_from("<BH", data, 131 + 26*index + 22)
            if kind == 2:
                fallen.add((stage, value))
    campaign = json.loads((base/"flows/campaign.json").read_bytes())["flows"]
    assert {f"fallen.{s}.{e}" for s, e in fallen} == {f["id"] for f in campaign if f["id"].startswith("fallen.")}
    bound = {e for row in timed for e in row["events"]} | {r["event"] for r in landing} | {e for _, e in fallen}
    assert bound == set(range(50)) - {2}
    print(json.dumps(dict(turns=timed, arrivals=landing, fallen=sorted(fallen),
                          outcomes=outcomes(image, reference, probe, generated), isolated=isolated_defeat(image))))


if __name__ == "__main__":
    verify(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
