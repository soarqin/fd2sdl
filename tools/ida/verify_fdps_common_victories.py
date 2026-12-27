"""对照原版关卡存档，执行共用胜负检查并核对胜利入口的调用顺序。"""
import argparse
from hashlib import sha256
from itertools import product
import json
from pathlib import Path, PureWindowsPath
import re
import struct
import subprocess

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EBP, UC_X86_REG_EIP, UC_X86_REG_ESP

from verify_fdps_stage17_victory import ACTORS, RETURN, ROOT, STACK, STRIDE, machine, run_to, write_test_save
from fd2_save_checks import decode_save
from fdps.check_le import read_model, relocate
from fdps.index_inputs import iter_resources


CASES = {
    1: ("stage-two-event/fixture.sav", "3243394ff6131704344b5d48b869b1723417eb56a6b0bf2c0fbdb3912cde3d6c"),
    6: ("turn-event-9/dos/FDE.SAV", "7220b9d6115a96429219dbc3986794e300a75b2b351da9bc93ec6201549faad9"),
    13: ("turn-event-19/opening.sav", "4133a3fc6e7c2089e05c99a847a66f536afa17fed39e9072c9760c410489fe4b"),
    15: ("turn-event-23/dos/FDE.SAV", "3ae743e5f8d9e0c758e637cb1a6df45e87f111f4ee9d0c0e1b1b0710db31bf99"),
    20: ("stage-20-opening/seed.sav", "a31a195686af93a9935561a456feb3402e42c15f7a5aa1282d704a034440c79f"),
    27: ("event44-ready/fixture.sav", "f2ddb04a4b12420509bd69b60ddf23f4fa1fc3de9f07c07c462e58fd72bc68de"),
    28: ("stage-28-opening/opening.sav", "c93f0ce66eda8975a6dbaac9beb2a27c6d4885e4ffd678ddd2e910ea6c4671a8"),
}

# 原档回合、活动数、主角位置、保存光标和最后一敌。保留原队伍、投入战斗的队员及其装备。
LAST_STRIKES = {
    1: (10, 29, (14, 26), (15, 26), 2),
    2: (1, 5, (25, 16), (26, 16), 4),
    3: (1, 26, (5, 14), (6, 14), 18),
    4: (1, 35, (6, 19), (7, 19), 16),
    5: (1, 29, (4, 9), (5, 9), 10),
    6: (2, 9, (11, 17), (12, 17), 4),
    8: (1, 32, (3, 18), (4, 18), 8),
    10: (1, 26, (10, 13), (11, 13), 12),
    11: (1, 10, (7, 9), (8, 9), 9),
    12: (1, 46, (4, 19), (5, 19), 13),
    13: (1, 29, (7, 9), (8, 9), 9),
    14: (1, 53, (3, 21), (4, 21), 10),
    15: (5, 35, (21, 33), (21, 32), 10),
    16: (1, 33, (0, 3), (3, 7), 10),
    18: (1, 54, (11, 6), (10, 6), 10),
    19: (1, 65, (5, 4), (6, 4), 11),
    20: (1, 49, (16, 20), (17, 20), 11),
    21: (1, 12, (23, 23), (7, 19), 11),
    22: (1, 43, (30, 23), (11, 14), 32),
    23: (1, 21, (29, 14), (30, 14), 11),
    24: (1, 53, (4, 2), (5, 2), 12),
    25: (1, 80, (6, 32), (5, 32), 12),
    27: (3, 52, (12, 18), (10, 18), 12),
    28: (1, 92, (5, 19), (6, 19), 12),
}


def word(cpu, address):
    return struct.unpack("<I", cpu.mem_read(address, 4))[0]


def read_sha256sums(directory):
    return {name: digest for digest, name in
            (line.split("  ", 1) for line in (directory / "SHA256SUMS").read_text(encoding="ascii").splitlines())}


def check_stage14_rays(image, install, reference, sdl_run=None):
    directory = reference / "stage13-handoff"
    sums = read_sha256sums(directory)
    receipt = (directory / "report.json").read_bytes()
    assert sha256(receipt).hexdigest() == sums["report.json"]
    report = json.loads(receipt)
    assert report["passed"] and report["case"] == "stage13-handoff"
    assert report["fixture"]["sha256"] == "c8c0920e862d167bfe088d7253ddcecd1525373fce7c8878c9f48cb063bb9205"
    raw_map = dict(iter_resources(install / "FIELD1.VFS", ".MPL"))["FIELD1.VFS/M140.MPL"]
    assert struct.unpack_from("<HH", raw_map, 7) == (29, 25)
    item = dict(iter_resources(install / "MISC.VFS", ".DAT"))["MISC.VFS/ITEM.DAT"][99 * 23:100 * 23]
    power, distance = struct.unpack_from("<h", item, 14)[0], item[16] - 16
    assert item[13] == 30 and power == 9999 and distance == 14
    enemy_targets = {(0, -1): [21, 20], (-1, 0): [], (1, 0): [45, 41, 38, 39], (0, 1): [51]}
    for phase in ("before", "after"):
        record = report["script_turn"][phase]
        actors = (directory / record["capture"]).read_bytes()
        assert len(actors) == 52 * STRIDE and sha256(actors).hexdigest() == record["sha256"] == sums[record["capture"]]
        assert actors[35 * STRIDE:35 * STRIDE + 2] == bytes((16, 10))
        cpu = machine(image, actors, 14, 52)
        result, map_data, top = STACK + 0x800, STACK + 0x2000, STACK + 0xff00
        cpu.mem_write(0x60144, struct.pack("<I", map_data))
        cpu.mem_write(map_data, bytes(raw_map[7:11]))
        for (dx, dy), enemies in enemy_targets.items():
            for side in (0, 1):
                for reach in (12, distance):
                    cpu.mem_write(top, struct.pack("<8I", RETURN, 16 + dx, 10 + dy, result, 16, 10, reach, side))
                    cpu.reg_write(UC_X86_REG_ESP, top)
                    run_to(cpu, 0x13670, RETURN)
                    expected = enemies if side else ([9] if dx == -1 and reach >= 13 and phase == "before" else [])
                    count = cpu.reg_read(UC_X86_REG_EAX)
                    assert count == len(expected) and list(cpu.mem_read(result, count)) == expected
        assert bytes(cpu.mem_read(ACTORS, len(actors))) == actors
        if phase == "before":
            cpu.mem_write(top, struct.pack("<3I", RETURN, 9, power))
            hp_at = 9 * STRIDE + 64
            assert actors[hp_at:hp_at + 2] == b"\xff\x00"
            amounts = {}
            for _ in range(4096):
                # 每次恢复原目标的 255 HP，保留原版 rand 的连续状态直到覆盖全部 100 种余数。
                cpu.mem_write(ACTORS + hp_at, actors[hp_at:hp_at + 2])
                cpu.reg_write(UC_X86_REG_ESP, top)
                run_to(cpu, 0x28460, RETURN)
                roll = ((word(cpu, 0x6039c) >> 16) & 0x7fff) % 100
                damage = cpu.reg_read(UC_X86_REG_EAX)
                assert damage == 9 * power // 10 + power * roll // 1000
                assert bytes(cpu.mem_read(ACTORS + hp_at, 2)) == b"\0\0"
                amounts[roll] = damage
                if len(amounts) == 100:
                    break
            assert len(amounts) == 100
            if sdl_run:
                window = json.loads((sdl_run / "report.json").read_bytes())
                assert window["passed"] and Path(window["chapter_reference"]).samefile(directory)
                shot = window["scripted_ray"]
                logged = re.findall(r"FDPS scripted item 99 actor=35 target=9 damage=(\d+) HP=255->0 RNG=0x([\da-fA-F]{8})",
                                    (sdl_run / "game.log").read_text(encoding="utf-8"))
                assert logged == [(str(shot["damage"]["value"]), shot["seed"])] and shot["damage"]["samples"]
                cpu.mem_write(0x6039c, struct.pack("<I", int(shot["seed"], 16)))
                cpu.mem_write(ACTORS + hp_at, actors[hp_at:hp_at + 2])
                cpu.reg_write(UC_X86_REG_ESP, top)
                run_to(cpu, 0x28460, RETURN)
                assert cpu.reg_read(UC_X86_REG_EAX) == shot["damage"]["value"] and cpu.mem_read(ACTORS + hp_at, 2) == bytes(2)
                print(f"stage 14: SDL seed 0x{shot['seed']}, original damage {shot['damage']['value']}, HP 255 -> 0")
            # 随后的剧本把九名队员各上移一格。其余差异只应是进攻者转向并行动、目标倒地。
            expected_after = bytearray(actors)
            for slot in range(9):
                expected_after[slot * STRIDE + 1] -= 1
            expected_after[9 * STRIDE + 3] = 0
            expected_after[9 * STRIDE + 5] |= 1
            struct.pack_into("<H", expected_after, 9 * STRIDE + 64, 0)
            expected_after[35 * STRIDE + 3] = 1
            expected_after[35 * STRIDE + 5] |= 0x80
        else:
            assert actors == expected_after
    print(f"stage 14: 32 original directional target lists, 14-cell item 99 shot and target HP match; "
          f"100 damage rolls, {min(amounts.values())}-{max(amounts.values())} displayed damage")


def prepare_stage14_duel(image, plain, output):
    # MAP14 的单位 35 自带倒地事件 21。仅挪到主角上方并留 1 HP，使本档仍需玩家选人、攻击和答复。
    assert plain[0x30c3:0x30c6] == bytes((1, 53, 14)) and plain[0x30a3 + 16] == 0
    fixture = bytearray(plain)
    units = memoryview(fixture)[0x12a3:0x30a3]
    boss = units[35 * STRIDE:36 * STRIDE]
    assert tuple(units[:2]) == (3, 21) and tuple(boss[:2]) == (16, 10)
    assert (boss[5], boss[6], boss[8]) == (0, 0, 128) and boss[0x31:0x34] == bytes((2, 21, 0))
    assert all(units[i * STRIDE + 5] & 1 or tuple(units[i * STRIDE:i * STRIDE + 2]) != (3, 20) for i in range(53))
    boss[:2] = bytes((3, 20))
    struct.pack_into("<H", boss, 64, 1)
    field = bytearray(units)
    struct.pack_into("<H", field, 35 * STRIDE + 64, 0)
    cpu = machine(image, field, 14, 53)
    stack = cpu.reg_read(UC_X86_REG_ESP)
    events = STACK + 0x1000
    cpu.mem_write(stack + 4, struct.pack("<I", events))
    run_to(cpu, 0x26180, RETURN)
    assert cpu.reg_read(UC_X86_REG_EAX) == 1 and cpu.mem_read(events, 3) == boss[0x31:0x34]
    cpu.reg_write(UC_X86_REG_ESP, stack)
    cpu.mem_write(stack, struct.pack("<4I", RETURN, 0, 1, events))
    run_to(cpu, 0x1d990, 0x37b70)
    assert struct.unpack_from("<I", image, 0x601c4 + 21 * 4)[0] == 0x37b70

    checks = 0
    for turn, gone in product((1, 25, 26), (False, True)):
        invited = turn <= 25 and not gone
        for answer in ((0, 1, -1) if invited else (None,)):
            actors = bytearray(field)
            actors[35 * STRIDE + 5] = 1
            actors[4 * STRIDE + 5] = int(gone)
            cpu = machine(image, actors, 14, 53)
            cpu.mem_write(0x69ce8, struct.pack("<I", turn))
            map_state = bytearray(plain[0x30a3:0x30c3])
            cpu.mem_write(0x640d8, bytes(map_state))
            expected = bytearray(actors)
            for slot in range(53):
                if actors[slot * STRIDE + 6] == 0:
                    struct.pack_into("<H", expected, slot * STRIDE + 64, 0)
            calls = []

            def visit(cpu, address, size, user):
                if address not in (0x1d6c0, 0x23830, 0x1ff60, 0x205b0, 0x17990, 0x20820):
                    return
                sp = cpu.reg_read(UC_X86_REG_ESP)
                if address == 0x1d6c0:
                    assert cpu.mem_read(ACTORS, len(expected)) == expected
                    calls.append("redraw")
                elif address == 0x23830:
                    assert struct.unpack("<3I", cpu.mem_read(sp + 4, 12)) == (14, 2, 0)
                    calls.append("group-2")
                elif address == 0x1ff60:
                    fragment = word(cpu, sp + 8)
                    assert word(cpu, sp + 12) == (0xaa44a if fragment == 19 else 0xa0000)
                    calls.append(fragment)
                elif address == 0x205b0:
                    assert word(cpu, sp + 4) == 3
                    calls.append("portrait")
                elif address == 0x17990:
                    assert answer is not None
                    calls.append("answer")
                    cpu.reg_write(UC_X86_REG_EAX, answer & 0xffffffff)
                else:
                    calls.append("close")
                cpu.reg_write(UC_X86_REG_EIP, word(cpu, sp))
                cpu.reg_write(UC_X86_REG_ESP, sp + 4)

            # 单独核对处理函数的写入。绘制、组部署、正文和答复在各自的调用边界记录。
            cpu.hook_add(UC_HOOK_CODE, visit)
            run_to(cpu, 0x37b70, RETURN)
            assert calls == ["redraw"] + (["group-2", 18, "portrait", 19, "answer", "close",
                                          20 if answer == 0 else 21] if invited else [])
            if answer == 0:
                for slot in (0, 1, 2, 3, 5, 6, 7, 8, 52):
                    expected[slot * STRIDE + 5] = 1
                map_state[16] = 1
            assert cpu.mem_read(ACTORS, len(expected)) == expected
            assert cpu.mem_read(0x640d8, 32) == map_state and word(cpu, 0x69da0) == (0 if answer == 0 else 2)
            checks += 1
    write_test_save(output, fixture)
    print(f"stage 14: original unit 35 death dispatch, {checks} duel invitation checks; "
          "turn 25/26 boundary, unit 4, accept/decline/cancel, group 2, dialogue and actor flags verified")


def check_stage(image, scripts, stage, plain):
    count = plain[0x30c4]
    assert plain[0x30c5] == stage and 1 <= count <= 96
    if stage == 14:
        assert plain[0x30a3 + 16] == 0  # sub_3AB30 检查 0x640e8，即状态块 0x640d8 的第 16 号字节。
    actors = plain[0x12a3:0x30a3]
    if stage == 18:
        # 两份原版交接档里队员 4 均没有决斗所需的物品 165。
        bag = actors[4 * STRIDE + 10:4 * STRIDE + 26]
        assert plain[0x30a3 + 17] == 0 and all(flags & 0x80 or item != 165 for flags, item in zip(bag[::2], bag[1::2]))
    enemies = [i * STRIDE for i in range(count) if actors[i * STRIDE + 6] == 0]
    assert enemies and not actors[5] & 1
    gate = struct.unpack_from("<I", image, 0x6028c + 4 * stage)[0]
    for last_gone, leader_gone, before, after in (
        (False, False, 0, 0), (True, False, 0, 2), (False, True, 0, 1),
        (True, True, 0, 1), (True, False, 1, 1), (False, True, 2, 2),
    ):
        field = bytearray(actors)
        for enemy in enemies:
            field[enemy + 5] |= 1
        if not last_gone:
            field[enemies[-1] + 5] &= 0xfe
        field[5] |= int(leader_gone)
        cpu = machine(image, field, stage, count)
        cpu.mem_write(0x640d8, plain[0x30a3:0x30c3])
        cpu.mem_write(0x69ce8, struct.pack("<I", plain[0x30c3]))
        cpu.mem_write(0x69da0, struct.pack("<I", before))
        run_to(cpu, gate, RETURN)
        assert word(cpu, 0x69da0) == after and cpu.mem_read(ACTORS, len(field)) == field
    calls = check_victory(image, scripts, stage, actors, count, enemies, map_state=plain[0x30a3:0x30c3])
    print(f"stage {stage:02}: 6/6 outcomes, {len(actors)} actor bytes, {' -> '.join(calls)} -> {stage + 1}")


def check_victory(image, scripts, stage, actors, count, enemies, *, enemies_departed=True, map_state=None):
    # 普通末击后敌人都已离场，第 9 关撤到出口时仍在场。保留原 HP 来区分过关入口的写入。
    victory = struct.unpack_from("<I", image, 0x60304 + 4 * stage)[0]
    defeated = bytearray(actors)
    if enemies_departed:
        for enemy in enemies:
            defeated[enemy + 5] |= 1
    expected = bytearray(defeated)
    if stage == 14 and map_state and map_state[16]:
        for slot in range(9):
            expected[slot * STRIDE + 5] = 0
        expected[52 * STRIDE + 0x34] = 0
    if stage in (18, 23) and map_state and map_state[17]:
        for slot in range(count):
            start = slot * STRIDE
            if expected[start + 8] <= 11:
                expected[start + 5] = 0
                expected[start + 64:start + 66] = expected[start + 66:start + 68]
                expected[start + 68:start + 70] = expected[start + 70:start + 72]
    if stage not in (1, 14, 18):
        for enemy in enemies:
            struct.pack_into("<H", expected, enemy + 64, 0)
    if stage == 22:
        for slot in range(11, count):
            if expected[slot * STRIDE + 6] == 1:
                expected[slot * STRIDE + 5] = 1
    gift = False
    if stage == 25:
        used = next((slot for slot in range(8) if defeated[10 + 2 * slot] & 128), 8)
        gift = used < 8 and 162 not in defeated[11:11 + used * 2:2]
        if gift:
            expected[10 + 2 * used:12 + 2 * used] = bytes((0, 98))
    cpu = machine(image, defeated, stage, count)
    if map_state is not None:
        cpu.mem_write(0x640d8, bytes(map_state))
    script = f"WIN{stage:02}.DAT"
    assert script in scripts
    calls = []

    def visit(cpu, address, size, user):
        if address == 0x39e10:
            calls.append("clear-enemy-hp")
            return  # 执行原版的完整逐单位写入。
        if address not in (0x1d6c0, 0x23980, 0x21650, 0x39e70, 0x1ff60):
            return
        stack = cpu.reg_read(UC_X86_REG_ESP)
        if address == 0x1ff60:
            assert gift and not calls and word(cpu, stack + 8) == 24 and cpu.mem_read(ACTORS, len(defeated)) == defeated
            calls.append("dialogue-24")
        elif address == 0x23980:
            assert cpu.mem_read(ACTORS, len(expected)) == expected
            calls.append("sync-roster")
        elif address == 0x21650:
            name = bytes(cpu.mem_read(word(cpu, stack + 4), 16)).split(b"\0", 1)[0]
            calls.append(name.decode("ascii").upper())
        elif address == 0x39e70:
            calls.append("revival")
        # 绘制、名册同步、播放剧本和复活在此只记录调用边界，不模拟它们的内部运行。
        cpu.reg_write(UC_X86_REG_ESP, stack + 4)
        cpu.reg_write(UC_X86_REG_EIP, word(cpu, stack))

    cpu.hook_add(UC_HOOK_CODE, visit)
    run_to(cpu, victory, RETURN)
    expected_calls = ([] if stage in (1, 14, 18) else ["clear-enemy-hp"]) + ["sync-roster", script, "revival"]
    if gift:
        expected_calls.insert(0, "dialogue-24")
    assert calls == expected_calls and word(cpu, 0x69cf4) == stage + 1
    return calls


def read_duel_field(directory, exe_digest, stage, fixture_digest, count, flag):
    sums = read_sha256sums(directory)
    receipt = (directory / "report.json").read_bytes()
    assert sha256(receipt).hexdigest() == sums["report.json"]
    report = json.loads(receipt)
    assert report["passed"] and report["case"] == f"stage{stage}-duel-accept"
    assert report["fixture"]["sha256"] == fixture_digest
    assert any(PureWindowsPath(row["path"]).name.upper() == "FDPS.EXE" and row["sha256"] == exe_digest for row in report["sources"])
    name = report["duel_field"]["units"]
    source = (directory / name).read_bytes()
    state = bytes(report["duel_field"]["map_state"])
    expected_state = bytearray(report["question"]["map_state"])
    assert expected_state[flag] == 0
    expected_state[flag] = 1
    assert sha256(source).hexdigest() == sums[name] and len(source) == count * STRIDE and state == expected_state
    assert [i for i in range(count) if not source[i * STRIDE + 5] & 1] == [4, count - 1]
    return report, source, state


def check_stage14_duel_results(image, scripts, directory, exe_digest, fixtures=None):
    _, source, state = read_duel_field(directory, exe_digest, 14, "c50d3c249f16c363a328c5529de03ab1981943268d71fae6cf78094ac10bbd5b", 54, 16)
    if fixtures:
        handoff = directory.parent / "stage13-handoff"
        previous = json.loads((handoff / "report.json").read_bytes())
        saved = handoff / "stage14.SAV"
        assert previous["passed"] and previous["case"] == "stage13-handoff"
        assert previous["saved"]["sha256"] == sha256(saved.read_bytes()).hexdigest()
        base = bytearray(decode_save(saved))
        assert base[0x30c3:0x30c6] == bytes((1, 53, 14))
        base[0x12a3:0x12a3 + len(source)] = source
        base[0x30a3:0x30c3] = state
        base[0x30c4] = 54
        ally, foe = 0x12a3 + 4 * STRIDE, 0x12a3 + 53 * STRIDE
        assert tuple(base[ally:ally + 2]) == (3, 23) and tuple(base[foe:foe + 2]) == (20, 23)
        base[foe:foe + 2] = bytes((3, 22))
        for ending in ("reward", "full", "loss-counter"):
            fixture = bytearray(base)
            if ending == "loss-counter":
                # 167 号武器有 20% 机会封锁反击。改用同类无异常的 23 号武器，并让普通反击必中且致命。
                assert fixture[ally + 10:ally + 12] == bytes((0x40, 167))
                fixture[ally + 11] = 23
                struct.pack_into("<HH", fixture, foe + 0x40, 4096, 4096)
                struct.pack_into("<H", fixture, ally + 0x40, 1)
                struct.pack_into("<H", fixture, ally + 0x4a, 100)
                struct.pack_into("<H", fixture, ally + 0x4e, 0)
            else:
                struct.pack_into("<H", fixture, foe + 0x40, 1)
                if ending == "full":
                    assert fixture[ally + 24:ally + 26] == bytes((0x80, 194))
                    fixture[ally + 24] = 0
            write_test_save(fixtures.resolve() / ending / "FDE.SAV", fixture)
    bag = 4 * STRIDE + 10
    free = [bag + offset for offset in range(0, 16, 2) if source[bag + offset] & 0x80]
    assert free == [bag + 14]
    gate = struct.unpack_from("<I", image, 0x6028c + 14 * 4)[0]
    assert gate == 0x3ab30
    checks = preparations = 0
    for ally_gone, opponent_gone, full, previous in product(range(2), range(2), range(2), range(3)):
        actors = bytearray(source)
        for slot, gone in ((4, ally_gone), (53, opponent_gone)):
            assert not actors[slot * STRIDE + 5] & 1
            actors[slot * STRIDE + 5] |= gone
        if full:
            actors[free[0]] &= 0x7f
        cpu = machine(image, actors, 14, 54)
        cpu.mem_write(0x640d8, state)
        cpu.mem_write(0x69da0, struct.pack("<I", previous))
        dialogue = []

        def record_dialogue(cpu, address, size, user):
            sp = cpu.reg_read(UC_X86_REG_ESP)
            assert struct.unpack("<5I", cpu.mem_read(sp + 12, 20)) == (0xa0000, 320, 208, 0, 109)
            assert word(cpu, 0x69da0) == previous and cpu.mem_read(ACTORS, len(actors)) == actors
            dialogue.append(word(cpu, sp + 8))
            cpu.reg_write(UC_X86_REG_EIP, word(cpu, sp))
            cpu.reg_write(UC_X86_REG_ESP, sp + 4)

        cpu.hook_add(UC_HOOK_CODE, record_dialogue, begin=0x1ff60, end=0x1ff60)
        run_to(cpu, gate, RETURN)
        expected_pages = []
        if ally_gone:
            expected_pages.append(22)
        elif opponent_gone:
            expected_pages.append(23)
            if not full:
                expected_pages.append(24)
                actors[free[0]:free[0] + 2] = bytes((0, 165))
        assert dialogue == expected_pages and word(cpu, 0x69da0) == (2 if dialogue else previous)
        assert cpu.mem_read(ACTORS, len(actors)) == actors and cpu.mem_read(0x640d8, 32) == state
        checks += 1
        if dialogue and not previous:
            check_victory(image, scripts, 14, actors, 54, [], enemies_departed=False, map_state=state)
            preparations += 1
    # 实跑中单位 52 的策略原本为零。另设非零初值，使清除整字节与保留、仅清离场位均可区分。
    marked = bytearray(source)
    marked[53 * STRIDE + 5] |= 1
    struct.pack_into("<H", marked, 53 * STRIDE + 64, 0)
    for slot in range(9):
        marked[slot * STRIDE + 5] |= 0x80
    marked[52 * STRIDE + 0x34] = 0x23
    check_victory(image, scripts, 14, marked, 54, [], enemies_departed=False, map_state=state)
    print(f"stage 14: {checks} original duel outcomes, full/open inventory and item 165 after dialogue; "
          f"{preparations} victory entries and a nonzero flag/strategy check before roster sync and WIN14.DAT")


def prepare_duel_results(image, scripts, directory, exe_digest, fixtures, stage, seed=None):
    digest, seed_name, count, turns, cell, item = {
        18: ("2d6f46cde03b643a72095ce150e5d09e209cfb884d6af11227a7025f3bbd6dc4", "deployed-ordinary.SAV", 78, (6, 7), (11, 3), 165),
        23: ("decae34c13b044caa7b6601dbcefeb4f3aa44f1a31c95b0400b2a74788b48cd8", "deployed.SAV", 83, (15, 15), (31, 13), 166),
    }[stage]
    report, source, state = read_duel_field(directory, exe_digest, stage, digest, count, 17)
    if seed is None:
        seed = ROOT / f"build/test-artifacts/fdps-native-dispatch/stage{stage}-last-strike" / seed_name
    assert sha256(seed.read_bytes()).hexdigest() == digest
    base = bytearray(decode_save(seed))
    assert (report["question"]["turn"], report["duel_field"]["turn"]) == turns
    base[0x30c3:0x30c5] = bytes((turns[1], count))
    base[0x30a3:0x30c3] = state
    base[0x12a3:0x12a3 + len(source)] = source
    ally, foe = 4 * STRIDE, (count - 1) * STRIDE
    assert source[ally:ally + 2] == bytes(cell) and source[foe + 8] == 35
    assert source[ally + 24:ally + 26] == bytes((0, item))
    equipped = 0x12a3 + ally
    opponent = 0x12a3 + foe
    base[opponent:opponent + 2] = bytes((cell[0], cell[1] - 1))
    for ending in ("reward", "loss-counter"):
        last = bytearray(base)
        if ending == "reward":
            struct.pack_into("<H", last, opponent + 0x40, 1)
        else:
            # 与第 14 关相同，原版武器 23 没有封锁反击的效果。
            assert last[equipped + 10:equipped + 12] == bytes((0x40, 167))
            last[equipped + 11] = 23
            struct.pack_into("<HH", last, opponent + 0x40, 4096, 4096)
            struct.pack_into("<H", last, equipped + 0x40, 1)
            struct.pack_into("<H", last, equipped + 0x4a, 100)
            struct.pack_into("<H", last, equipped + 0x4e, 0)
        write_test_save(fixtures.resolve() / ending / "FDE.SAV", last)
    return check_duel_settlement(image, scripts, base[0x12a3:0x30a3], state, stage, count)


def check_duel_settlement(image, scripts, initial, state, stage, count):
    gate, opponent, fragment, reward = {18: (0x3ae80, 77, 17, 166), 23: (0x3b3d0, 82, 25, 167)}[stage]
    assert struct.unpack_from("<I", image, 0x6028c + stage * 4)[0] == gate
    ally, foe = 4 * STRIDE, opponent * STRIDE
    checks = entries = 0
    for ally_gone, foe_gone, item, previous in product(range(2), range(2), ("held", "space", "full"), range(3)):
        actors = bytearray(initial)
        actors[ally + 5] = (actors[ally + 5] & 0xfe) | ally_gone
        actors[foe + 5] = (actors[foe + 5] & 0xfe) | foe_gone
        if item != "held":
            actors[ally + 24:ally + 26] = bytes((0x80 if item == "space" else 0, 194))
        cpu = machine(image, actors, stage, count)
        cpu.mem_write(0x640d8, state)
        cpu.mem_write(0x69da0, struct.pack("<I", previous))
        fragments = []

        def dialogue(cpu, address, size, user):
            sp = cpu.reg_read(UC_X86_REG_ESP)
            assert struct.unpack("<5I", cpu.mem_read(sp + 12, 20)) == (0xa0000, 320, 208, 0, 109)
            assert word(cpu, 0x69da0) == previous and cpu.mem_read(ACTORS, len(actors)) == actors
            fragments.append(word(cpu, sp + 8))
            cpu.reg_write(UC_X86_REG_EIP, word(cpu, sp))
            cpu.reg_write(UC_X86_REG_ESP, sp + 4)

        cpu.hook_add(UC_HOOK_CODE, dialogue, begin=0x1ff60, end=0x1ff60)
        run_to(cpu, gate, RETURN)
        assert fragments == ([fragment] if foe_gone else [fragment + 1] if ally_gone else [])
        if foe_gone and item != "full":
            actors[ally + 24:ally + 26] = bytes((0, reward))
        assert word(cpu, 0x69da0) == (2 if fragments else previous)
        assert cpu.mem_read(ACTORS, len(actors)) == actors and cpu.mem_read(0x640d8, 32) == state
        checks += 1
        if count == opponent + 1 and fragments and not previous:
            enemies = [i * STRIDE for i in range(count) if not actors[i * STRIDE + 6]]
            check_victory(image, scripts, stage, actors, count, enemies, enemies_departed=False, map_state=state)
            entries += 1
    return checks, entries


def check_room_choices(image, actors, count):
    # sub_17990 的返回值依次为肯定、否定、取消。运行原版 sub_22600，记录开框、正文、答复、收框及返回组。
    for answers in ((0,), (1, 0), (-1, 0), (1, 1), (1, -1), (-1, 1), (-1, -1)):
        cpu = machine(image, actors, 40, count)
        keys = iter(answers)
        calls = []

        def visit(cpu, address, size, user):
            if address not in (0x205b0, 0x1ff60, 0x17990, 0x20820):
                return
            stack = cpu.reg_read(UC_X86_REG_ESP)
            if address == 0x205b0:
                calls.append(("portrait", word(cpu, stack + 4)))
            elif address == 0x1ff60:
                calls.append(("text", word(cpu, stack + 8), word(cpu, stack + 12)))
            elif address == 0x17990:
                answer = next(keys)
                calls.append(("answer", answer))
                cpu.reg_write(UC_X86_REG_EAX, answer & 0xffffffff)
            else:
                calls.append(("close",))
            cpu.reg_write(UC_X86_REG_ESP, stack + 4)
            cpu.reg_write(UC_X86_REG_EIP, word(cpu, stack))

        cpu.hook_add(UC_HOOK_CODE, visit)
        run_to(cpu, 0x22600, RETURN)
        group = 1 if len(answers) == 1 else 3 if answers[1] else 2
        expected = []
        for answer, question in zip(answers, (16, 19)):
            expected += [("portrait", 122), ("text", question, 0xaa44a), ("answer", answer), ("close",)]
        expected += [("text", (17, 20, 21)[group - 1], 0xa0000), ("text", 18, 0xa0000)]
        assert calls == expected and cpu.reg_read(UC_X86_REG_EAX) == group
        assert cpu.mem_read(ACTORS, len(actors)) == actors and next(keys, None) is None
    print("ICON11: 7 original accept/decline/cancel paths, portrait 122, two text surfaces and groups 1/2/3")


def check_stage2_objective(image, actors, count):
    gate = struct.unpack_from("<I", image, 0x6028c + 8)[0]
    assert gate == 0x3a4b0 and count == 5
    for leader_gone, target_gone, before, after, speaks in (
        (False, False, 0, 0, False), (False, True, 0, 2, True),
        (True, False, 0, 1, False), (True, True, 0, 1, False),
        (False, False, 1, 1, False), (False, True, 1, 2, True),
    ):
        field = bytearray(actors)
        for slot, gone in ((0, leader_gone), (4, target_gone)):
            field[slot * STRIDE + 5] = (field[slot * STRIDE + 5] & 0xfe) | gone
        cpu = machine(image, field, 2, count)
        cpu.mem_write(0x69da0, struct.pack("<I", before))
        dialogue = []

        def record_dialogue(cpu, address, size, user):
            stack = cpu.reg_read(UC_X86_REG_ESP)
            dialogue.append((word(cpu, stack + 8), word(cpu, 0x69da0)))
            assert struct.unpack("<5I", cpu.mem_read(stack + 12, 20)) == (0xa0000, 320, 208, 0, 109)
            cpu.reg_write(UC_X86_REG_ESP, stack + 4)
            cpu.reg_write(UC_X86_REG_EIP, word(cpu, stack))

        cpu.hook_add(UC_HOOK_CODE, record_dialogue, begin=0x1ff60, end=0x1ff60)
        run_to(cpu, gate, RETURN)
        assert dialogue == ([(13, before)] if speaks else [])
        assert word(cpu, 0x69da0) == after and cpu.mem_read(ACTORS, len(field)) == field
    print("stage 02: 6 original gate checks, fragment 13 before victory, leader defeat takes precedence")


def check_protected_units(image, actors, count, stage, target):
    # sub_3A560 等在共用判定后检查固定位置的队员。sub_3A9A0 @0x3a9a0 检查新入队的角色 7。
    gate = struct.unpack_from("<I", image, 0x6028c + stage * 4)[0]
    address, protected = {3: (0x3a560, [(3, 1, 12)]), 4: (0x3a5d0, [(3, 2, 1)]),
                          5: (0x3a640, [(3, 2, 1)]), 8: (0x3a840, [(6, 2, 8), (7, 2, 9)]),
                          10: (0x3a9a0, [(8, 2, 7)]), 16: (0x3ad10, [(3, 2, 1)])}[stage]
    assert gate == address
    for slot, side, character in protected:
        assert actors[slot * STRIDE + 6] == side and actors[slot * STRIDE + 8] == character
    checks = 0
    for leader_gone, mask, last_gone, previous in product(range(2), range(1 << len(protected)), range(2), range(3)):
        field = bytearray(actors)
        allies = [(slot, (mask >> i) & 1) for i, (slot, _, _) in enumerate(protected)]
        for slot, gone in [(0, leader_gone), (target, last_gone), *allies]:
            field[slot * STRIDE + 5] = (field[slot * STRIDE + 5] & 0xfe) | gone
        cpu = machine(image, field, stage, count)
        cpu.mem_write(0x69da0, struct.pack("<I", previous))
        run_to(cpu, gate, RETURN)
        key_gone = mask & 1 if stage == 16 else leader_gone
        common = previous or (1 if key_gone else 2 * int(last_gone))
        expected = 1 if mask else common
        assert word(cpu, 0x69da0) == expected and cpu.mem_read(ACTORS, len(field)) == field
        checks += 1
    print(f"stage {stage:02}: {checks} original gate checks, protected slots {[s for s, _, _ in protected]} override an existing victory")


def check_chapter4_lock(image, scripts, actors, count):
    # sub_21650 @0x21c39 的分支使用剧本地址和当前位置两个局部变量，执行到下一条指令分派。
    cpu = machine(image, actors, 4, count)
    frame, script_address = STACK + 0xf000, STACK + 0x1000
    cpu.reg_write(UC_X86_REG_EBP, frame)
    cpu.mem_write(frame - 0x30, struct.pack("<I", script_address))
    expected = bytearray(actors)
    for name, offset, value in (("ICON04.DAT", 0x4a, 255), ("WIN04.DAT", 0x0c, 0)):
        script = scripts[name]
        assert script[offset:offset + 4] == bytes((0x12, 5, 1, value))
        cpu.mem_write(script_address, bytes(script))
        cpu.mem_write(frame - 0x28, struct.pack("<I", offset))
        run_to(cpu, 0x21c39, 0x21dc1)
        expected[5 * STRIDE + 0x26] = value
        assert cpu.mem_read(ACTORS, len(expected)) == expected and word(cpu, frame - 0x28) == offset + 4
    print("ICON04.DAT and WIN04.DAT: original opcode 0x12 locks/unlocks unit 5, all 7680 actor bytes verified")


def check_stage7_objective(image, scripts, plain):
    # sub_3A710 @0x3a710：分开核对白前写入的败北和对白返回后写入的胜利。
    assert plain[0x30c3:0x30c6] == bytes((4, 20, 7))
    actors = plain[0x12a3:0x30a3]
    assert [actors[i * STRIDE + 8] for i in (0, 15, 16, 17, 18, 19)] == [0, 118, 118, 119, 119, 2]
    stage_gate = struct.unpack_from("<I", image, 0x6028c + 7 * 4)[0]
    assert stage_gate == 0x3a710
    checks = 0
    for turn, leader, ally, mask, flag, prior in product((3, 4), range(2), range(2), range(16), (0, 1, 255), range(3)):
        field = bytearray(actors)
        for slot, gone in [(0, leader), (19, ally), *((15 + j, (mask >> j) & 1) for j in range(4))]:
            where = slot * STRIDE + 5
            field[where] = (field[where] & 0xfe) | gone
        cpu = machine(image, field, 7, 20)
        cpu.mem_write(0x69ce8, struct.pack("<I", turn))
        cpu.mem_write(0x69da0, struct.pack("<I", prior))
        cpu.mem_write(0x640e9, bytes((flag,)))
        dialogues = []

        def record_dialogue(cpu, address, size, user):
            stack = cpu.reg_read(UC_X86_REG_ESP)
            assert struct.unpack("<5I", cpu.mem_read(stack + 12, 20)) == (0xa0000, 320, 208, 0, 109)
            dialogues.append((word(cpu, stack + 8), word(cpu, 0x69da0)))
            cpu.reg_write(UC_X86_REG_EIP, word(cpu, stack))
            cpu.reg_write(UC_X86_REG_ESP, stack + 4)

        cpu.hook_add(UC_HOOK_CODE, record_dialogue, begin=0x1ff60, end=0x1ff60)
        run_to(cpu, stage_gate, RETURN)
        initial = 1 if leader or (turn >= 4 and ally) else prior
        expected = initial
        dialogue = []
        if mask == 15:
            expected = 2 if flag else 1
            dialogue = [(35, initial)] if flag else [(27, 1)]
        assert dialogues == dialogue and word(cpu, 0x69da0) == expected
        assert cpu.mem_read(ACTORS, len(field)) == field and cpu.mem_read(0x640e9, 1) == bytes((flag,))
        checks += 1
    enemies = [i * STRIDE for i in range(20) if not actors[i * STRIDE + 6]]
    calls = check_victory(image, scripts, 7, actors, 20, enemies)
    print(f"stage 07: {checks} gate checks on turns 3/4, dialogues 27/35, all 7680 actor bytes; {' -> '.join(calls)} -> 8")
    return checks


def check_stage24_bosses(image, scripts, plain):
    assert plain[0x30c3:0x30c6] == bytes((1, 53, 24))
    actors = plain[0x12a3:0x30a3]
    fallen = bytearray(actors)
    records = bytearray()
    for slot, character, fragment in ((12, 64, 25), (13, 65, 26), (14, 66, 27)):
        start = slot * STRIDE
        assert actors[start + 8] == character and struct.unpack_from("<Bh", actors, start + 49) == (3, fragment)
        records.extend(actors[start + 49:start + 52])
        struct.pack_into("<H", fallen, start + 64, 0)
    cpu = machine(image, fallen, 24, 53)
    stack = cpu.reg_read(UC_X86_REG_ESP)
    events = STACK + 0x1000
    cpu.mem_write(stack + 4, struct.pack("<I", events))
    run_to(cpu, 0x26180, RETURN)
    assert cpu.reg_read(UC_X86_REG_EAX) == 3 and cpu.mem_read(events, 9) == records
    # 连续处理三条真实倒地记录。每次只越过等键显示，随后继续执行原版分派循环。
    departed = cpu.mem_read(ACTORS, len(actors))
    for prior in range(3):
        cpu.mem_write(0x69da0, struct.pack("<I", prior))
        cpu.reg_write(UC_X86_REG_ESP, stack)
        cpu.mem_write(stack, struct.pack("<4I", RETURN, 1, 3, events))
        entry = 0x1d990
        for fragment in (25, 26, 27):
            run_to(cpu, entry, 0x1ff60)
            message = cpu.reg_read(UC_X86_REG_ESP)
            assert struct.unpack("<6I", cpu.mem_read(message + 8, 24)) == (fragment, 0xa0000, 320, 208, 0, 109)
            assert word(cpu, 0x69da0) == prior
            entry = word(cpu, message)
            cpu.reg_write(UC_X86_REG_ESP, message + 4)
        run_to(cpu, entry, RETURN)
        assert word(cpu, 0x69da0) == prior and cpu.mem_read(ACTORS, len(actors)) == departed
    gate, = struct.unpack_from("<I", image, 0x6028c + 4*24)
    assert gate == 0x3b6b0
    for mask, prior in product(range(16), range(3)):
        field = bytearray(actors)
        for bit, slot in enumerate((12, 13, 14, 0)):
            field[slot*STRIDE+5] |= (mask >> bit) & 1
        cpu = machine(image, field, 24, 53)
        cpu.mem_write(0x69da0, struct.pack("<I", prior))
        run_to(cpu, gate, RETURN)
        result = 2 if mask & 7 == 7 else prior
        assert word(cpu, 0x69da0) == (1 if mask & 8 else result)
        assert cpu.mem_read(ACTORS, len(field)) == field
    enemies = [slot*STRIDE for slot in range(53) if not actors[slot*STRIDE+6]]
    calls = check_victory(image, scripts, 24, actors, 53, enemies, enemies_departed=False)
    print(f"stage 24: 48/48 outcomes, fallen dialogues 25/26/27 retain all three results and 7680 actor bytes; {' -> '.join(calls)} -> 25")
    return 48


def check_stage25_bosses(image, scripts, plain):
    assert plain[0x30c3:0x30c6] == bytes((1, 80, 25))
    actors = plain[0x12a3:0x30a3]
    gate, = struct.unpack_from("<I", image, 0x6028c + 25 * 4)
    victory, = struct.unpack_from("<I", image, 0x60304 + 25 * 4)
    assert (gate, victory) == (0x3b760, 0x3b800)
    for mask, flag, prior in product(range(64), (0, 1, 2, 255), range(3)):
        field = bytearray(actors)
        for bit, slot in enumerate((12, 13, 14, 15, 0, 91)):
            offset = slot * STRIDE + 5
            field[offset] = (field[offset] & 0xfe) | ((mask >> bit) & 1)
        cpu = machine(image, field, 25, 80)
        cpu.mem_write(0x640e8, bytes((flag,)))
        cpu.mem_write(0x69da0, struct.pack("<I", prior))
        run_to(cpu, gate, RETURN)
        lost = bool(mask & 16) or (flag == 1 and bool(mask & 32))
        result = 1 if lost else 2 if mask & 15 == 15 else prior
        assert word(cpu, 0x69da0) == result and cpu.mem_read(ACTORS, len(field)) == field
    fixed = bytearray(actors)
    for i in range(12, 16):
        fixed[i * STRIDE + 5] |= 1
    cpu = machine(image, fixed, 25, 12)
    run_to(cpu, gate, RETURN)
    assert word(cpu, 0x69da0) == 2 and cpu.mem_read(ACTORS, len(fixed)) == fixed
    for used, item_pos in product(range(9), repeat=2):
        expected = bytearray(actors)
        for i in range(8):
            expected[10+2*i:12+2*i] = bytes((0 if i < used else 128, 162 if i == item_pos else 194))
        cpu = machine(image, expected, 25, 80)
        entry = victory
        if used < 8 and item_pos >= used:
            run_to(cpu, entry, 0x1ff60)
            stack = cpu.reg_read(UC_X86_REG_ESP)
            assert struct.unpack("<6I", cpu.mem_read(stack + 8, 24)) == (24, 0xa0000, 320, 208, 0, 109)
            assert cpu.mem_read(ACTORS, len(expected)) == expected
            entry = word(cpu, stack)
            cpu.reg_write(UC_X86_REG_ESP, stack + 4)
            expected[10+2*used:12+2*used] = bytes((0, 98))
        run_to(cpu, entry, 0x39e10)
        assert cpu.mem_read(ACTORS, len(expected)) == expected
    enemies = [i * STRIDE for i in range(80) if not actors[i * STRIDE + 6]]
    calls = check_victory(image, scripts, 25, actors, 80, enemies, enemies_departed=False)
    print("stage 25: 768 gate checks, exact flag 1, four bosses, leader and unit 91; 81 inventory checks")
    print(f"stage 25: 7680 actor bytes before roster sync; {' -> '.join(calls)} -> 26")
    return 768


def prepare_stage7_rescue(reference, output, install):
    # 原版事件 13 让单位 15 经 (23,5) 离场。构造另外三人已获救的末次行动。
    directory = reference / "arrival-event-13"
    source = directory / "dos/FDE.SAV"
    rows = (directory / "SHA256SUMS").read_text(encoding="ascii").splitlines()
    sums = {name: digest for digest, name in (row.split("  ", 1) for row in rows)}
    names = ("dos/FDE.SAV", "report.json", "MAP-STATE-BEFORE.BIN", "MAP-STATE-AFTER.BIN",
             "EVENT-BEFORE-ACTORS.BIN", "EVENT-AFTER-ACTORS.BIN")
    assert sums["dos/FDE.SAV"] == "99f051e8103a87a564949d6c6b6baf45b570a31127165c6bba5b04a3074b4f2f"
    assert all(sha256((directory / name).read_bytes()).hexdigest() == sums[name] for name in names)
    receipt = json.loads((directory / "report.json").read_bytes())
    assert receipt["passed"] and receipt["case"] == "native-map07-event13"
    saved = bytearray(decode_save(source))
    before = (directory / "MAP-STATE-BEFORE.BIN").read_bytes()
    after = (directory / "MAP-STATE-AFTER.BIN").read_bytes()
    assert saved[0x30c3:0x30c6] == bytes((3, 20, 7)) and saved[0x30a3:0x30c3] == before
    assert before[17] == 0 and after[17] == 1 and before[:17] + before[18:] == after[:17] + after[18:]
    mover = slice(15 * STRIDE, 16 * STRIDE)
    before = (directory / "EVENT-BEFORE-ACTORS.BIN").read_bytes()[mover]
    after = (directory / "EVENT-AFTER-ACTORS.BIN").read_bytes()[mover]
    assert before[:2] == after[:2] == bytes((23, 5)) and (before[5], after[5]) == (128, 1)
    assert before[:5] + before[6:] == after[:5] + after[6:]
    assert saved[0x12a3 + 15 * STRIDE:0x12a3 + 15 * STRIDE + 2] == bytes((23, 6))
    for slot in (16, 17, 18):
        start = 0x12a3 + slot * STRIDE
        assert saved[start + 5] == 0 and saved[start + 6] == 1
        saved[start + 5] = after[5]
    saved[0x30a3 + 17] = 3
    if any(output.resolve().is_relative_to(p.resolve()) for p in (install, reference, ROOT / "original_game")):
        raise ValueError("The rescue fixture must be outside the installation and reference directories")
    write_test_save(output.resolve(), saved)
    assert all(sha256((directory / name).read_bytes()).hexdigest() == sums[name] for name in names)


def check_stage9_objective(image, scripts, plain):
    # sub_3A8C0 @0x3a8c0 检查前八人的纵坐标和离场位，最后单独检查主角。
    assert plain[0x30c3:0x30c6] == bytes((1, 16, 9))
    actors = plain[0x12a3:0x30a3]
    assert [actors[i * STRIDE + 6] for i in range(16)] == [2] * 8 + [0] * 8
    gate = struct.unpack_from("<I", image, 0x6028c + 4 * 9)[0]
    assert gate == 0x3a8c0
    checks = 0
    for at_exit in range(256):
        for absent in sorted({0, at_exit, 255 ^ at_exit}):
            field = bytearray(actors)
            for slot in range(8):
                bit = 1 << slot
                field[slot * STRIDE + 1] = 23 if at_exit & bit else (21, 22)[slot % 2]
                field[slot * STRIDE + 5] = (field[slot * STRIDE + 5] & 0xfe) | int(bool(absent & bit))
            for previous in range(3):
                cpu = machine(image, field, 9, 16)
                cpu.mem_write(0x69da0, struct.pack("<I", previous))
                run_to(cpu, gate, RETURN)
                expected = 1 if absent & 1 else 2 if (at_exit | absent) == 255 else previous
                assert word(cpu, 0x69da0) == expected and cpu.mem_read(ACTORS, len(field)) == field
                checks += 1
    enemies = [i * STRIDE for i in range(8, 16)]
    assert all(not (actors[i + 5] & 1) and struct.unpack_from("<H", actors, i + 64)[0] for i in enemies)
    calls = check_victory(image, scripts, 9, actors, 16, enemies, enemies_departed=False)
    print(f"stage 09: {checks} exit and loss checks, 8 enemies present, all 7680 actor bytes; {' -> '.join(calls)} -> 10")
    return checks


def prepare_stage9_exit(image, install, plain, output):
    # 第 9 关地图为 20×24。保留主角下方的出口，另外七名队员各占一格。
    grid = dict(iter_resources(install / "FIELD1.VFS", ".MPL"))["FIELD1.VFS/M090.MPL"]
    attrs = dict(iter_resources(install / "FIELD2.VFS", ".DAT"))["FIELD2.VFS/ATTR090.DAT"]
    assert grid[:7] == b"MPL\0\1\x0b\0" and struct.unpack_from("<HH", grid, 7) == (20, 24)
    assert attrs[:7] == b"ATR\0\1\r\0" and plain[0x30c3:0x30c6] == bytes((1, 16, 9))
    cells = [(3, 22), (4, 23), (2, 23), (1, 23), (0, 23), (5, 23), (6, 23), (7, 23)]
    for x, y in [*cells, (3, 23)]:
        tile = struct.unpack_from("<H", grid, 11 + 2 * (20 * y + x))[0]
        assert attrs[17 + 4 * tile:20 + 4 * tile] == bytes(3)
    changed = bytearray(plain)
    for slot, (x, y) in enumerate(cells):
        base = 0x12a3 + slot * STRIDE
        assert changed[base + 5] == 0 and changed[base + 6] == 2
        changed[base:base + 2] = bytes((x, y))
    changed[0x30c6:0x30ca] = bytes((0, 16, 3, 22))
    actors = changed[0x12a3:0x30a3]
    for y, expected in ((22, 0), (23, 2)):
        actors[1] = y
        cpu = machine(image, actors, 9, 16)
        run_to(cpu, 0x3a8c0, RETURN)
        assert word(cpu, 0x69da0) == expected and cpu.mem_read(ACTORS, len(actors)) == actors
    assert changed[0x12a3 + 8 * STRIDE:0x30c6] == plain[0x12a3 + 8 * STRIDE:0x30c6]
    print("stage 09: last step (3,22) -> (3,23), all eight enemies and the full roster retained")
    write_test_save(output, changed)


def check_stage22_lock(install, fixture, observed, shown):
    from verify_fdps_spell13_round import round_machine

    snapshot = decode_save(fixture)
    actors = snapshot[0x12a3:0x12a3 + snapshot[0x30c4] * STRIDE]
    assert snapshot[0x30c5] == 22 and actors[4*STRIDE+10:4*STRIDE+12] == bytes((0x40, 167))
    assert actors[32*STRIDE+38] == 0
    cpu = round_machine(install, actors, 22)
    seen = set()
    locks = 0
    for seed in (observed, *range(2000)):
        following = (1103515245 * seed + 12345) & 0xffffffff
        roll = ((following >> 16) & 32767) % 100
        if roll in seen:
            continue
        seen.add(roll)
        cpu.mem_write(ACTORS, bytes(actors))
        cpu.mem_write(0x6039c, struct.pack("<I", seed))
        cpu.mem_write(0x69cec, bytes(4))
        cpu.mem_write(STACK + 0xff00, struct.pack("<4I", RETURN, 4, 32, STACK + 0x100))
        cpu.reg_write(UC_X86_REG_ESP, STACK + 0xff00)
        run_to(cpu, 0x19f80, RETURN)
        duration = cpu.mem_read(ACTORS + 32*STRIDE + 38, 1)[0]
        next_roll = (1103515245 * following + 12345) & 0xffffffff
        assert duration == (2 + ((next_roll >> 16) & 1) if roll < 20 else 0)
        # 此档必中。定身判定后还有命中、暴击、伤害三次，定身成功另取持续回合。
        expected = next_roll if duration else following
        for _ in range(3):
            expected = (1103515245 * expected + 12345) & 0xffffffff
        assert cpu.mem_read(0x6039c, 4) == struct.pack("<I", expected)
        locks += int(duration != 0)
        if seed == observed:
            assert cpu.reg_read(UC_X86_REG_EAX) == shown
        if len(seen) == 100:
            break
    assert len(seen) == 100 and locks == 20
    print(f"stage 22 weapon 167: 100/100 original status rolls, {locks} locks; observed damage {shown}")


def check_late_growth_save(reference, receipt, source, actual, stage, slot):
    directory = reference / f"stage{stage}-handoff"
    name = f"stage{stage + 1}.SAV"
    checksums = read_sha256sums(directory)
    native_report = (directory / "report.json").read_bytes()
    assert sha256(native_report).hexdigest() == checksums["report.json"]
    native_receipt = json.loads(native_report)
    assert native_receipt["passed"] and native_receipt["case"] == directory.name
    assert native_receipt["saved"]["sha256"] == sha256((directory / name).read_bytes()).hexdigest() == checksums[name]
    assert checksums[name] in {row["sha256"] for row in receipt["sources"]}
    original = decode_save(directory / name)
    assert original[0x30c3:0x30d5] == actual[0x30c3:0x30d5]
    assert original[0x312b:0x59a3] == actual[0x312b:0x59a3] == source[0x312b:0x59a3]

    actor_at = 0x12a3 + STRIDE * slot
    actor = actual[actor_at:actor_at + STRIDE]
    native = original[actor_at:actor_at + STRIDE]
    party_at, = (i for i in range(0x08a3, 0x08a3 + STRIDE * actual[0x30cc], STRIDE) if actual[i + 8] == actor[8])
    assert actor[8] == native[8] == original[party_at + 8]
    assert actor[0x0a:0x1a] == native[0x0a:0x1a] and actor[34:37] == native[34:37] == b"\0\0\0"

    # sub_24D70 使用同一套装备加成。对照两份结果中的派生差值，复活后当前 HP/MP 等于各自的上限。
    base_fields = (55, 57, 62, 66, 70)
    derived_fields = (72, 74, 76, 64, 68)
    for base_at, derived_at in zip(base_fields, derived_fields, strict=True):
        a, b = (tuple(struct.unpack_from("<h", row, at)[0] for at in (base_at, derived_at)) for row in (actor, native))
        assert a[0] - b[0] == a[1] - b[1]
        if base_at in (66, 70):
            assert a[0] == a[1] and b[0] == b[1]
    fields = (*base_fields, *derived_fields, 78)
    assert struct.unpack_from("<h", actor, 62)[0] - struct.unpack_from("<h", native, 62)[0] == \
        struct.unpack_from("<h", actor, 78)[0] - struct.unpack_from("<h", native, 78)[0]
    for offset in fields:
        for save in (original, actual):
            assert save[actor_at + offset:actor_at + offset + 2] == save[party_at + offset:party_at + offset + 2]

    comparison = receipt["save_comparison"]
    size = comparison["map_resource_bytes"]
    assert original[:size] == actual[:size]
    assert list(comparison["different_adjacent_heap_offsets"]) == [i for i in range(size, 0x08a3) if original[i] != actual[i]]
    # 沿用窗口回归对新建记录中未初始化字节的分类，独立核对其余活跃区域的全部差异。
    unchecked = set(comparison["different_uninitialized_offsets"])
    assert unchecked.isdisjoint(range(actor_at, actor_at + STRIDE)) and unchecked.isdisjoint(range(party_at, party_at + STRIDE))
    differences = [{"offset": i, "original": original[i], "sdl": actual[i]} for i in range(0x08a3, len(actual) - 4)
                   if i not in unchecked and original[i] != actual[i]]
    allowed = {record + offset + byte for record in (actor_at, party_at) for offset in fields for byte in range(2)}
    assert differences == comparison["differences"] and all(row["offset"] in allowed for row in differences)
    print(f"stage {stage:02}: {len(differences)} initialized handoff byte differences confined to verified growth and derived stats")


def growth_input(reference, stage, sources, alternate=False):
    before = reference / f"stage{stage - 1}-handoff/stage{stage}.SAV"
    before_hash, strike_hash, level, experience, award = {
        3: ("7f6387f43e3deff0fbf0dbff567ad40635eea3c5581eb4728ecd6db92fa9750f",
            "efa30a5d8df20351a3debe974e368ccdc88bf9915156d0a1034f6f7e97e7a141", 5, 12, 45),
        5: ("80b23ba8690b9e6451796ff8614d4b060faa2c8080ce93debdfae9fbc11c1424",
            "0dd0a03b9a8d6cf4eae8ba83cc4e880eca4c5265ef36679da9609d3835f97d44", 6, 8, 48),
        12: ("6cb73518f3e6a1e65d9b61b8c74fd2fa98883da72bdda7c482be1dd3aa2e2e1c",
             "6b60311a6dd05f16e632d4cfc4152fa938c48bc065cfcb4b691b4111f4085c28", 27, 5, 12),
        21: ("5fedfdeabe8a84356b819d3ad342835940ea2d5460972288521bb405646259fb",
             "6b140f49348c3c04e566a2cd5ad5c945d7f3542e0e29acd8e1fdd3ccc417802c", 29, 19, 99),
        22: ("49780c6796ccff6e7b230d0750ac90bf42d35fc711845e207e2522f87c25930c",
             "bfae1c2a825db3e4963de43ee1f3907fb0c057997a66ee779264d9b88db51c2a", 30, 18, 99),
        23: ("0f9821f8b65e053a8aea5148922d2d24d6e8e00b74cdd7eeef8da9666c4e44de",
             "442f6edfeba9c01bd5b8524f8f97dc338f8d57515a5a3a870efe044ee44e7daa", 27, 1, 15),
        24: ("2200fad5cfbd138ea0c8e0f0c5627a4621b99687304e673e547a3e5bb2cc207d",
             "a1407aac5e82d8c86b74b9f6389aa6ead60188932366eb5d41f3f559f4cdba01", 23, 33, 85),
        25: ("13b915d65a4927ad11cb9f9059e6b5bb42c42bab520228ba88dd8a15500c16c0",
             "f6a74791bcfe79f37a944f198b23eff07c6ce9e8e3baca6d5db13442805bd490", 27, 17, 79),
        27: (CASES[27][1], "c0bda77fe97adc1acd319678d279111ed31051caef4852ce6ec8fcdc6addcd40", 22, 3, 43),
        28: ("06919051b40435784795a66ddccde79d5818399673fb943fc9c68df1308b0908",
             "c05379188ff4a7b601a54ade607d99b178b0955e1249178897cd8485f55d1be9", 23, 42, 46),
    }[stage]
    slot = 0
    if stage == 21:
        slot = 3
        other = "97a636c9a8c25fd5158be57f2d6d0d3d4ea79689b11304464911892ce13cd452"
        if alternate or other in sources:
            assert alternate or strike_hash not in sources
            strike_hash, slot, level, experience = other, 2, 22, 70
    elif stage == 22:
        slot = 3
        other = "635e71873625cc32c2a901b567ad00cf7efe2db18679ea8a80ed80127d2e2477"
        if alternate or other in sources:
            assert alternate or strike_hash not in sources
            before = reference / "stage21-handoff-no-reward/stage22.SAV"
            before_hash = "e25e729ca28ee362be9b1ad19d27e3dbcb7134f63e27ddd9c564c94319cfcd25"
            strike_hash, slot, level, experience = other, 4, 23, 70
    elif stage == 24:
        slot = 1
        before = reference / "stage-24-opening/opening.sav"
    elif stage == 27:
        slot = 1
        before = reference / CASES[27][0]
    assert sha256(before.read_bytes()).hexdigest() == before_hash
    return before, slot, level, experience, award, strike_hash


def growth_draws(image, install, stage, source, offset, seed):
    actors = source[0x12a3:0x30a3]
    cpu = machine(image, actors, stage, source[0x30c4])
    frame, stats = STACK + 0xf000, STACK + 0x1000
    tables = dict(iter_resources(install / "MISC.VFS", ".DAT"))
    row = tables["MISC.VFS/FRILEVUP.DAT"]
    cpu.reg_write(UC_X86_REG_EBP, frame)
    for address, value in ((0x6039c, seed), (frame - 0x44, ACTORS + offset), (frame - 0x48, stats), (frame - 0x34, STACK + 0x3000)):
        cpu.mem_write(address, struct.pack("<I", value))
    icon = actors[offset + 7]
    cpu.mem_write(stats, bytes(row[11 * icon:11 * (icon + 1)]))
    gains = []

    def draw_number(cpu, address, size, user):
        stack = cpu.reg_read(UC_X86_REG_ESP)
        gains.append(word(cpu, stack + 12))
        cpu.reg_write(UC_X86_REG_EIP, word(cpu, stack))
        cpu.reg_write(UC_X86_REG_ESP, stack + 4)

    cpu.hook_add(UC_HOOK_CODE, draw_number, begin=0x17530, end=0x17530)
    run_to(cpu, 0x1e0fd, 0x1e195)
    assert len(gains) == 5
    return gains, word(cpu, 0x6039c), bytes(cpu.mem_read(ACTORS+offset, STRIDE))


def compare_growth(image, install, reference, probe):
    # 旧窗口的日志只提供输入种子。重新加载原档，让两个程序各自计算成长。
    for stage, seed, alternate in (
            (3, 0x817ca165, False), (5, 0x7799eab6, False), (12, 0xd751fc42, False),
            (21, 0xedb1e4f7, False), (21, 0x0c59df4e, True), (22, 0xe7ee98bf, False),
            (22, 0x64aacb34, True), (23, 0x4274e0af, False), (24, 0xa5a6aaf2, False),
            (25, 0x807c8051, False), (27, 0x2c2c7a2b, False), (28, 0x2c71add5, False)):
        path, slot, level, balance, award, _ = growth_input(reference, stage, set(), alternate)
        source = decode_save(path)
        assert source[0x30c5] == stage
        offset = slot * STRIDE
        gains, after, unit = growth_draws(image, install, stage, source, offset, seed)
        data = f"{slot} {award} {seed}\n".encode("ascii")
        output = subprocess.check_output([probe, "--growth", install, path], input=data, timeout=15).split()
        actual = bytes.fromhex(output[3].decode("ascii"))
        assert len(output) == 4 and list(map(int, output[:3])) == [after, level, balance], (stage, slot, output[:3], after, level, balance)
        for at, gain in zip((55, 57, 62, 66, 70), gains, strict=True):
            base = struct.unpack_from("<H", source, 0x12a3 + offset + at)[0]
            assert struct.unpack_from("<H", actual, at)[0] == struct.unpack_from("<H", unit, at)[0] == base + gain
        print(f"stage {stage} actor {slot} seed {seed:#010x} -> {after:#010x} gains {gains} match")


def check_level_growth(image, install, reference, run, stage):
    # 对照实际 SDL 升级时钟取出的种子；原版五次 sub_1E370 按自己的顺序执行，只跳过数字绘制。
    receipt = json.loads((run / "report.json").read_bytes())
    sources = {row["sha256"] for row in receipt["sources"]}
    before, slot, level, experience, award, strike_hash = growth_input(reference, stage, sources)
    assert strike_hash in sources
    saved = run / "FDE.SAV"
    assert sha256(saved.read_bytes()).hexdigest() == receipt["saved"]["sha256"]
    text = (run / "game.log").read_text(encoding="utf-8")
    if stage == 22 and slot == 4 and "growth_input" in receipt:
        fixture = next(Path(row["path"]) for row in receipt["sources"] if row["sha256"] == strike_hash)
        if not fixture.is_file():
            fixture = ROOT / "build/test-artifacts/fdps-native-dispatch/stage22-last-strike/no-trade.SAV"
        assert sha256(fixture.read_bytes()).hexdigest() == strike_hash
        strikes = re.findall(r"FDPS field strike side=0 index=0 RNG=0x(\w+) damage=(\d+)", text)
        assert len(strikes) == 1
        check_stage22_lock(install, fixture, int(strikes[0][0], 16), int(strikes[0][1]))
    seeds = re.findall(rf"FDPS field level ready actor={slot} level={level} RNG=0x([0-9a-fA-F]{{8}})", text)
    assert len(seeds) == 1 and f"FDPS field experience actor={slot} amount={award} " in text
    seed = int(seeds[0], 16)
    source, result = decode_save(before), decode_save(saved)
    assert (source[0x30c5], result[0x30c5]) == (stage, stage + 1)
    offset = slot * STRIDE
    result_actor = result[0x12a3 + offset:0x12a3 + offset + STRIDE]
    party, = (result[pos:pos + STRIDE] for pos in range(0x8a3, 0x8a3 + result[0x30cc] * STRIDE, STRIDE)
              if result[pos + 8] == result_actor[8])
    assert (result_actor[33], result_actor[60]) == (level, experience)
    actors = source[0x12a3:0x30a3]
    gains, _, original = growth_draws(image, install, stage, source, offset, seed)
    for at, gain in zip((55, 57, 62, 66, 70), gains, strict=True):
        actual = struct.unpack_from("<H", result_actor, at)[0]
        assert actual == struct.unpack_from("<H", original, at)[0] == struct.unpack_from("<H", actors, offset + at)[0] + gain
        assert party[at:at + 2] == result_actor[at:at + 2]
    print(f"stage {stage:02}: original five growth draws from SDL seed {seed:#010x}: {gains}; actor, roster, level and experience match")
    if stage in (3, 23, 24, 25, 27, 28):
        check_late_growth_save(reference, receipt, source, result, stage, slot)


def stage18_reward_item(reference, actors):
    directory = reference / "stage14-duel-result-reward"
    sums = read_sha256sums(directory)
    receipt = (directory / "report.json").read_bytes()
    assert sha256(receipt).hexdigest() == sums["report.json"]
    report = json.loads(receipt)
    assert report["passed"] and report["duel_result"] == "reward" and report["fragments"] == [23, 24]
    units = (directory / report["units"]).read_bytes()
    assert sha256(units).hexdigest() == sums[report["units"]] and len(units) == 54 * STRIDE
    bag = 4 * STRIDE + 10
    assert units[bag:bag + 14] == actors[bag:bag + 14] and actors[bag + 14] & 0x80
    item = units[bag + 14:bag + 16]
    assert item == bytes((0, 165))
    return item


def check_duel_offer(image, actors, stage, count, target, item):
    # sub_3AE80、sub_3B3D0：执行到关卡原有的增援调用，读取地图、组号和阵营参数。
    expected_gate, limit, group = {18: (0x3ae80, 20, 2), 23: (0x3b3d0, 25, 7)}[stage]
    gate = struct.unpack_from("<I", image, 0x6028c + stage * 4)[0]
    assert gate == expected_gate
    for turn, foe_gone, leader_gone, ally_gone, has_item, previous in product(
            (limit, limit + 1), range(2), range(2), range(2), range(2), range(3)):
        field = bytearray(actors)
        for slot, gone in ((0, leader_gone), (4, ally_gone), (target, foe_gone)):
            field[slot * STRIDE + 5] = (field[slot * STRIDE + 5] & 0xfe) | gone
        if has_item:
            field[4 * STRIDE + 24:4 * STRIDE + 26] = item
        cpu = machine(image, field, stage, count)
        cpu.mem_write(0x69ce8, struct.pack("<I", turn))
        cpu.mem_write(0x69da0, struct.pack("<I", previous))
        result = previous or (1 if leader_gone else 2 * foe_gone)
        offer = turn <= limit and result == 2 and not ally_gone and has_item
        run_to(cpu, gate, 0x23830 if offer else RETURN)
        assert word(cpu, 0x69da0) == result and cpu.mem_read(ACTORS, len(field)) == field
        if offer:
            sp = cpu.reg_read(UC_X86_REG_ESP)
            assert struct.unpack("<III", cpu.mem_read(sp + 4, 12)) == (stage, group, 0)
        assert cpu.mem_read(0x640e9, 1) == b"\0"
    print(f"stage {stage}: 96 original offer checks before group {group}, turns {limit}/{limit + 1}, item {item[1]}")


def stage23_reward_item(roster18, actors):
    members = roster18.read_bytes()
    bag = 4 * STRIDE + 10
    assert actors[bag - 2] == 3
    member, = (members[i:i + STRIDE] for i in range(0, len(members), STRIDE) if members[i + 8] == 3)
    assert member[10:24] == actors[bag:bag + 14] and actors[bag + 14] & 128
    assert member[24:26] == bytes((0, 166))
    return member[24:26]


def add_duel_reinforcements(save, reference, exe_hash):
    stage, original_count = save[0x30c5], save[0x30c4]
    if stage == 18:
        assert original_count == 54
        events = (("arrival-event-27/native-wgc", 76, 0), ("turn-event-26", 55, 2))
    else:
        assert stage == 23 and original_count == 21
        events = [(f"turn-event-36/turn{turn}", total, side) for turn, total, side in
                  ((5, 30, 0), (7, 22, 2), (8, 21, 0), (10, 48, 0), (13, 30, 0), (15, 36, 0))]
    # 各次实录都从该关原有队伍开始，只取事件实际追加的单位。已击倒敌人的槽位仍计入总数。
    count = original_count
    for name, total, side in events:
        folder = reference / name
        sums = read_sha256sums(folder)
        receipt = (folder / "report.json").read_bytes()
        assert sha256(receipt).hexdigest() == sums["report.json"]
        report = json.loads(receipt)
        assert report["passed"] and any(PureWindowsPath(row["path"]).name.upper() == "FDPS.EXE" and row["sha256"] == exe_hash
                                        for row in report["sources"])
        state = report["states"]["event-after"]
        assert state["stage"] == stage and state["count"] == total
        units = (folder / "EVENT-AFTER-ACTORS.BIN").read_bytes()
        assert len(units) == total * STRIDE and sha256(units).hexdigest() == sums["EVENT-AFTER-ACTORS.BIN"]
        for source in range(original_count, total):
            record = bytearray(units[source * STRIDE:(source + 1) * STRIDE])
            assert record[6] == side and not record[5] & 1
            if side == 0:
                record[5] |= 1
                struct.pack_into("<H", record, 64, 0)
            start = 0x12a3 + count * STRIDE
            save[start:start + STRIDE] = record
            count += 1
    if stage == 18:
        assert count == 77 and save[0x12a3 + 76 * STRIDE + 8] == 11
        save[0x30c3:0x30c5] = bytes((6, count))
        save[0x30a3 + 16] = 1
    else:
        assert count == 82 and save[0x12a3 + 30 * STRIDE + 8] == 10 and save[0x30a3 + 17] == 0
        save[0x30c3:0x30c5] = bytes((15, count))


def check_stage19_strategies(image, actors, count, target):
    gate = struct.unpack_from("<I", image, 0x6028c + 19 * 4)[0]
    assert gate == 0x3b150 and count == 65
    for turn, last_gone, leader_gone, previous in product(range(1, 19), range(2), range(2), range(3)):
        before = bytearray(actors)
        before[5] |= leader_gone
        before[target * STRIDE + 5] |= last_gone
        for slot in range(count):
            before[slot * STRIDE + 0x34] = ((slot % 16) << 4) | (slot % 15 + 1)
        cpu = machine(image, before, 19, count)
        cpu.mem_write(0x69ce8, struct.pack("<I", turn))
        cpu.mem_write(0x69da0, struct.pack("<I", previous))
        run_to(cpu, gate, RETURN)
        expected = bytearray(before)
        if turn <= 17:
            for offset in (12, 29, 46):
                expected[(turn + offset) * STRIDE + 0x34] &= 0xf0
        assert cpu.mem_read(ACTORS, len(expected)) == expected
        assert word(cpu, 0x69da0) == (previous or (1 if leader_gone else 2 if last_gone else 0))
    print("stage 19: 216 original checks, three scheduled strategy nibbles before the common outcome; all 7680 actor bytes checked")


def check_stage21_fallen(image, actors, count):
    gate, = struct.unpack_from("<I", image, 0x6028c + 21 * 4)
    event, = struct.unpack_from("<I", image, 0x601c4 + 32 * 4)
    assert (gate, event) == (0x3b270, 0x388b0)
    boss = 11 * STRIDE
    fallen = bytearray(actors)
    struct.pack_into("<H", fallen, boss + 64, 0)
    events = STACK + 0x1000
    cpu = machine(image, fallen, 21, count)
    sp = cpu.reg_read(UC_X86_REG_ESP)
    cpu.mem_write(sp + 4, struct.pack("<I", events))
    run_to(cpu, 0x26180, RETURN)
    record = bytes(cpu.mem_read(events, 3))
    assert cpu.reg_read(UC_X86_REG_EAX) == 1 and record == bytes((2, 32, 0))
    for leader_gone, boss_gone, prior in product(range(2), range(2), range(3)):
        state = bytearray(actors)
        state[3 * STRIDE + 5] |= leader_gone
        state[boss + 5] |= boss_gone
        cpu = machine(image, state, 21, count)
        cpu.mem_write(0x69da0, struct.pack("<I", prior))
        run_to(cpu, gate, RETURN)
        assert word(cpu, 0x69da0) == (1 if leader_gone else prior) and cpu.mem_read(ACTORS, len(state)) == state
    for attacker, empty, leader_gone, prior in product((2, 3), range(9), range(2), range(3)):
        expected = bytearray(fallen)
        expected[boss + 5] = 1
        expected[3 * STRIDE + 5] |= leader_gone
        bag = attacker * STRIDE + 10
        expected[bag:bag + 16] = bytes((0, 194)) * 8
        if empty < 8:
            expected[bag + empty * 2:bag + empty * 2 + 2] = bytes((128, 255))
        eligible = expected[attacker * STRIDE + 8] == 1 and empty < 8
        cpu = machine(image, expected, 21, count)
        cpu.mem_write(0x69da0, struct.pack("<I", prior))
        sp = cpu.reg_read(UC_X86_REG_ESP)
        cpu.mem_write(events, record)
        cpu.mem_write(sp, struct.pack("<4I", RETURN, attacker, 1, events))
        run_to(cpu, 0x1d990, event)
        assert word(cpu, cpu.reg_read(UC_X86_REG_ESP) + 4) == attacker
        if eligible:
            expected[boss + 5] = 0
            run_to(cpu, event, 0x1ff60)
            message_stack = cpu.reg_read(UC_X86_REG_ESP)
            assert struct.unpack("<6I", cpu.mem_read(message_stack + 8, 24)) == (18, 0xa0000, 320, 208, 0, 109)
            assert cpu.mem_read(ACTORS, len(expected)) == expected and word(cpu, 0x69da0) == prior
            cpu.reg_write(UC_X86_REG_ESP, message_stack + 4)
            run_to(cpu, word(cpu, message_stack), 0x1dcb4)
            expected[bag + empty * 2:bag + empty * 2 + 2] = bytes((0, 186))
        else:
            run_to(cpu, event, 0x1dcb4)
        assert word(cpu, 0x69da0) == 2 and cpu.mem_read(ACTORS, len(expected)) == expected
        cpu.mem_write(sp, struct.pack("<I", RETURN))
        cpu.reg_write(UC_X86_REG_ESP, sp)
        run_to(cpu, gate, RETURN)
        assert word(cpu, 0x69da0) == (1 if leader_gone else 2)
    print("stage 21: 12 original gate and 108 fallen-event checks; killer, all eight item slots, dialogue 18, item 186 and leader priority")


def check_stage22_events(image, reference):
    gate, = struct.unpack_from("<I", image, 0x6028c + 22 * 4)
    event, = struct.unpack_from("<I", image, 0x601c4 + 33 * 4)
    assert (gate, event) == (0x3b2e0, 0x38950)
    for name in ("stage21-handoff", "stage21-handoff-no-reward"):
        directory = reference / name
        sums = read_sha256sums(directory)
        receipt = (directory / "report.json").read_bytes()
        save = directory / "stage22.SAV"
        assert sha256(receipt).hexdigest() == sums["report.json"]
        report = json.loads(receipt)
        assert report["passed"] and report["case"] == "stage21-handoff"
        assert sha256(save.read_bytes()).hexdigest() == sums[save.name] == report["saved"]["sha256"]
        plain = decode_save(save)
        assert plain[0x30c3:0x30c6] == bytes((1, 43, 22))
        actors = plain[0x12a3:0x30a3]
        boss = 32 * STRIDE
        assert [(i, actors[i*STRIDE + 49:i*STRIDE + 52]) for i in range(43) if actors[i*STRIDE + 49] != 255] == [
            (32, bytes((2, 33, 0)))]
        def record_pages(cpu):
            pages = []
            def speak(cpu, address, size, user):
                sp = cpu.reg_read(UC_X86_REG_ESP)
                ret, _, page, x, width, color, option, voice = struct.unpack("<8I", cpu.mem_read(sp, 32))
                assert (x, width, color, option, voice) == (655360, 320, 208, 0, 109)
                pages.append(page)
                cpu.reg_write(UC_X86_REG_EIP, ret)
                cpu.reg_write(UC_X86_REG_ESP, sp + 4)
            cpu.hook_add(UC_HOOK_CODE, speak, begin=0x1ff60, end=0x1ff60)
            return pages
        for flags, prior in product(range(4), range(3)):
            state = bytearray(actors)
            state[3 * STRIDE + 5] |= flags & 1
            state[31 * STRIDE + 5] |= flags >> 1
            cpu = machine(image, state, 22, 43)
            cpu.mem_write(0x69da0, struct.pack("<I", prior))
            pages = record_pages(cpu)
            run_to(cpu, gate, RETURN)
            assert pages == ([20] if flags == 2 else [])
            assert word(cpu, 0x69da0) == (1 if flags else prior) and cpu.mem_read(ACTORS, len(state)) == state
        for killer, gift, prior in product((2, 3), range(9), range(3)):
            state = bytearray(actors)
            state[boss + 5] = 1
            struct.pack_into("<H", state, boss + 64, 0)
            bag = killer * STRIDE + 10
            state[bag:bag + 16] = bytes((0, 194)) * 8
            if gift < 8:
                state[bag + 2 * gift + 1] = 186
            cpu = machine(image, state, 22, 43)
            sp = cpu.reg_read(UC_X86_REG_ESP)
            cpu.mem_write(sp, struct.pack("<4I", RETURN, killer, 1, STACK + 0x1000))
            cpu.mem_write(STACK + 0x1000, bytes((2, 33, 0)))
            cpu.mem_write(0x69da0, struct.pack("<I", prior))
            pages = record_pages(cpu)
            run_to(cpu, 0x1d990, RETURN)
            state[boss + 5] = 0
            trade = state[killer * STRIDE + 8] == 1 and gift < 8
            if trade:
                state[bag:bag + 16] = bytes((0, 194)) * 7 + bytes((0, 220))
            assert pages == ([26, 27] if trade else [26])
            assert word(cpu, 0x69da0) == 2 and cpu.mem_read(ACTORS, len(state)) == state
        print(f"stage 22 {name}: 12 gate and 54 event checks, dialogue 20/26/27, item 186 -> 220")


def last_strike_fixture(image, scripts, plain, stage, output, attacker_slot, from_handoff=False, offer_item=None,
                        reinforcements=None):
    turn, count, leader, cursor, target = LAST_STRIKES[stage]
    if stage == 15 and from_handoff:
        turn = 1
    assert plain[0x30c3:0x30c6] == bytes((turn, count, stage))
    assert plain[0x12a3:0x12a5] == bytes(leader) and plain[0x30c8:0x30ca] == bytes(cursor)
    start = 0x12a3 + attacker_slot * STRIDE
    attacker = plain[start:start + STRIDE]
    assert attacker[6] == 2 and not attacker[5] & 0x81 and attacker[38] == 0
    if attacker_slot == 2:
        cell, attack = {2: ((7, 10), 101), 5: ((2, 10), 101), 12: ((6, 21), 611),
                        20: ((18, 21), 620), 21: ((3, 20), 620)}[stage]
        assert tuple(attacker[:2]) == cell and attacker[8] == 4 and struct.unpack_from("<H", attacker, 0x48)[0] == attack
    elif attacker_slot == 1:
        assert tuple(attacker[:2]) == {19: (6, 3), 24: (3, 3), 27: (12, 17)}[stage] and attacker[8] == 6
    elif attacker_slot == 7:
        assert stage == 16 and tuple(attacker[:2]) == (3, 6) and attacker[8] == 9
    elif attacker_slot == 4:
        assert tuple(attacker[:2]) == {18: (11, 3), 22: (14, 14)}[stage] and attacker[8] == 3
    elif attacker_slot == 3:
        assert tuple(attacker[:2]) == {21: (6, 19), 22: (11, 15)}[stage] and attacker[8] == 1
    elif attacker_slot == 5:
        assert tuple(attacker[:2]) == {24: (2, 0), 25: (10, 34)}[stage]
        assert (attacker[7], attacker[8], attacker[33], attacker[60]) == (26, 2, 23, 6)
    x, y = attacker[:2]
    destination = bytes((x, y + 1 if (stage, attacker_slot) == (24, 5) else y - 1))
    changed = bytearray(plain)
    for slot in range(count):
        start = 0x12a3 + slot * STRIDE
        if plain[start + 6] != 0:
            assert plain[start + 5] & 1 or plain[start:start + 2] != destination
            continue
        if slot == target:
            assert not plain[start + 5] & 1
            changed[start:start + 2] = destination
            struct.pack_into("<H", changed, start + 64, 1)
        elif not plain[start + 5] & 1:
            if stage == 22 or (stage == 24 and slot not in (13, 14)) or (stage == 25 and slot not in (13, 14, 15)):
                continue
            # 保留章序隐藏单位的原记录，包括其剩余 HP。
            changed[start + 5] |= 1
            struct.pack_into("<H", changed, start + 64, 0)
    actors = changed[0x12a3:0x30a3]
    present = [i for i in range(count) if not actors[STRIDE * i + 6] and not actors[STRIDE * i + 5] & 1]
    if stage == 22:
        assert target in present and len(present) > 1 and not actors[31 * STRIDE + 5] & 1
        assert sum(a != b for a, b in zip(plain, changed)) <= 4
    elif stage == 24:
        assert target in present and len(present) == 39 and 13 not in present and 14 not in present
    elif stage == 25:
        assert target in present and len(present) > 1 and not {13, 14, 15}.intersection(present)
    else:
        assert present == [target]
    if stage in (2, 3, 4, 5, 8, 10, 16, 19, 21, 22):
        enemies = [i * STRIDE for i in range(count) if actors[i * STRIDE + 6] == 0]
        if stage == 2:
            assert enemies == [target * STRIDE]
            check_stage2_objective(image, actors, count)
        elif stage == 19:
            check_stage19_strategies(image, actors, count, target)
        elif stage == 21:
            check_stage21_fallen(image, actors, count)
        elif stage == 22:
            assert actors[target * STRIDE + 49:target * STRIDE + 52] == bytes((2, 33, 0))
        else:
            check_protected_units(image, actors, count, stage, target)
            if stage in (3, 4):
                check_chapter4_lock(image, scripts, actors, count)
        calls = check_victory(image, scripts, stage, actors, count, enemies, enemies_departed=stage != 22)
        print(f"stage {stage:02}: {len(actors)} actor bytes, {' -> '.join(calls)} -> {stage + 1}")
    else:
        gate = struct.unpack_from("<I", image, 0x6028c + 4 * stage)[0]
        for defeated in (False, True):
            combat = bytearray(actors)
            if defeated:
                combat[target * STRIDE + 5] |= 1
                struct.pack_into("<H", combat, target * STRIDE + 64, 0)
            cpu = machine(image, combat, stage, count)
            cpu.mem_write(0x640d8, plain[0x30a3:0x30c3])
            cpu.mem_write(0x69ce8, struct.pack("<I", turn))
            run_to(cpu, gate, RETURN)
            assert word(cpu, 0x69da0) == (2 if defeated else 0)
        print(f"stage {stage:02}: original outcome 0 -> 2 on unit {target} leaving {tuple(destination)}, attacker {attacker_slot}")
        if stage in (23, 25):
            enemies = [i * STRIDE for i in range(count) if not actors[i * STRIDE + 6]]
            check_victory(image, scripts, stage, actors, count, enemies, enemies_departed=stage == 23)
    if offer_item is not None and stage == 18:
        check_duel_offer(image, actors, 18, count, target, offer_item)
        # 决斗结束时也验证未部署、已阵亡及已行动队员的回复，与普通胜利入口对照。
        wounded = bytearray(actors)
        for start in range(0, count * STRIDE, STRIDE):
            wounded[start + 5] |= 0x81
            struct.pack_into("<H", wounded, start + 64, 1)
            struct.pack_into("<H", wounded, start + 68, 0)
        state = bytearray(plain[0x30a3:0x30c3])
        state[17] = 1
        enemies = [i * STRIDE for i in range(count) if not actors[i * STRIDE + 6]]
        check_victory(image, scripts, 18, wounded, count, enemies, map_state=state)
        print("stage 18: duel victory restores only character IDs 0..11 before roster sync; all 7680 actor bytes match")
    if offer_item is not None:
        # 将实跑得到的末格物品同时带入活动单位和名册的同一位队员。
        for base in (0x12a3, 0x8a3):
            member = base + 4 * STRIDE
            assert changed[member + 8] == 3 and changed[member + 10:member + 26] == actors[4 * STRIDE + 10:4 * STRIDE + 26]
            changed[member + 24:member + 26] = offer_item
    if reinforcements:
        add_duel_reinforcements(changed, *reinforcements)
    write_test_save(output, changed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--stage18-deployed", action="store_true", help="从实录的两批增援准备第 6 回合、77 个活动单位的决斗邀请存档")
    parser.add_argument("--stage23-deployed", action="store_true", help="带入第 18 关的物品 166 和第 23 关实录增援，生成第 15 回合的决斗邀请存档")
    parser.add_argument("--duel-results", type=Path, help="从本次生成的 18 或 23 关决斗邀请档继续核对胜负")
    parser.add_argument("--specific", action="store_true", help="只执行选定分支，省去独立运行的七关共用检查")
    parser.add_argument("--weapon-lock", action="store_true", help="从第 22 关队员 4 的最后一击核对武器 167 的定身")
    parser.add_argument("install", type=Path)
    parser.add_argument("reference", type=Path)
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--stage7-objective", action="store_true", help="用原版第 4 回合存档核对第 7 关胜负和对白顺序")
    output.add_argument("--stage7-rescue", type=Path, metavar="SAVE", help="从事件 13 原版存档准备第 7 关最后一名友军撤离")
    output.add_argument("--stage9-objective", action="store_true", help="用第 8 关原版结果档核对第 9 关的全队撤离")
    output.add_argument("--stage9-exit", type=Path, metavar="SAVE", help="从第 8 关原版结果档准备第 9 关撤到出口前的一步")
    output.add_argument("--growth-probe", type=Path, help="用原档复算两版的战场升级")
    for stage_id in (3, 5, 12, 21, 22, 23, 24, 25, 27, 28):
        output.add_argument(f"--stage{stage_id}-growth", dest="growth", metavar="SDL_RUN",
                            type=lambda path, n=stage_id: (n, Path(path)),
                            help=f"按 SDL 实跑的种子用原版指令复算第 {stage_id} 关击倒者的升级")
    output.add_argument("--stage22-events", action="store_true", help="从第 21 关两份原版结果档核对保护单位和首领倒地换物")
    output.add_argument("--stage24-bosses", action="store_true", help="从原版首回合存档核对第 24 关的三个首领及过关")
    output.add_argument("--stage23-offer", action="store_true", help="用第 18 关实得物品及第 22 关结果档核对决斗邀请条件")
    output.add_argument("--stage25-bosses", action="store_true", help="核对第 25 关的四名首领、保护条件和战后赠礼")
    output.add_argument("--stage14-rays", action="store_true", help="用 ICON14 剧情攻击前后的实机单位表核对四向射线与伤害")
    output.add_argument("--stage14-hit", type=Path, metavar="SDL_RUN", help="用 SDL 实窗命中时的种子执行原版物品伤害函数")
    output.add_argument("--stage14-duel-trigger", type=Path, metavar="SAVE", help="从第 14 关原版首回合准备击倒单位 35 后询问决斗的存档")
    output.add_argument("--stage14-duel-results", action="store_true", help="从接受决斗后的原版单位表核对胜利对白、物品 165 和名册同步")
    output.add_argument("--stage14-duel-field", type=Path, metavar="DIR", help="由原版接受决斗后的单位表生成奖励、满包和落败的最后一击存档")
    output.add_argument("--stage18-duel-field", type=Path, metavar="DIR", help="由第 7 回合的原版决斗战场核对奖励、落败、背包和战后恢复并生成最后一击存档")
    output.add_argument("--stage23-duel-field", type=Path, metavar="DIR", help="从第 15 回合原版决斗战场准备获胜和反击落败的存档，核对结算顺序")
    output.add_argument("--stage-one-save", type=Path, help="生成第 1 关最后一击前的专用存档")
    output.add_argument("--last-strike", nargs=2, metavar=("STAGE", "SAVE"), help="从已有原版参照生成最后一击前的专用存档")
    parser.add_argument("--attacker", type=int, choices=(2, 4, 5), help="选择该关存档中另一名已部署的出手队员")
    parser.add_argument("--room", type=int, choices=(1, 2, 3), help="第 11 关原版结果档的房间路线")
    parser.add_argument("--from-handoff", action="store_true", help="使用上一关实窗写出的首回合存档生成最后一击")
    parser.add_argument("--stage17-route", choices=("ordinary", "special"), help="选择第 18 关触发档所用的第 17 关结果路线")
    parser.add_argument("--stage18-offer", action="store_true", help="将原版第 14 关实得的物品 165 带入第 18 关，核对决斗触发时点")
    args = parser.parse_args()
    stage, target = 1, args.stage_one_save
    if args.stage9_objective or args.stage9_exit:
        stage = 9
    if args.stage25_bosses:
        stage = 25
    if args.stage14_duel_trigger:
        stage = 14
    if args.last_strike:
        if args.last_strike[0] not in {str(n) for n in LAST_STRIKES}:
            parser.error(f"--last-strike supports stages {', '.join(map(str, LAST_STRIKES))}")
        stage, target = int(args.last_strike[0]), Path(args.last_strike[1])
    if args.stage18_deployed and not (args.stage18_offer and stage == 18):
        parser.error("--stage18-deployed requires --stage18-offer --last-strike 18 SAVE")
    if args.stage23_deployed and not (args.last_strike and stage == 23):
        parser.error("--stage23-deployed requires --last-strike 23 SAVE")
    if args.duel_results and not (args.stage18_deployed or args.stage23_deployed):
        parser.error("--duel-results requires --stage18-deployed or --stage23-deployed")
    if args.weapon_lock and not (target and stage == 22 and args.attacker == 4):
        parser.error("--weapon-lock requires --last-strike 22 SAVE --attacker 4")
    if args.specific and not any(getattr(args, action.dest) for action in output._group_actions):
        parser.error("--specific requires a selected check")
    if args.attacker is not None and (not args.last_strike or (stage, args.attacker) not in ((5, 2), (12, 2), (21, 2), (22, 4), (24, 5), (25, 5))):
        parser.error("--attacker must select the alternate member for stage 5, 12, 21, 22, 24 or 25")
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())["installation"]
    inputs = {args.install / name: identity[name]["sha256"] for name in ("FDPS.EXE", "ICONANI.VFS")}
    if args.growth or args.growth_probe:
        inputs[args.install / "MISC.VFS"] = identity["MISC.VFS"]["sha256"]
    if args.stage9_exit:
        inputs.update({args.install / name: identity[name]["sha256"] for name in ("FIELD1.VFS", "FIELD2.VFS")})
    if args.stage14_rays or args.stage14_hit:
        inputs.update({args.install / name: identity[name]["sha256"] for name in ("FIELD1.VFS", "MISC.VFS")})
    inputs.update({args.reference / name: digest for name, digest in CASES.values()})
    if args.stage23_offer or args.stage23_deployed:
        stage23 = args.reference / "stage22-handoff/stage23.SAV"
        roster18 = args.reference / "stage18-duel-result-reward/WIN18-ROSTER.BIN"
        inputs[stage23] = "0f9821f8b65e053a8aea5148922d2d24d6e8e00b74cdd7eeef8da9666c4e44de"
        inputs[roster18] = "d8f93316cb28897bcb5e25377b6fa6c4b550a259c97c2075ea9b685e733decf3"
    if args.stage24_bosses or stage == 24:
        stage24 = args.reference / "stage-24-opening/opening.sav"
        inputs[stage24] = "2200fad5cfbd138ea0c8e0f0c5627a4621b99687304e673e547a3e5bb2cc207d"
    if args.stage7_objective or args.stage7_rescue:
        stage7 = args.reference / "turn-event-10/turn4/dos/FDE.SAV"
        inputs[stage7] = "8c8913963ec87e66c6cbc9ad81385df32623c518e481fe5363b43de6e7a61d46"
    if args.room and stage != 11:
        parser.error("--room requires --last-strike 11")
    if args.from_handoff and not args.last_strike:
        parser.error("--from-handoff requires --last-strike")
    if (args.stage17_route or args.stage18_offer) and stage != 18:
        parser.error("--stage17-route and --stage18-offer require --last-strike 18")
    chained = args.from_handoff or stage in (2, 3, 4, 5, 8, 9, 10, 11, 12, 14, 16, 18, 19, 21, 22, 23, 25)
    if chained:
        handoff = args.reference / ("stage7-rescue" if stage == 8 else f"stage{stage - 1}-handoff")
        if stage == 11 and args.room in (2, 3):
            handoff = handoff.with_name(f"stage10-handoff-room{args.room}")
        if stage == 18:
            handoff = handoff.with_name(f"stage17-handoff-{args.stage17_route or 'ordinary'}")
        if stage == 22 and args.attacker == 4:
            handoff = handoff.with_name("stage21-handoff-no-reward")
        saved = f"stage{stage}.SAV"
        lines = (handoff / "SHA256SUMS").read_text(encoding="ascii").splitlines()
        sums = {name: digest for digest, name in (line.split("  ", 1) for line in lines)}
        inputs.update({handoff / name: sums[name] for name in ("report.json", saved)})
        receipt = json.loads((handoff / "report.json").read_bytes())
        case = f"stage{stage - 1}-handoff" if stage in (11, 18, 22) else handoff.name
        script = "WIN17-1.DAT" if args.stage17_route == "special" else f"WIN{stage - 1:02}.DAT"
        assert receipt["case"] == case and receipt["passed"] and receipt["victory_script"] == script
        if stage == 11:
            assert receipt["room"]["group"] == (args.room or 1)
        assert receipt["saved"]["sha256"] == sums[saved]
        assert any(PureWindowsPath(row["path"]).name.upper() == "FDPS.EXE" and
                   row["sha256"] == identity["FDPS.EXE"]["sha256"] for row in receipt["sources"])
    assert all(sha256(path.read_bytes()).hexdigest() == digest for path, digest in inputs.items())
    _, objects, _, raw, fixups = read_model((args.install / "FDPS.EXE").read_bytes())
    image = relocate(raw, fixups, {obj.index: obj.relbase for obj in objects})
    scripts = {name.rsplit("/", 1)[-1]: data for name, data in iter_resources(args.install / "ICONANI.VFS", ".DAT") if data}
    common = {} if args.specific else CASES
    for number, (name, _) in common.items():
        check_stage(image, scripts, number, decode_save(args.reference / name))
    if target:
        path = target.resolve()
        if any(path.is_relative_to(p.resolve()) for p in (args.install, args.reference, ROOT / "original_game")):
            raise ValueError("The test save must be outside the installation and original reference directories")
        if chained:
            source = handoff / saved
        elif stage == 24:
            source = stage24
        else:
            source = args.reference / CASES[stage][0]
        attacker = args.attacker or {2: 2, 16: 7, 18: 4, 19: 1, 20: 2 if args.from_handoff else 0, 21: 3, 22: 3, 24: 1, 27: 1}.get(stage, 0)
        plain = decode_save(source)
        if stage == 10:
            check_room_choices(image, plain[0x12a3:0x30a3], plain[0x30c4])
        if stage == 11:
            assert plain[0x12a3 + 9 * STRIDE + 8] == 112 + (args.room or 1)
        if stage in (11, 12, 14, 18) or (args.from_handoff and stage in CASES):
            check_stage(image, scripts, stage, plain)
        offer_item = stage18_reward_item(args.reference, plain[0x12a3:0x30a3]) if args.stage18_offer else None
        if args.stage23_deployed:
            offer_item = stage23_reward_item(roster18, plain[0x12a3:0x30a3])
        reinforcements = (args.reference, identity["FDPS.EXE"]["sha256"]) if args.stage18_deployed or args.stage23_deployed else None
        last_strike_fixture(image, scripts, plain, stage, path, attacker, chained, offer_item, reinforcements)
        if args.weapon_lock:
            assert sha256(path.read_bytes()).hexdigest() == "635e71873625cc32c2a901b567ad00cf7efe2db18679ea8a80ed80127d2e2477"
            check_stage22_lock(args.install, path, 0x7e575a98, 695)
    checks = len(common) * 6
    if args.stage25_bosses:
        checks += check_stage25_bosses(image, scripts, decode_save(handoff / saved))
    if args.stage23_offer:
        plain = decode_save(stage23)
        assert plain[0x30c3:0x30c6] == bytes((1, 21, 23))
        actors = bytearray(plain[0x12a3:0x30a3])
        for slot in range(12, 21):
            assert actors[slot * STRIDE + 6] == 0
            actors[slot * STRIDE + 5] |= 1
        bag = 4 * STRIDE + 10
        item = stage23_reward_item(roster18, actors)
        check_duel_offer(image, actors, 23, 21, 11, item)
        duel = bytearray(actors)
        duel[bag+14:bag+16] = item
        state = bytearray(plain[0x30a3:0x30c3])
        state[17] = 1
        settlements, _ = check_duel_settlement(image, scripts, duel, bytes(state), 23, 21)
        checks += settlements
        print(f"stage 23: {settlements} original duel results, fragments 25/26, item 166/167 and previous board result")
        enemies = [i * STRIDE for i in range(21) if not actors[i * STRIDE + 6]]
        for i in range(21):
            start = i * STRIDE
            actors[start + 5] |= 0x81
            struct.pack_into("<H", actors, start + 64, 1)
            struct.pack_into("<H", actors, start + 68, 0)
        for flag in (0, 1):
            state = bytearray(plain[0x30a3:0x30c3])
            state[17] = flag
            calls = check_victory(image, scripts, 23, actors, 21, enemies, enemies_departed=False, map_state=state)
            print(f"stage 23: duel flag {flag}, 7680 actor bytes before roster sync; {' -> '.join(calls)} -> 24")
        checks += 96
    if args.stage24_bosses or stage == 24:
        checks += check_stage24_bosses(image, scripts, decode_save(stage24))
    if args.stage18_offer:
        checks += 96
    if target:
        checks += {2: 6, 3: 24, 4: 24, 5: 24, 8: 48, 10: 24, 11: 8, 12: 8, 14: 8, 16: 24, 18: 8, 19: 216, 21: 120}.get(stage, 2)
        if args.from_handoff and stage in CASES and stage not in (11, 12):
            checks += 6
    entries = len(common) + (target is not None and chained)
    if args.stage23_offer:
        entries += 2
    if args.stage25_bosses:
        entries += 1
    if args.stage24_bosses or stage == 24:
        entries += 1
    if args.stage18_offer:
        entries += 1
    if args.stage7_objective or args.stage7_rescue:
        checks += check_stage7_objective(image, scripts, decode_save(stage7))
        entries += 1
    if args.stage7_rescue:
        prepare_stage7_rescue(args.reference, args.stage7_rescue, args.install)
    if stage == 9:
        plain = decode_save(handoff / saved)
        checks += check_stage9_objective(image, scripts, plain)
        entries += 1
        if args.stage9_exit:
            path = args.stage9_exit.resolve()
            if any(path.is_relative_to(p.resolve()) for p in (args.install, args.reference, ROOT / "original_game")):
                raise ValueError("The exit fixture must be outside the installation and original reference directories")
            prepare_stage9_exit(image, args.install, plain, path)
    if args.growth_probe:
        compare_growth(image, args.install, args.reference, args.growth_probe)
    if args.growth:
        stage_id, recording = args.growth
        check_level_growth(image, args.install, args.reference, recording, stage_id)
    if args.stage22_events:
        check_stage22_events(image, args.reference)
        checks += 132
    if args.stage14_rays or args.stage14_hit:
        check_stage14_rays(image, args.install, args.reference, args.stage14_hit)
    if args.stage14_duel_trigger:
        path = args.stage14_duel_trigger.resolve()
        if any(path.is_relative_to(p.resolve()) for p in (args.install, args.reference, ROOT / "original_game")):
            raise ValueError("The duel fixture must be outside the installation and original reference directories")
        prepare_stage14_duel(image, decode_save(handoff / saved), path)
    if args.stage14_duel_results or args.stage14_duel_field:
        check_stage14_duel_results(image, scripts, args.reference / "stage14-duel-accept", inputs[args.install / "FDPS.EXE"],
                                   args.stage14_duel_field)
    if args.stage18_duel_field or args.stage23_duel_field or args.duel_results:
        if args.duel_results:
            number, folder = stage, args.duel_results
        else:
            number, folder = (18, args.stage18_duel_field) if args.stage18_duel_field else (23, args.stage23_duel_field)
        if any(folder.resolve().is_relative_to(p.resolve()) for p in (args.install, args.reference, ROOT / "original_game")):
            raise ValueError("The duel fixtures must be outside the installation and original reference directories")
        outcomes, victories = prepare_duel_results(image, scripts, args.reference / f"stage{number}-duel-accept",
                                                  inputs[args.install / "FDPS.EXE"], folder, number,
                                                  seed=target if args.duel_results else None)
        checks += outcomes
        entries += victories
        print(f"stage {number}: {outcomes} original duel outcomes, {victories} victory entries, inventory and roster checked")
    assert all(sha256(path.read_bytes()).hexdigest() == digest for path, digest in inputs.items())
    print(f"{checks} original outcome checks, {entries} victory entries, all inputs unchanged")


if __name__ == "__main__":
    main()
