"""执行 FDPS.EXE 战场道具的选择及使用指令，核对原版演出调用和单位数据。"""
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP
from verify_fdps_stage17_victory import ACTORS, RETURN, ROOT, STACK, decode_save, machine, read_model, relocate, run_to
from fdps.index_inputs import iter_resources
from fdps.verify_field_damage_session import item_replay_seed


def field_item_machine(image, items, actors):
    table = 0x400000
    cpu = machine(image, actors, 27, len(actors) // 80)
    cpu.mem_map(table, 0x2000)
    cpu.mem_write(table, bytes(items))
    cpu.mem_write(0x63fe0, struct.pack("<I", table))
    return cpu


def verify_targeting(image, items, fixture, states):
    actors = decode_save(fixture)[0x12a3:0x12a3+52*80]
    targets = STACK + 0x100
    checks = 0
    for name, state in states.items():
        caster, slot = state["caster"], state["slot"]
        item = int(name.removeprefix("ITEM"))
        assert actors[caster*80+11+2*slot] == item
        row = items[item*23:(item+1)*23]
        assert row[13] in (5, 6, 13, 27) and row[21] == 0
        cpu = field_item_machine(image, items, actors)
        rng = bytes(cpu.mem_read(0x6039c, 4))

        def call(address, *args):
            cpu.mem_write(STACK+0xff00, struct.pack(f"<{len(args)+1}I", RETURN, *args))
            cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
            run_to(cpu, address, RETURN)
            return cpu.reg_read(UC_X86_REG_EAX)

        for y in range(14, 21):
            for x in range(7, 17):
                eligible = [i for i in range(52) if not actors[i*80+5] & 1 and actors[i*80+6] == row[21]
                            and abs(x-actors[i*80]) + abs(y-actors[i*80+1]) <= row[18]]
                count = call(0x109f0, x, y, row[18]+1, targets, row[21])
                assert count == len(eligible) and bytes(cpu.mem_read(targets, count)) == bytes(eligible)
                checks += 1
        count = call(0x109f0, *state["cell"], row[18]+1, targets, row[21])
        assert bool(count) == state["acted"]
        if count:
            call(0x262a0, caster, slot, count, targets)
            assert cpu.mem_read(ACTORS, len(actors)) == actors
            call(0x119b0, caster)
        actors = (fixture.parent / (name+"-ACTORS.BIN")).read_bytes()
        assert cpu.mem_read(ACTORS, len(actors)) == actors and cpu.mem_read(0x6039c, 4) == rng
    print(f"FDPS.EXE 0x109f0/0x262a0: {checks} target lists and {len(states)} DOSBox-X actor tables match")


def verify_special_aim(image, items, fixture, states):
    actors = decode_save(fixture)[0x12a3:0x12a3+52*80]
    cpu = field_item_machine(image, items, actors)
    targets = STACK + 0x100
    def call(address, *args):
        cpu.mem_write(STACK+0xff00, struct.pack(f"<{1+len(args)}I", RETURN, *args))
        cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
        run_to(cpu, address, RETURN)
        return cpu.reg_read(UC_X86_REG_EAX)

    for item in (34, 12):
        state = states[f"ITEM{item}"]
        caster, slot = state["caster"], state["slot"]
        row = items[23*item:23*(item+1)]
        assert actors[80*caster+11+2*slot] == item
        assert call(0x109f0, *state["cell"], row[18]+1, targets, row[21]) == 0
        if item == 12:
            x, y = state["cell"]
            nearby = [i for i in range(len(actors)//80) if actors[80*i+6] == 0 and not actors[80*i+5] & 1
                      and abs(actors[80*i]-x) + abs(actors[80*i+1]-y) <= row[18]]
            assert nearby == [21, 22]
            calls, positions = [], []
            camera = tuple(tile*24 for tile in reversed(state["camera"]))
            cpu.mem_write(0x69ce0, struct.pack("<ii", *camera))
            def present(cpu, address, _size, _data):
                sp = cpu.reg_read(UC_X86_REG_ESP)
                ret, a, b, c, d = struct.unpack("<5I", cpu.mem_read(sp, 20))
                calls.append(address)
                if address == 0x2a140:
                    assert bytes(cpu.mem_read(a, 9)).upper() == b"MISC.VFS\0"
                    assert bytes(cpu.mem_read(b, 10)).upper() == b"EARQU.WAV\0"
                    cpu.reg_write(UC_X86_REG_EAX, targets)
                elif address == 0x30a00:
                    assert (a,b,c,d) == (targets,1,0xffffffff,0xffffffff)
                elif address == 0x2beb0:
                    y, x = struct.unpack("<ii", cpu.mem_read(0x69ce0, 8))
                    positions.append((x-camera[1], y-camera[0]))
                cpu.reg_write(UC_X86_REG_ESP, sp+4)
                cpu.reg_write(UC_X86_REG_EIP, ret)
            for address in (0x2a140, 0x30a00, 0x2beb0, 0x1f340):
                cpu.hook_add(UC_HOOK_CODE, present, begin=address, end=address)
            call(0x262a0, caster, slot, 0, targets)
            assert calls == [0x2a140, 0x30a00] + [0x2beb0]*25 + [0x1f340]
            assert all(-2 <= v <= 1 for pos in positions for v in pos)
            assert struct.unpack("<ii", cpu.mem_read(0x69ce0, 8)) == camera
            assert cpu.mem_read(ACTORS, len(actors)) == actors
            call(0x119b0, caster)
        assert cpu.mem_read(ACTORS, len(actors)) == (fixture.parent / f"ITEM{item}-ACTORS.BIN").read_bytes()
    print("FDPS.EXE: empty area lists for items 34/12, EARQU.WAV, 25 draws, camera and 2 DOSBox actor tables match")


def verify_action_order(image, items, enemies, fixture):
    report = json.loads((fixture.parent / "report.json").read_bytes())
    assert report["passed"] and report["fixture"]["sha256"] == sha256(fixture.read_bytes()).hexdigest()
    if report["case"] == "field-targeting":
        verify_targeting(image, items, fixture, report["states"])
        return
    if report["case"] == "field-special-aim":
        verify_special_aim(image, items, fixture, report["states"])
        return
    if report["case"] in ("field-story-a", "field-story-b", "field-story-c"):
        actors = decode_save(fixture)[0x12a3:0x12a3+52*80]
        for name, state in report["states"].items():
            caster, slot, item = state["caster"], state["slot"], state["item"]
            assert actors[caster*80+11+2*slot] == item
            expected = (fixture.parent / (name + "-ACTORS.BIN")).read_bytes()
            before_acted = bytearray(expected)
            before_acted[caster*80+5] = actors[caster*80+5]
            cpu = run_story_item(image, items, actors, caster, slot, item, state["fragment"], before_acted)
            cpu.mem_write(STACK+0xff00, struct.pack("<II", RETURN, caster))
            cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
            run_to(cpu, 0x119b0, RETURN)
            assert cpu.mem_read(ACTORS, len(actors)) == expected
            actors = expected
        print(f"FDPS.EXE 0x262a0 {report['case']}: {len(report['states'])} DOSBox-X actor tables and dialogues match")
        return
    boosts = report["case"] == "field-stat-items"
    reusable = report["case"] == "field-reusable"
    damage = report["case"].startswith("field-damage-")
    assert boosts or reusable or damage or report["case"] == "field-mp"
    actors = decode_save(fixture)[0x12a3:0x12a3+52*80]
    targets = STACK + 0x100
    for name, state in report["states"].items():
        item = int(name.removeprefix("MP" if name.startswith("MP") else "ITEM"))
        caster, slot = state["caster"], state["slot"]
        affected = state["targets"] if reusable or damage else [state["target"]]
        target = affected[0]
        assert actors[caster*80+11+2*slot] == item
        cpu = field_item_machine(image, items, actors)
        if damage:
            row = items[23*item:23*(item+1)]
            cpu.mem_map(0x410000, 0x1000)
            cpu.mem_write(0x410000, bytes(enemies))
            cpu.mem_write(0x63fd4, struct.pack("<I", 0x410000))
            cpu.mem_write(STACK+0xff00, struct.pack("<6I", RETURN, *state["cell"], row[18]+1, targets, row[21]))
            run_to(cpu, 0x109f0, RETURN)
            assert cpu.reg_read(UC_X86_REG_EAX) == len(affected) and cpu.mem_read(targets,len(affected)) == bytes(affected)
            cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
        else:
            cpu.mem_write(targets, bytes(affected))
        cpu.mem_write(STACK+0xff00, struct.pack("<5I", RETURN, caster, slot, len(affected), targets))
        seed = item_replay_seed(state) if damage else 3810069260
        cpu.mem_write(0x6039c, struct.pack("<I", seed))
        expected = bytearray((fixture.parent / (name + "-ACTORS.BIN")).read_bytes())
        expected[caster*80+5] &= ~128
        popup = expected.copy()
        if damage:
            # sub_1F340 返回后才移动库存，sub_1D6C0 再写倒地标志和朝向。
            at = caster*80+10
            popup[at:at+16] = actors[at:at+16]
            for unit in affected:
                at = unit*80+3
                popup[at:at+3] = actors[at:at+3]
        calls = []
        if reusable or damage:
            numbers = []
            for unit in affected:
                seed = (1103515245 * seed + 12345) & 0xffffffff
                power = state["power"]
                numbers.append((9*power//10 + power*((seed>>16 & 32767)%100)//1000, 0 if damage else 39, unit))
            if damage:
                assert [a for a, _, _ in numbers] == state["amounts"]
        else:
            amount = state["amount"] if boosts else {183: 36, 184: 91, 185: 0}[item]
            numbers = [(amount,13,target)] if amount else []
            if not boosts and amount:
                seed = 3931081813
        results = [0x1f510]*len(numbers) or [0x1f690]

        def presentation(cpu, address, _size, _data):
            # 这些例程的输出由 WGC 核对。跳过绘制，执行其余原版指令和原 memmove。
            calls.append(address)
            sp = cpu.reg_read(UC_X86_REG_ESP)
            ret, a, b, c = struct.unpack("<4I", cpu.mem_read(sp, 16))
            if address == 0x26e00:
                asset = bytes(cpu.mem_read(c, 16)).split(b"\0", 1)[0].upper()
                assert a == len(affected) and cpu.mem_read(b,a) == bytes(affected)
                if damage:
                    assert asset == {1:b"EMG00.SAF", 2:b"EMG05.SAF", 3:b"EMG08.SAF",
                                     7:b"EMG00.SAF", 8:b"EMG05.SAF", 9:b"EMG08.SAF"}[state["effect"]]
                else:
                    assert asset == (b"POSION.SAF" if reusable else b"CURE.SAF" if boosts else b"CUREMP.SAF")
            elif address == 0x1f910:
                assert (a, b, c) == (len(affected), targets, 255)
            elif address == 0x1f510:
                assert (a, b, c) == numbers.pop(0)
            elif address == 0x1f690:
                assert a == target and results == [0x1f690]
            else:
                assert cpu.mem_read(ACTORS, len(actors)) == popup
            cpu.reg_write(UC_X86_REG_ESP, sp + 4)
            cpu.reg_write(UC_X86_REG_EIP, ret)

        for addr in (0x26e00, 0x1f910, 0x1f510, 0x1f690, 0x1f340):
            cpu.hook_add(UC_HOOK_CODE, presentation, begin=addr, end=addr)
        if damage:
            def fallen_presentation(cpu, address, _size, _data):
                if address == 0x1d7ff:
                    # 原代码已完成 13 次转向和倒地标志写入，爆炸图像由窗口对照。
                    cpu.reg_write(UC_X86_REG_EIP, 0x1d97f)
                else:
                    sp = cpu.reg_read(UC_X86_REG_ESP)
                    cpu.reg_write(UC_X86_REG_EIP, struct.unpack("<I",cpu.mem_read(sp,4))[0])
                    cpu.reg_write(UC_X86_REG_ESP, sp+4)
            for addr in (0x2beb0, 0x1d7ff):
                cpu.hook_add(UC_HOOK_CODE, fallen_presentation, begin=addr, end=addr)
        run_to(cpu, 0x262a0, RETURN)
        assert not numbers and calls == [0x26e00, *([] if boosts or damage else [0x1f910]), *results, 0x1f340]
        assert cpu.mem_read(ACTORS, len(actors)) == expected
        assert struct.unpack("<I", cpu.mem_read(0x6039c, 4))[0] == seed
        cpu.mem_write(STACK+0xff00, struct.pack("<II", RETURN, caster))
        cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
        run_to(cpu, 0x119b0, RETURN)
        expected[caster*80+5] |= 128
        assert cpu.mem_read(ACTORS, len(actors)) == expected
        actors = bytes(expected)
    inventory = "inventory settled after popup" if damage else "item retained" if reusable else "consumption before popup"
    print(f"FDPS.EXE 0x262a0 {report['case']}: {len(report['states'])} DOSBox-X tables match; {inventory}, acted flag after")


def run_story_item(image, items, actors, actor, slot, item, fragment, expected):
    cpu = field_item_machine(image, items, actors)
    cpu.mem_write(STACK + 0x100, bytes((actor,)))
    cpu.mem_write(STACK + 0xff00, struct.pack("<5I", RETURN, actor, slot, 1, STACK + 0x100))
    calls = []

    def dialogue(cpu, address, _size, _data):
        sp = cpu.reg_read(UC_X86_REG_ESP)
        ret, first, second = struct.unpack("<3I", cpu.mem_read(sp, 12))
        calls.append(address)
        if address == 0x205b0:
            assert first == actors[80*actor + (8 if item == 187 else 7)]
        elif address == 0x1ff60:
            assert second == fragment and cpu.mem_read(ACTORS, len(actors)) == actors
        else:
            assert cpu.mem_read(ACTORS, len(actors)) == expected
        cpu.reg_write(UC_X86_REG_ESP, sp + 4)
        cpu.reg_write(UC_X86_REG_EIP, ret)

    for address in (0x205b0, 0x1ff60, 0x20820):
        cpu.hook_add(UC_HOOK_CODE, dialogue, begin=address, end=address)
    run_to(cpu, 0x262a0, RETURN)
    assert calls == [0x205b0, 0x1ff60, 0x20820] and cpu.mem_read(ACTORS, len(actors)) == expected
    return cpu


def verify_story_choices(image, items, fixture):
    # 第 27 关原档中，队员 7 的小像是 9，队员 6 的基础角色是 8。
    original = decode_save(fixture)[0x12a3:0x12a3 + 52 * 80]
    cases = ((164, 0, None, 541), (164, 7, None, 542),
             (173, 0, None, 541), (173, 7, None, 543),
             (187, 0, 5, 541), (187, 6, None, 544),
             (187, 6, 1, 545), (187, 6, 5, 545))
    for item, actor, catalyst_slot, page in cases:
        data = bytearray(original)
        unit, slot = 80 * actor, 2
        bag = unit + 10
        data[bag + 2 * slot:bag + 2 * slot + 2] = bytes((0, item))
        if catalyst_slot is not None:
            data[bag + 2 * catalyst_slot:bag + 2 * catalyst_slot + 2] = bytes((0, 163))
        spell = unit + 26 + 29 // 8
        data[spell] &= ~(1 << (29 % 8))
        expected = data.copy()

        def remove_item(index):
            start = bag + 2 * index
            expected[start:bag + 14] = expected[start + 2:bag + 16]
            expected[bag + 14] = 128

        if page in (542, 543, 545):
            remove_item(slot)
        if page == 542:
            for offset in (55, 57, 72, 74):
                value, = struct.unpack_from("<H", data, unit + offset)
                struct.pack_into("<H", expected, unit + offset, value + 30)
            expected[unit + 59] += 1
            expected[spell] |= 1 << (29 % 8)
        elif page == 543:
            maximum, = struct.unpack_from("<H", data, unit + 66)
            struct.pack_into("<H", expected, unit + 66, maximum + 100)
        elif page == 545:
            remove_item(catalyst_slot - int(catalyst_slot > slot))
            free = next(i for i in range(8) if expected[bag + 2 * i] & 128)
            expected[bag + 2 * free:bag + 2 * free + 2] = bytes((0, 190))

        run_story_item(image, items, data, actor, slot, item, page, expected)
    print(f"FDPS.EXE 0x262a0: {len(cases)} conditional-item branches match pages, stats, spells and inventory")


def verify_damage_rays(image, items, install, fixture):
    actors = decode_save(fixture)[0x12a3:0x12a3 + 52 * 80]
    raw_map = dict(iter_resources(install / "FIELD1.VFS", ".MPL"))["FIELD1.VFS/M270.MPL"]
    width, height = struct.unpack_from("<HH", raw_map, 7)
    units = [actors[i:i+80] for i in range(0, len(actors), 80)]
    enemies = {tuple(unit[:2]): i for i, unit in enumerate(units) if not unit[5] & 1 and unit[6] == 0}
    cpu = field_item_machine(image, items, actors)
    grid, targets = STACK + 0x2000, STACK + 0x100
    cpu.mem_write(0x60144, struct.pack("<I", grid))
    before_rng = bytes(cpu.mem_read(0x6039c, 4))

    def target_list(address, *args):
        cpu.mem_write(STACK+0xff00, struct.pack(f"<{len(args)+1}I", RETURN, *args))
        cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
        run_to(cpu, address, RETURN)
        return list(cpu.mem_read(targets, cpu.reg_read(UC_X86_REG_EAX)))

    checks = 0
    for item in (190, 99, 199):
        row = items[23*item:23*(item+1)]
        reach = row[16] - 16
        assert row[21] == 0 and reach in (6, 14)
        for unit in units:
            if unit[5] & 1 or unit[6] != 2:
                continue
            x, y = unit[:2]
            cpu.mem_write(grid, bytes(raw_map[7:11]) + bytes((0, 255)) * (width * height))
            expected = sorted(i for (tx, ty), i in enemies.items()
                              if (x == tx or y == ty) and abs(x-tx) + abs(y-ty) <= reach)
            assert target_list(0x11e50, x, y, targets, row[16], 0, row[21]) == expected
            for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):
                # sub_252B0 @0x25574 将使用者所在格、方向和射程分别传给 sub_13670。
                line = [(x + n*dx, y + n*dy) for n in range(1, reach+1)]
                expected = [enemies[cell] for cell in line if cell in enemies]
                for tx, ty in (line[0], line[-1]):
                    if 0 <= tx < width and 0 <= ty < height:
                        cpu.mem_write(0x69cd4, struct.pack("<I", 24*tx))
                        cpu.mem_write(0x69ccc, struct.pack("<I", 24*ty))
                        assert target_list(0x13670, tx, ty, targets, x, y, reach, 1) == expected
                        assert struct.unpack("<I", cpu.mem_read(0x69cd4, 4))[0] == 24*tx
                        assert struct.unpack("<I", cpu.mem_read(0x69ccc, 4))[0] == 24*ty
                        checks += 1
    assert cpu.mem_read(ACTORS, len(actors)) == actors and cpu.mem_read(0x6039c, 4) == before_rng
    print(f"FDPS.EXE 0x11e50/0x13670: 3 axial items, {checks} directional target lists match in near-to-far order")


def verify_recorded_quake_rays(image, items, enemies, install, fixture, states):
    # 从原版选格、作用列表和实际摄像机位置复核命中及浮字登记。此存档内的目标全部幸存。
    actors = decode_save(fixture)[0x12a3:0x12a3+52*80]
    raw_map = dict(iter_resources(install / "FIELD1.VFS", ".MPL"))["FIELD1.VFS/M270.MPL"]
    targets, grid = STACK+0x100, STACK+0x2000
    for name, state in states.items():
        cpu = field_item_machine(image, items, actors)
        cpu.mem_map(0x410000, 0x1000)
        cpu.mem_write(0x410000, bytes(enemies))
        cpu.mem_write(0x63fd4, struct.pack("<I", 0x410000))
        cpu.mem_write(0x60144, struct.pack("<I", grid))
        cpu.mem_write(grid, bytes(raw_map[7:11]))
        caster, slot = state["caster"], state["slot"]
        item = actors[80*caster+11+2*slot]
        assert name == f"ITEM{item}"
        row = items[23*item:23*(item+1)]
        x, y = state["cell"]
        cpu.mem_write(0x69cd4, struct.pack("<I", 24*x))
        cpu.mem_write(0x69ccc, struct.pack("<I", 24*y))
        cx, cy = state["camera"]
        cpu.mem_write(0x69ce0, struct.pack("<ii", cy*24, cx*24))

        def call(address, *args):
            cpu.mem_write(STACK+0xff00, struct.pack(f"<{len(args)+1}I", RETURN, *args))
            cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
            run_to(cpu, address, RETURN)
            return cpu.reg_read(UC_X86_REG_EAX)

        if row[16] < 16:
            count = call(0x109f0, x, y, row[18]+1, targets, row[21])
        else:
            count = call(0x13670, x, y, targets, *actors[80*caster:80*caster+2], row[16]-16, 1)
        assert list(cpu.mem_read(targets,count)) == state["targets"]
        visible = []
        def queue_visible(cpu, _address, _size, _data):
            visible.append(target)
            # 已通过 sub_1F510 的四个边界判断，跳过数字转字符串并执行原函数尾部。
            cpu.reg_write(UC_X86_REG_EIP, 0x1f67f)
        cpu.hook_add(UC_HOOK_CODE, queue_visible, begin=0x1f5d1, end=0x1f5d1)
        cpu.mem_write(0x6039c, struct.pack("<I", item_replay_seed(state)))
        for target, amount in zip(state["targets"], state["amounts"], strict=True):
            assert call(0x28460, target, state["power"]) == amount
            call(0x1f510, amount, 0, target)
        assert visible == state["popup_targets"]
        if row[13] == 4:
            call(0x25cc0, caster, slot)
        call(0x119b0, caster)
        actors = (fixture.parent / (name+"-ACTORS.BIN")).read_bytes()
        assert cpu.mem_read(ACTORS,len(actors)) == actors
    print("FDPS.EXE: 5 original earthquake and ray actions match target order, damage, visible popups and actor tables")


def verify_damage_cursor_modes(image, items, install, fixture):
    # sub_2B4F0 @0x2b4f0 的选格输入。保留原版查格和按键派发，只接管按键来源与屏幕刷新。
    actors = decode_save(fixture)[0x12a3:0x12a3+52*80]
    cpu = field_item_machine(image, items, actors)
    field = install / "FIELD1.VFS"
    mpl = dict(iter_resources(field, ".MPL"))["FIELD1.VFS/M270.MPL"]
    dtl = dict(iter_resources(field, ".DTL"))["FIELD1.VFS/M27.DTL"]
    atr = dict(iter_resources(install / "FIELD2.VFS", ".DAT"))["FIELD2.VFS/ATTR270.DAT"]
    grid, key = STACK+0x2000, STACK+0x100
    width, height = struct.unpack_from("<HH", mpl, 7)
    cpu.mem_write(grid, bytes(mpl[7:11]) + bytes((0, 255)) * (width*height))
    for address, base, content in ((0x69cb0, STACK+0x3000, mpl), (0x69c98, STACK+0x4000, atr),
                                   (0x60148, STACK+0x5000, dtl)):
        cpu.mem_write(address, struct.pack("<I", base))
        cpu.mem_write(base, bytes(content))
    cpu.mem_write(0x60144, struct.pack("<I", grid))
    keys = []

    def keyboard_or_draw(cpu, address, size, context):
        if address == 0x56799:
            cpu.reg_write(UC_X86_REG_EAX, key)
        elif address == 0x30c50:
            cpu.mem_write(key, bytes((keys.pop(0),)))
        sp = cpu.reg_read(UC_X86_REG_ESP)
        ret, = struct.unpack("<I", cpu.mem_read(sp, 4))
        cpu.reg_write(UC_X86_REG_ESP, sp+4)
        cpu.reg_write(UC_X86_REG_EIP, ret)

    for address in (0x56799, 0x30c50, 0x2beb0):
        cpu.hook_add(UC_HOOK_CODE, keyboard_or_draw, begin=address, end=address)
    for item in (12, 34):
        row = items[item*23:(item+1)*23]
        assert row[21] == (4 if item == 12 else 5)
        cpu.mem_write(0x69cd0, struct.pack("<I", row[18]+2))
        for x, y in ((1, 1), tuple(actors[:2])):
            for mark in (0, 255):
                cpu.mem_write(grid+5+2*(x+width*y), bytes((mark,)))
                for confirm in (28, 57):
                    keys[:] = [confirm, 1]
                    cpu.mem_write(0x69cd4, struct.pack("<I", x*24))
                    cpu.mem_write(0x69ccc, struct.pack("<I", y*24))
                    cpu.mem_write(STACK+0xff00, struct.pack("<4I", RETURN, row[21], 0, 0))
                    cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
                    run_to(cpu, 0x2b4f0, RETURN)
                    accepted = item == 12 and mark != 255
                    assert (cpu.reg_read(UC_X86_REG_EAX), keys) == ((1, [1]) if accepted else (0xffffffff, []))
    assert cpu.mem_read(ACTORS, len(actors)) == actors
    print("FDPS.EXE 0x2b4f0: 16 Enter/Space checks on occupied and empty cells match item modes 4 and 5")


def verify_damage_items(image, items, enemies, fixture):
    # 已选定的双目标进入 sub_262A0。单独核对效果派发、伤害、背包和镜头，选区及倒地另行实跑。
    actors = decode_save(fixture)[0x12a3:0x12a3 + 52 * 80]
    targets = (12, 13)
    sources = {1: b"EMG00.SAF", 7: b"EMG00.SAF", 2: b"EMG05.SAF", 8: b"EMG05.SAF",
               3: b"EMG08.SAF", 9: b"EMG08.SAF"}
    count = 0
    for item in range(len(items) // 23):
        effect, power = struct.unpack_from("<Bh", items, 23 * item + 13)
        if effect not in sources and effect not in (4, 10, 30):
            continue
        data = bytearray(actors)
        data[14:16] = bytes((0, item))  # 主角第 3 槽。
        for target, current in zip(targets, (15000, 10)):
            assert data[80 * target + 6] == 0
            struct.pack_into("<HH", data, 80 * target + 64, current, 15000)
        expected = data.copy()
        cpu = field_item_machine(image, items, data)
        cpu.mem_map(0x410000, 0x1000)
        cpu.mem_write(0x410000, bytes(enemies))
        cpu.mem_write(0x63fd4, struct.pack("<I", 0x410000))
        cpu.mem_write(STACK + 0x100, bytes(targets))
        cpu.mem_write(STACK + 0xff00, struct.pack("<5I", RETURN, 0, 2, len(targets), STACK + 0x100))
        seed = 3810069260
        cpu.mem_write(0x6039c, struct.pack("<I", seed))
        cpu.mem_write(0x69ce0, struct.pack("<ii", 288, 72))

        def roll():
            nonlocal seed
            seed = (1103515245 * seed + 12345) & 0xffffffff
            return (seed >> 16) & 32767

        quake = effect in (4, 10)
        offsets = [(72 + roll() % 4 - 2, 288 + roll() % 4 - 2) for _ in range(25)] if quake else []
        numbers = []
        for target in targets:
            damage = power * 9 // 10 + power * (roll() % 100) // 1000
            numbers.append((damage, 0, target))
            at = 80 * target + 64
            current, = struct.unpack_from("<H", data, at)
            struct.pack_into("<H", expected, at, max(0, current - damage))
        calls = []

        def presentation(cpu, address, _size, _data):
            sp = cpu.reg_read(UC_X86_REG_ESP)
            ret, a, b, c, d = struct.unpack("<5I", cpu.mem_read(sp, 20))
            calls.append(address)
            if address == 0x26e00:
                assert (a, bytes(cpu.mem_read(b, a))) == (len(targets), bytes(targets))
                assert bytes(cpu.mem_read(c, 12)).split(b"\0", 1)[0].upper() == sources[effect]
            elif address == 0x2a140:
                assert bytes(cpu.mem_read(b, 10)).split(b"\0", 1)[0].upper() == b"EARQU.WAV"
                cpu.reg_write(UC_X86_REG_EAX, 0x410800)
            elif address == 0x30a00:
                assert (a, b, c, d) == (0x410800, 1, 0xffffffff, 0xffffffff)
            elif address == 0x2beb0:
                y, x = struct.unpack("<ii", cpu.mem_read(0x69ce0, 8))
                assert (x, y) == offsets.pop(0)
            elif address == 0x1f510:
                assert (a, b, c) == numbers.pop(0)
            else:
                assert cpu.mem_read(ACTORS, len(expected)) == expected
            cpu.reg_write(UC_X86_REG_ESP, sp + 4)
            cpu.reg_write(UC_X86_REG_EIP, ret)

        for address in (0x26e00, 0x2a140, 0x30a00, 0x2beb0, 0x1f510, 0x1f340):
            cpu.hook_add(UC_HOOK_CODE, presentation, begin=address, end=address)
        run_to(cpu, 0x262a0, 0x26180)
        head = []
        if quake:
            head = [0x2a140, 0x30a00] + [0x2beb0] * 25
        elif effect in sources:
            head = [0x26e00]
        assert calls == head + [0x1f510] * len(targets) + [0x1f340] and not numbers and not offsets
        if effect <= 4:
            expected[14:24] = expected[16:26]
            expected[24] = 128
        assert cpu.mem_read(ACTORS, len(expected)) == expected
        assert struct.unpack("<I", cpu.mem_read(0x6039c, 4))[0] == seed
        assert struct.unpack("<ii", cpu.mem_read(0x69ce0, 8)) == (288, 72)
        count += 1
    assert count == 34
    print(f"FDPS.EXE 0x262a0: {count} attack items match effect sources, two HP results, RNG and inventory")


def verify(install, fixture, *other_fixtures):
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())["installation"]
    for name in ("FDPS.EXE", "MISC.VFS"):
        assert sha256((install / name).read_bytes()).hexdigest() == identity[name]["sha256"]
    _, objects, _, raw, fixups = read_model((install / "FDPS.EXE").read_bytes())
    image = relocate(raw, fixups, {obj.index: obj.relbase for obj in objects})
    # initrandnext @0x42cf2 返回原版 Watcom rand 使用的状态字。
    assert image[0x42cf2:0x42cf8] == bytes.fromhex("b8 9c 03 06 00 c3")
    plain = decode_save(fixture)
    assert plain[0x30c3:0x30c6] == bytes((3, 52, 27))
    initial = plain[0x12a3:0x12a3+80]
    cpu = machine(image, initial, 27, 1)
    tables = dict(iter_resources(install / "MISC.VFS", ".DAT"))
    item_table = tables["MISC.VFS/ITEM.DAT"]
    seeds = {}
    for seed in range(2000):
        following = (1103515245 * seed + 12345) & 0xffffffff
        seeds.setdefault(((following >> 16) & 32767) % 100, (seed, following))
    assert len(seeds) == 100
    total = 0
    for item in (183, 184, 185):
        effect, power = struct.unpack_from("<Bh", item_table, 23 * item + 13)
        assert effect == 12 and power > 0
        for current, maximum in ((1, 269), (268, 269), (269, 269), (65534, 65535)):
            for roll, (seed, following) in seeds.items():
                unit = bytearray(initial)
                struct.pack_into("<HH", unit, 68, current, maximum)
                cpu.mem_write(ACTORS, bytes(unit))
                cpu.mem_write(0x6039c, struct.pack("<I", seed))
                cpu.mem_write(STACK + 0xff00, struct.pack("<III", RETURN, 0, power))
                cpu.reg_write(UC_X86_REG_ESP, STACK + 0xff00)
                run_to(cpu, 0x275a0, RETURN)
                amount = 9 * power // 10 + power * roll // 1000
                struct.pack_into("<H", unit, 68, min(maximum, current + amount))
                assert cpu.reg_read(UC_X86_REG_EAX) == amount and cpu.mem_read(ACTORS, 80) == unit
                assert struct.unpack("<I", cpu.mem_read(0x6039c, 4))[0] == following
                total += 1
    print(f"FDPS.EXE 0x275a0: {total} MP recovery checks passed (3 items, 100 rolls, 4 target states)")
    verify_story_choices(image, item_table, fixture)
    verify_damage_rays(image, item_table, install, fixture)
    verify_damage_cursor_modes(image, item_table, install, fixture)
    verify_damage_items(image, item_table, tables["MISC.VFS/ENEMYDAT.DAT"], fixture)
    for recorded in (fixture, *other_fixtures):
        report = json.loads((recorded.parent / "report.json").read_bytes())
        if report["case"] == "field-quake-rays":
            assert report["passed"] and report["fixture"]["sha256"] == sha256(recorded.read_bytes()).hexdigest()
            verify_recorded_quake_rays(image, item_table, tables["MISC.VFS/ENEMYDAT.DAT"], install, recorded, report["states"])
        else:
            verify_action_order(image, item_table, tables["MISC.VFS/ENEMYDAT.DAT"], recorded)


if __name__ == "__main__":
    verify(*(Path(value).resolve(strict=True) for value in sys.argv[1:]))
