"""从已核验的事件档补验第 5–7、20–28 关的入队、阵营、增援和物品分支。

10c50 在两种初值上构造模板。占格、最近空格和同距次序另按原版 10c50/145cd 计算。
回调只按原始调度表推进，不执行期间的 AI，也不要求随机战斗以相同状态结束。
"""
import argparse
from functools import partial
import json
from pathlib import Path
import struct

from fd2_opening_evidence import ORIGINAL, TEMPLATE_UNWRITTEN, sha
from fd2_original_cpu import checked_image
from fd2_save_checks import decode_save
from fd2_stage_settlement import paired_result
from fd2_transition_oracle import SLOT_BASE, nearest
from original_reference import load_json
from run_original_comparison import archive_entry
from run_original_end_turn import META, STRIDE, UNITS
from verify_fd2_archived_events import group_indices
from verify_fd2_event_checkpoints import replay
from verify_fd2_opening_records import checked_templates


def original_ignored(image, original, code, actor, flags):
    """原版 51b91 事件表。核对实际读取的阵营和事件字节，无栈外写入，只替代栈检查。"""
    from unicorn import UC_HOOK_MEM_WRITE, UC_HOOK_MEM_READ
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    from fd2_original_cpu import with_stack_check_stub
    addresses = {26: 0x34cf1, 59: 0x35997, 60: 0x359cb, 61: 0x35a0d, 62: 0x35bee,
                 65: 0x35cf1, 69: 0x35e0e, 75: 0x35fcf}
    start, = struct.unpack_from("<I", image, 0x51b91+code*4)
    if start != addresses[code] or actor >= original[META+1]:
        raise ValueError("unverified dispatch")
    cpu = with_stack_check_stub(image)
    stack, stop, active, events = 0x88000, 0x81000, 0x90000, 0x93000
    cpu.mem_write(0x53a45, struct.pack("<I", active))
    cpu.mem_write(0x53ad5, struct.pack("<I", events))
    cpu.mem_write(active, original[UNITS:UNITS+original[META+1]*STRIDE])
    cpu.mem_write(events, original[0x30a3:META])
    cpu.mem_write(stack, struct.pack("<II", stop, actor))
    cpu.reg_write(UC_X86_REG_ESP, stack)
    reads, writes = [], []

    def memory(c, access, address, size, value, log):
        if not stack-128 <= address < stack+8:
            log.append((address, size))

    cpu.hook_add(UC_HOOK_MEM_WRITE, memory, writes)
    cpu.hook_add(UC_HOOK_MEM_READ, memory, reads)
    cpu.emu_start(start, stop, count=100)
    checks = [(events+i, 1) for i in flags]
    if code in (26, 59, 60, 69, 75):
        checks.insert(0, (active+actor*STRIDE+6, 1))
    if (cpu.reg_read(UC_X86_REG_EIP) != stop or writes or not checks or
            [(a, n) for a, n in reads if active <= a < events+32] != checks):
        raise AssertionError(f"action {code} read another condition or wrote outside stack: {reads}, {writes}")
    return dict(address=hex(start), actor=actor, side=original[UNITS+actor*STRIDE+6],
                reads=reads, non_stack_writes=writes)


def wrong_side(probe, path, image):
    original = decode_save(path)
    enemy = UNITS+9*STRIDE
    if (original[META:META+3] != bytes((10, 34, 6)) or original[0x30b3] or
            original[enemy+5] & 1 or original[enemy+6] or not any(original[enemy+64:enemy+66])):
        raise ValueError("wrong actor or gate already set")
    event, = replay(probe, path, [(26, 9, 255, 0)])
    if (event["leaves"] or event["draws"] or event["appended"] or event["before"] != event["after"]):
        raise AssertionError("enemy opened gate or changed state")
    return dict(input=sha(path), actor=9, side=0, unchanged=True, binding=event["binding"],
                original=original_ignored(image, original, 26, 9, ()))


def late_ignored(image, probe, directory):
    """只验证已生效的完成位、错误阵营和未满足的前置条件，原档、实测后续档均不作修改。"""
    from audit_fd2_checkpoints import recording
    from original_reference import REFERENCE, load_json
    reference = load_json(REFERENCE)
    results = []
    for stage, code, name, filename, actor, side, flags in (
            (25, 59, "opcode59-chapter26", "fixture.sav", 16, 0, {}),
            (25, 60, "opcode60-chapter26", "fixture.sav", 16, 0, {}),
            (25, 61, "opcode61-with-key", "after.SAV", 0, 2, {12: 1}),
            (26, 62, "opcode62-63-chapter27", "turn-002.SAV", 0, 2, {17: 1}),
            (27, 65, "opcode65-66", "after.SAV", 0, 2, {16: 1}),
            (27, 69, "opcode69", "fixture.sav", 20, 0, {}),
            (27, 69, "opcode67-68", "fixture.sav", 3, 2, {17: 0, 18: 0}),
            (27, 69, "opcode69", "after.SAV", 3, 2, {17: 1}),
            (28, 75, "chapter29-cell-75-schedule", "fixture.sav", 20, 0, {}),
            (28, 75, "chapter29-cell-75-schedule", "after.SAV", 0, 2, {17: 4})):
        source = directory/name
        receipt = recording(source, reference)
        path = source/filename
        digest = sha(path)
        if (receipt["issues"] or receipt["stage"] != stage or
                not (filename == "fixture.sav" and receipt["fixture_sha256"] == digest or
                     any(s["file"] == filename and s["sha256"] == digest for s in receipt["saves"]))):
            raise ValueError(f"unverified action {code} source")
        original = decode_save(path)
        pos = UNITS+actor*STRIDE
        if (original[META+2] != stage or original[pos+5] & 1 or original[pos+6] != side or
                not any(original[pos+64:pos+66]) or any(original[0x30a3+i] != v for i, v in flags.items())):
            raise ValueError(f"action {code} precondition changed")
        evidence = original_ignored(image, original, code, actor, flags)
        event, = replay(probe, path, [(code, actor, 255, 0)])
        if event["leaves"] or event["draws"] or event["appended"] or event["before"] != event["after"]:
            raise AssertionError(f"unexpected effect of action {code} in {name}/{filename}")
        results.append(dict(binding=event["binding"], source=name, file=filename, input=digest,
                            manifest=receipt["manifest_sha256"], flags=flags, original=evidence, unchanged=True))
    return results


def reinforcements(probe, image, field, path):
    initial = decode_save(path)
    if (initial[META:META+3] != bytes((4, 33, 7)) or
            initial[3:21] != bytes(n for turn in range(2, 8) for n in (turn, 27, 0))):
        raise ValueError("wrong checkpoint or schedule")
    size = struct.unpack_from("<HH", archive_entry(field, 21))
    metadata, places = archive_entry(field, 22), archive_entry(field, 23)
    occupied = {tuple(initial[i:i+2]) for i in range(UNITS, UNITS+33*STRIDE, STRIDE) if not initial[i+5] & 1}
    seen, points = set(), []
    events = replay(probe, path, [(27, 0, 255, 0)] + [(27, 0, 255, 1)]*3)
    for turn, event in enumerate(events, 4):
        old, new = event["before"], event["after"]
        group = group_indices(metadata, [turn])
        if (old["turn"] != turn or len(group) != 2 or seen.intersection(group) or
                len(event["appended"]) != 2 or len(new["units"]) != 33+2*(turn-3) or
                event["leaves"] != [["pan", 8], ["delay_ms", 100], ["delay_ms", 100]] or
                any(old[k] != new[k] for k in ("events", "schedule", "turn", "stage", "roster")) or
                any(old[k] != new[k][:-2] for k in ("units", "inventory"))):
            raise AssertionError("wrong trigger, missing or duplicate group or changed original actors")
        seen.update(group)
        trials = checked_templates(image, metadata, places, group)
        cells = []
        for index, record, (trial, omitted) in zip(group, event["appended"], trials):
            start = 131+26*index
            unit = bytes.fromhex(record)
            expected = bytearray(trial["record"])
            expected[:2] = bytes(nearest(expected[:2], size, occupied))
            if (initial[start:start+26] != metadata[start:start+26] or len(unit) != STRIDE or
                    omitted != TEMPLATE_UNWRITTEN or
                    any(unit[i] != expected[i] for i in range(STRIDE) if i != 2 and i not in omitted)):
                raise AssertionError(f"changed template or wrong placement on turn {turn}, index {index}")
            occupied.add(tuple(unit[:2]))
            cells.append(list(unit[:2]))
        points.append(dict(turn=turn, templates=group, cells=cells, actors=len(new["units"])))
    return dict(input=sha(path), events=points, ignored_offsets=[2, *sorted(TEMPLATE_UNWRITTEN)])

def middle_waves(probe, image, field, path, stage):
    """只推进实窗未覆盖的连续回调，独立检查组号、落点和图像编号。"""
    if stage == 20:
        code, start, first = 47, 4, 79
        waves = [(4, 2, 4), (6, 3, 4)]
        leaves = [["delay_ticks", 1]] + [v for x in (0, 28, 28, 0)
                                         for v in (["pan", x], ["delay_ticks", 8])]
    elif stage == 23:
        code, start, first = 54, 3, 28
        waves = [(4, 4, 12), (7, 7, 16)]
        leaves = [v for x in (0, 0, 26, 26) for v in (["pan", x], ["delay_ms", 400])]
    elif stage == 25:
        code, start, first = 57, 3, 60
        waves = [(turn, turn, 3) for turn in (4, 6, 8, 10, 12, 15, 16, 17)]
        leaves = [["pan", 9], ["delay_ms", 400]]
    else:
        raise ValueError("unsupported reinforcement stage")
    initial = decode_save(path)
    grid, metadata, places = (archive_entry(field, 3*stage+i) for i in range(3))
    if initial[META:META+3] != bytes((start, first, stage)) or initial[:len(metadata)] != metadata:
        raise ValueError("wrong checkpoint or changed turn schedule and templates")
    due = [list(metadata[i:i+3]) for i in range(3, 51, 3) if start <= metadata[i] <= waves[-1][0]]
    if due != [[turn, code, 0] for turn, _, _ in waves]:
        raise ValueError("not consecutive scheduled events")
    turns = [start]+[turn for turn, _, _ in waves]
    calls = [(code, 0, 255, b-a) for a, b in zip(turns, turns[1:])]
    size = struct.unpack_from("<HH", grid)
    occupied = {tuple(initial[i:i+2]) for i in range(UNITS, UNITS+first*STRIDE, STRIDE)
                if not initial[i+5] & 1}
    ids = list(dict.fromkeys(initial[UNITS+7:UNITS+first*STRIDE:STRIDE]))
    points = []
    for (turn, group, count), event in zip(waves, replay(probe, path, calls), strict=True):
        old, new = event["before"], event["after"]
        indices = group_indices(metadata, [group])
        if (old["turn"] != turn or len(indices) != count or len(event["appended"]) != count or
                event["leaves"] != leaves or event["draws"] or len(new["units"]) != first+count or
                any(old[k] != new[k] for k in ("events", "schedule", "turn", "stage", "roster")) or
                any(old[k] != new[k][:-count] for k in ("units", "inventory"))):
            raise AssertionError(f"wrong callbacks or changed original actors at stage {stage}, turn {turn}")
        trials = checked_templates(image, metadata, places, indices)
        cells = []
        for index, record, (trial, omitted) in zip(indices, event["appended"], trials, strict=True):
            unit = bytes.fromhex(record)
            expected = bytearray(trial["record"])
            expected[:2] = bytes(nearest(expected[:2], size, occupied))
            if expected[7] not in ids:
                ids.append(expected[7])
            expected[2] = ids.index(expected[7])
            if (len(unit) != STRIDE or omitted != TEMPLATE_UNWRITTEN or
                    any(unit[i] != expected[i] for i in range(STRIDE) if i not in omitted)):
                raise AssertionError(f"wrong record at stage {stage}, turn {turn}, template {index}")
            occupied.add(tuple(unit[:2]))
            cells.append(list(unit[:3]))
        first += count
        points.append(dict(turn=turn, group=group, templates=indices, xy_cache=cells, count=first,
                           leaves=event["leaves"]))
    return dict(stage=stage, input=sha(path), code=code, events=points, ignored_offsets=sorted(TEMPLATE_UNWRITTEN))


def recruit_template(image, field):
    metadata = archive_entry(field, 16)
    group = group_indices(metadata, [3])
    (trial, omitted), = checked_templates(image, metadata, archive_entry(field, 17), group)
    if group != [39] or omitted != TEMPLATE_UNWRITTEN or trial["record"][7] != 13:
        raise ValueError("unverified stage 5 recruit")
    return trial["record"], omitted


def check_recruit_save(path, pair, template):
    """第 5 关动作 23 只容许原指令未写的新增成员列不同。"""
    if (pair["case"] not in ("opcode23-early-chapter6", "opcode23-late-chapter6") or
            pair["phase"] != "settle" or pair["roster"] != 9 or sha(path) != pair["comparison"]):
        raise ValueError("wrong recruitment handoff")
    expected, omitted = template
    r = load_json(path)
    start = SLOT_BASE+8*STRIDE
    cells = []
    for kind in ("original", "sdl"):
        data = decode_save(Path(r[kind]["directory"])/"hotel.SAV")
        record = data[start:start+STRIDE]
        if (any(record[i] != expected[i] for i in range(4, STRIDE) if i not in omitted) or
                kind == "sdl" and any(record[i] for i in omitted)):
            raise AssertionError("wrong record after recruitment")
        cells.append(list(record[:4]))
    offsets = [int(row[0], 16) for row in r["differences"]["hotel.SAV"]]
    if cells[0] != cells[1] or any(i-start not in omitted and i < 0x59c7 for i in offsets):
        raise AssertionError("unexplained hotel mismatch")
    return dict(comparison=pair["comparison"], position_cache_direction=cells[0],
                unwritten=sum(i < 0x59c7 for i in offsets), checksum=sum(i >= 0x59c7 for i in offsets))


def recruit(image, field, reports):
    template = recruit_template(image, field)
    results = {}
    for path in reports:
        pair = paired_result(path)
        case = pair["case"]
        if pair["phase"] != "settle" or pair["roster"] != 9 or case in results:
            raise ValueError("wrong hotel save or duplicate case")
        results[case] = check_recruit_save(path, pair, template)
    if set(results) != {"opcode23-early-chapter6", "opcode23-late-chapter6"}:
        raise ValueError("need both variants of action 23")
    return results


def item89(image, probe, path):
    """35123 在调用者非零或背包满时直接返回。两条路径均不访问事件位 16。"""
    import subprocess
    from unicorn import UC_HOOK_MEM_READ, UC_HOOK_MEM_WRITE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    from fd2_original_cpu import with_stack_check_stub
    from verify_fd2_event_checkpoints import snapshot
    from verify_fd2_event_cells import STACK, STOP

    start, = struct.unpack_from("<I", image, 0x51b91+8*4)
    initial, digest = decode_save(path), sha(path)
    if (start != 0x35123 or initial[META:META+3] != bytes((1, 59, 12)) or initial[0x30b3] or
            initial[UNITS+STRIDE+5:UNITS+STRIDE+7] != bytes((0, 2))):
        raise ValueError("unexpected item 89 fixture or callback")
    result = []
    for caller in (1, 0):
        state = bytearray(initial)
        if caller:
            event, = replay(probe, path, [(8, caller, 255, 0)])
        else:
            for offset in range(UNITS+10, UNITS+26, 2):
                state[offset] &= 127
            if state == initial:
                raise ValueError("expected space for item 89")
            lines = subprocess.check_output([str(probe), str(path), "--full-8"], cwd=ORIGINAL.parent,
                                            timeout=30).splitlines()
            event, = [json.loads(line[6:]) for line in lines if line.startswith(b"EVENT ")]
        before = snapshot(state)
        if (event["binding"] != "stage.012.action.008" or event["before"] != before or
                event["after"] != before or event["leaves"] or event["appended"] or event["draws"]):
            raise AssertionError("unexpected SDL item 89 grant")
        cpu = with_stack_check_stub(image)
        active, flags = 0x90000, 0x93000
        cpu.mem_write(0x53a45, struct.pack("<I", active))
        cpu.mem_write(0x53ad5, struct.pack("<I", flags))
        cpu.mem_write(active, bytes(state[UNITS:UNITS+59*STRIDE]))
        cpu.mem_write(flags, bytes(state[0x30a3:META]))
        cpu.mem_write(STACK, struct.pack("<II", STOP, caller))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        reads, writes = [], []

        def trace(cpu, access, address, size, value, log):
            if not STACK-256 <= address < STACK+8:
                log.append(address)

        cpu.hook_add(UC_HOOK_MEM_READ, trace, reads)
        cpu.hook_add(UC_HOOK_MEM_WRITE, trace, writes)
        cpu.emu_start(start, STOP, count=1000)
        slots = sorted({a-active for a in reads if active <= a < active+STRIDE})
        if (cpu.reg_read(UC_X86_REG_EIP) != STOP or writes or flags+16 in reads or
                slots != ([] if caller else list(range(10, 26, 2)))):
            raise AssertionError(f"unexpected item 89 reads or writes: {reads}, {writes}")
        result.append(dict(caller=caller, full=not caller, inventory=before["inventory"][0],
                           unchanged=True, slots=slots, non_stack_writes=writes))
    if sha(path) != digest:
        raise AssertionError("fixture changed")
    return dict(input=digest, address=hex(start), cases=result)


def flat_segments(cpu):
    # 1b8e7 调用 Watcom memmove @0x3771c，重载 ES 后栈仍须保持 32 位。
    from unicorn.x86_const import UC_X86_REG_CS, UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_GDTR, UC_X86_REG_SS
    gdt = 0x80000
    segments = struct.pack("<3Q", 0, 0x00cf9a000000ffff, 0x00cf92000000ffff)
    cpu.mem_write(gdt, segments)
    cpu.reg_write(UC_X86_REG_GDTR, (0, gdt, len(segments)-1, 0))
    cpu.reg_write(UC_X86_REG_CS, 8)
    for reg in (UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS):
        cpu.reg_write(reg, 16)


def book_original(image, state, grid, meta, attrs, mode):
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import (UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP)
    from fd2_original_cpu import with_stack_check_stub
    from verify_fd2_event_cells import STACK, STOP, load_map
    cpu = with_stack_check_stub(image)
    flat_segments(cpu)
    width, height = load_map(cpu, grid, meta, attrs)
    if (width, height) != (46, 45) or struct.unpack_from("<BH", meta, 116) != (0, 92):
        raise ValueError("unexpected book metadata")
    cpu.mem_write(STACK, struct.pack("<II", STOP, 0x90000))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    cpu.emu_start(0x4df4c, STOP, count=100000)
    if cpu.reg_read(UC_X86_REG_EIP) != STOP:
        raise ValueError("grid setup failed")
    x, y, active, flags = 23, 17, 0x9d000, 0x9e000
    hero = bytearray(state[UNITS:UNITS+STRIDE])
    hero[:2] = bytes((x, y))
    if mode >= 3:
        for i in range(10, 26, 2):
            hero[i] &= 127
    cpu.mem_write(active, bytes(hero))
    cpu.mem_write(0x53a45, struct.pack("<I", active))
    cpu.mem_write(0x53ad5, struct.pack("<I", flags))
    cpu.mem_write(flags, bytes(state[0x30a3:META]))
    cpu.mem_write(0x53ab1, struct.pack("<II", x, y))
    trace = []

    def present(c, address, length, _):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, a, b = struct.unpack("<III", c.mem_read(sp, 12))
        value = 0
        if address == 0x15f84:
            trace.append(b)
        elif address == 0x19953:
            first = trace[-1] == 421
            value = int(not first or mode != 1)
            c.mem_write(0x53c57, struct.pack("<I", int(mode == (0 if first else 3))))
        elif address == 0x1b932:
            value = int(mode == 5)
            c.mem_write(0x53c57, bytes(4))
            trace.append(0 if value else -1)
        c.reg_write(UC_X86_REG_EAX, value)
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for va in (0x15f84, 0x1956b, 0x16559, 0x16c57, 0x196cb, 0x3790a, 0x19953, 0x197e5, 0x1b932, 0x4e381, 0x25b45):
        cpu.hook_add(UC_HOOK_CODE, present, begin=va, end=va)
    for attempt in range(2 if mode == 2 else 1):
        cpu.mem_write(STACK, struct.pack("<II", STOP, 0))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        cpu.emu_start(0x190ac, STOP, count=500000)
        if cpu.reg_read(UC_X86_REG_EIP) != STOP:
            raise AssertionError("chest routine did not return")
    return dict(trace=trace, bag=list(cpu.mem_read(active+10, 16)), flags=list(cpu.mem_read(flags, 32)),
                item=int.from_bytes(cpu.mem_read(0x9b000+117, 2), "little"),
                tile=int.from_bytes(cpu.mem_read(0x90004+4*(width*y+x), 4), "little"))


def book_cases(image, probe, pair):
    """190ac 的地图查询、物品、完成位和换格都取原指令。窗口、计时、声效与输入使用替身。"""
    import subprocess
    from original_reference import load_json
    evidence = paired_result(pair)
    if (evidence["case"] != "stage15-recruit" or evidence["phase"] != "entry" or
            evidence["details"]["unresolved"]):
        raise ValueError("expected stage 16 with member 18")
    source = Path(load_json(pair)["original"]["directory"])/evidence["file"]
    state = decode_save(source)
    data = (ORIGINAL/"FDFIELD.DAT").read_bytes()
    grid, meta = archive_entry(data, 48), archive_entry(data, 49)
    attrs = archive_entry((ORIGINAL/"FDSHAP.DAT").read_bytes(), 33)
    results = []
    for mode, branch in enumerate(("no", "cancel", "take_and_repeat", "decline_swap", "cancel_slot", "swap")):
        expected = book_original(image, state, grid, meta, attrs, mode)
        raw = subprocess.check_output([str(probe), str(source), "--book", str(mode)],
                                      cwd=ORIGINAL.parent, timeout=30)
        actual, = [json.loads(line[5:]) for line in raw.splitlines() if line.startswith(b"BOOK ")]
        if expected != actual or (mode == 2 and expected["trace"] != [421, 422]):
            raise AssertionError(f"{branch} chest: {expected} vs {actual}")
        results.append(dict(branch=branch, **expected))
    if sha(source) != evidence["output"]:
        raise AssertionError("entry changed")
    return dict(comparison=evidence["comparison"], input=evidence["output"], cases=results)


def full_reward(image, probe, path, action):
    """352ca、35346、355f0、35730 → 1aa1d。保留物品读写，动作 55 以击退为交锋返回条件。"""
    import subprocess
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP
    from fd2_original_cpu import with_stack_check_stub
    from verify_fd2_event_checkpoints import snapshot
    from verify_fd2_event_cells import STACK, STOP
    address, offset, item, shape, raw, unit, first, last = {
        39: (0x352ca, 0x52742, 211, (8, 78, 14), 74, 102, [], 11),
        41: (0x35346, 0x52745, 213, (5, 52, 16), 16, 123, ["TEXT 3"], 4),
        51: (0x355f0, 0x52748, 101, (8, 79, 21), 16, 124, [], 3),
        55: (0x35730, 0x5274b, 11, (1, 62, 24), 17, 104, ["TEXT 0", "REFRESH 1"], None),
    }[action]
    start, = struct.unpack_from("<I", image, 0x51b91+action*4)
    digest, state = sha(path), bytearray(decode_save(path))
    target = UNITS+raw*STRIDE
    if (start != address or image[offset:offset+3] != bytes((0, item, 0)) or
            state[META:META+3] != bytes(shape) or state[target+5:target+8] != bytes((4, action == 55, unit))):
        raise ValueError(f"unexpected item {item} input")
    size = STRIDE*shape[1]
    if action == 55:
        if state[0x30a3] or state[target+64:target+66] != b"\x01\x00":
            raise ValueError("unexpected exchange state")
    else:
        state[target+5] = 1
        state[target+64:target+66] = bytes(2)
    for i in range(UNITS+10, UNITS+26, 2):
        state[i] &= 127
    active = 0x90000
    results = []
    for mode, branch in enumerate(("no", "cancel", "cancel_slot", "replace")):
        cpu = with_stack_check_stub(image)
        flat_segments(cpu)
        cpu.mem_write(0x53a45, struct.pack("<I", active))
        cpu.mem_write(active, bytes(state[UNITS:UNITS+size]))
        if action == 55:
            cpu.mem_write(0x53ad5, struct.pack("<I", 0x94000))
            cpu.mem_write(0x94000, bytes(state[0x30a3:META]))
            cpu.mem_write(0x53ec8, struct.pack("<I", 1234))
        cpu.mem_write(STACK, struct.pack("<II", STOP, 0))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        trace = []
        exchange = []

        def present(c, address, size, data):
            sp = c.reg_read(UC_X86_REG_ESP)
            ret, _, fragment = struct.unpack("<III", c.mem_read(sp, 12))
            value = 0
            if address == 0x15f84:
                trace.append(f"TEXT {fragment}")
            elif address == 0x2e2b0:
                if c.mem_read(sp+4, 8) != struct.pack("<II", 17, 0):
                    raise AssertionError("wrong scripted exchange")
                exchange.append("exchange")
                c.mem_write(active+raw*STRIDE+64, bytes(2))
            elif address == 0x1db65:
                exchange.append("finalize")
                c.mem_write(active+raw*STRIDE+5, b"\x01")
            elif address in (0x12263, 0x11cac):
                if c.mem_read(0x94000, 1) != b"\x01":
                    raise AssertionError("reward flag not set before refresh")
                exchange.append("cells" if address == 0x12263 else "map")
                if address == 0x11cac:
                    trace.append(f"REFRESH {struct.unpack('<I', c.mem_read(sp+4, 4))[0]}")
            elif address == 0x19953:
                value = int(mode != 1)
                c.mem_write(0x53c57, struct.pack("<I", int(mode == 0)))
            elif address == 0x1b932:
                value = int(mode == 3)
                c.mem_write(0x53c57, bytes(4))
                trace.append(f"SLOT {0 if value else -1}")
            c.reg_write(UC_X86_REG_EAX, value)
            c.reg_write(UC_X86_REG_EIP, ret)
            c.reg_write(UC_X86_REG_ESP, sp+4)

        stubs = (0x15f84, 0x1956b, 0x16559, 0x16c57, 0x196cb, 0x3790a, 0x19953, 0x197e5, 0x1b932, 0x4e381)
        if action == 55:
            stubs += (0x2e2b0, 0x1db65, 0x12263, 0x11cac)
        for va in stubs:
            cpu.hook_add(UC_HOOK_CODE, present, begin=va, end=va)
        cpu.emu_start(start, STOP, count=10000)
        changed = state.copy()
        changed[UNITS:UNITS+size] = cpu.mem_read(active, size)
        baseline = state.copy()
        if action == 55:
            if exchange != ["exchange", "finalize", "cells", "map"] or any(cpu.mem_read(0x53ec8, 4)):
                raise AssertionError("missing exchange or contribution reset")
            changed[0x30a3:META] = cpu.mem_read(0x94000, META-0x30a3)
            baseline[0x30a3] = baseline[target+5] = 1
            baseline[target+64:target+66] = bytes(2)
        if (cpu.reg_read(UC_X86_REG_EIP) != STOP or trace[:len(first)+2] != first+["TEXT 432", "TEXT 433"] or
                last is not None and trace[-1:] != [f"TEXT {last}"] or (mode != 3 and changed != baseline) or
                (mode == 3 and changed[UNITS+24:UNITS+26] != bytes((0, item)))):
            raise AssertionError(f"unexpected original item {item} response: {branch}, {trace}")
        out = subprocess.check_output([str(probe), str(path), f"--full-{action}", str(mode)],
                                      cwd=ORIGINAL.parent, timeout=30).decode("ascii").splitlines()
        actual = [line for line in out if line.startswith(("TEXT ", "SLOT ", "REFRESH "))]
        before, = [json.loads(line[7:]) for line in out if line.startswith("BEFORE ")]
        after, = [json.loads(line[6:]) for line in out if line.startswith("AFTER ")]
        if trace != actual or before != snapshot(state) or after != snapshot(changed):
            raise AssertionError(f"item {item} {branch}: {trace} vs {actual}, {after['inventory'][0]}")
        results.append(dict(branch=branch, trace=trace, before=before["inventory"][0], after=after["inventory"][0]))
    if sha(path) != digest:
        raise AssertionError("fixture changed")
    return dict(input=digest, address=hex(start), cases=results)


def exchange55(image, probe, path, receipt):
    """35730 的三条无奖励出口。原指令执行调用人、完成位、隐藏位判断，交锋只限定存活。"""
    import subprocess
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    from fd2_original_cpu import with_stack_check_stub
    from verify_fd2_event_cells import STACK, STOP
    from verify_fd2_event_checkpoints import snapshot

    after = path.with_name("after.SAV")
    if not any(s["file"] == after.name and s["sha256"] == sha(after) for s in receipt["saves"]):
        raise ValueError("unverified exchange completion")
    start, = struct.unpack_from("<I", image, 0x51b91+55*4)
    if start != 0x35730:
        raise ValueError("unexpected action 55 callback")
    active, flags = 0x90000, 0x94000
    results = []
    for branch, source, actor in (("other", path, 1), ("repeat", after, 0), ("survive", path, 0)):
        data = bytearray(decode_save(source))
        digest = sha(source)
        enemy = UNITS+17*STRIDE
        repeat = branch == "repeat"
        if (data[META:META+3] != bytes((2 if repeat else 1, 62, 24)) or data[0x30a3] != repeat or
                data[enemy+5:enemy+8] != bytes((1 if repeat else 4, 1, 104)) or
                data[enemy+64:enemy+66] != bytes((int(not repeat), 0))):
            raise ValueError("unexpected exchange prerequisites")
        if branch == "survive":
            data[enemy+64:enemy+66] = data[enemy+66:enemy+68]
        cpu = with_stack_check_stub(image)
        flat_segments(cpu)
        units = bytes(data[UNITS:UNITS+STRIDE*62])
        events = bytes(data[0x30a3:META])
        cpu.mem_write(0x53a45, struct.pack("<I", active))
        cpu.mem_write(active, units)
        cpu.mem_write(0x53ad5, struct.pack("<I", flags))
        cpu.mem_write(flags, events)
        cpu.mem_write(0x53ec8, struct.pack("<I", 1234))
        cpu.mem_write(STACK, struct.pack("<II", STOP, actor))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        trace = []

        def boundary(c, address, size, user):
            sp = c.reg_read(UC_X86_REG_ESP)
            ret, a, b = struct.unpack("<III", c.mem_read(sp, 12))
            if address == 0x15f84:
                trace.append(["story", b])
            elif address == 0x2e2b0:
                trace.append(["exchange", a, b])
            elif address == 0x1db65:
                trace.append(["finalize"])
            else:
                raise AssertionError("unexpected reward after exchange")
            c.reg_write(UC_X86_REG_EIP, ret)
            c.reg_write(UC_X86_REG_ESP, sp+4)

        for va in (0x15f84, 0x2e2b0, 0x1db65, 0x12263, 0x11cac, 0x1aa1d):
            cpu.hook_add(UC_HOOK_CODE, boundary, begin=va, end=va)
        cpu.emu_start(start, STOP, count=10000)
        expected = [["story", 0], ["exchange", 17, 0], ["finalize"]] if branch == "survive" else []
        if (cpu.reg_read(UC_X86_REG_EIP) != STOP or trace != expected or any(cpu.mem_read(0x53ec8, 4)) or
                cpu.mem_read(active, len(units)) != units or cpu.mem_read(flags, len(events)) != events):
            raise AssertionError("unexpected original exchange result")
        out = subprocess.check_output([str(probe), str(source), "--exchange-55", branch],
                                      cwd=ORIGINAL.parent, timeout=30).decode("ascii").splitlines()
        event, = [json.loads(line[6:]) for line in out if line.startswith("EVENT ")]
        before, measured = event["before"], event["after"]
        unchanged = snapshot(data)
        hp = measured["units"][17][4]
        if branch == "survive":
            if not 0 < hp < unchanged["units"][17][4] or not event["draws"]:
                raise AssertionError("missing nonlethal exchange")
            unchanged["units"][17][4] = hp
        elif event["draws"]:
            raise AssertionError("unexpected RNG consumption")
        if (before != snapshot(data) or measured != unchanged or event["leaves"] != expected[:1] or
                event["binding"] != "stage.024.action.055" or sha(source) != digest):
            raise AssertionError("unexpected SDL exchange result")
        results.append(dict(branch=branch, input=digest, trace=trace, draws=event["draws"],
                            hp_before=before["units"][17][4], hp_after=hp, flag=measured["events"][0]))
    return dict(no_reward=results, full=full_reward(image, probe, path, 55),
                scope="35730 gates, clear, loot and inventory. Exchange outcome supplied to original, real SDL combat.")


def original_items20(image, active):
    """240fa 到第二次 15f84。跳过开场布阵和对白，保留查找、计数、搬移与授予。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    from fd2_original_cpu import with_stack_check_stub
    from verify_fd2_event_cells import STACK, STOP
    cpu = with_stack_check_stub(image)
    flat_segments(cpu)
    base = 0x90000
    cpu.mem_write(base, bytes(active))
    cpu.mem_write(0x53a45, struct.pack("<I", base))
    cpu.mem_write(0x53beb, struct.pack("<I", 75))
    cpu.mem_write(STACK, struct.pack("<I", STOP))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    trace = []

    def present(c, address, length, _):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, _, fragment = struct.unpack("<III", c.mem_read(sp, 12))
        if address == 0x15f84:
            trace.append(fragment)
            if len(trace) == 2:
                c.emu_stop()
                return
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for va in (0x233c6, 0x15f84):
        cpu.hook_add(UC_HOOK_CODE, present, begin=va, end=va)
    cpu.emu_start(0x240fa, STOP, count=500000)
    if trace not in ([5, 6], [5, 7]) or cpu.reg_read(UC_X86_REG_EIP) != 0x15f84:
        raise AssertionError(f"unexpected story: {trace}")
    return trace[-1], bytes(cpu.mem_read(base, len(active)))


def gate20_vectors(raw):
    # 同一人重复持有同一物品只算一次，不同人各算一次。索引 16 在搜索范围之外。
    for name, assignments, fragment in (
        ("none", [], 6),
        ("five", [(i, 209+i) for i in range(5)], 6),
        ("six", [(i, 209+i) for i in range(6)], 7),
        ("seven", [(i, 209+i) for i in range(6)]+[(6, 209)], 6),
        ("same_actor", [(i, 209+i) for i in range(5)]+[(0, 209)], 6),
        ("different_actors", [(i, 209) for i in range(6)], 7),
        ("outside", [(i, 209+i) for i in range(5)]+[(16, 214)], 6),
        ("full_leader", [(i+1, 209+i) for i in range(6)], 7),
    ):
        active = bytearray(raw)
        for i in range(17):
            offset = STRIDE*i+10
            active[offset:offset+16] = bytes((0 if name == "full_leader" and i == 0 else 128, 95))*8
        for i, item in assignments:
            pos = next(j for j in range(i*STRIDE+10, i*STRIDE+26, 2) if active[j] & 128)
            active[pos:pos+2] = bytes((0, item))
        yield name, active, fragment


def items20(image, probe, path, route=None, *, common=False):
    import subprocess
    digest = sha(path)
    state = decode_save(path)
    if state[META+1:META+3] != bytes((75, 20)):
        raise ValueError("expected 75 actors in stage 20")

    def bags(data):
        return b"".join(data[base+10:base+26] for base in range(0, len(data), STRIDE))

    results = []
    if route is None:
        vectors = gate20_vectors(state[UNITS:UNITS+75*STRIDE])
    else:
        from fd2_stage_settlement import fixture, quest_items, ROUTES, MATERIAL_HOLDERS
        encoded, controlled = fixture(state, path.read_bytes(), ROUTES[route])
        count = {"stage20-five": 5, "stage20-six": 6}[route]
        active = controlled[UNITS:UNITS+75*STRIDE]
        given = [(raw, 209+i) for i, raw in enumerate(MATERIAL_HOLDERS[:count])]
        if quest_items(active, 75) != given or quest_items(controlled[0x8a3:], controlled[META+9]) != given:
            raise AssertionError("unexpected stage 20 materials")
        vectors = [(route, active, 6 if count == 5 else 7)]
    for name, active, expected in vectors:
        fragment, changed = original_items20(image, active)
        if (fragment != expected or fragment == 6 and changed != active or
                any(i % STRIDE not in range(10, 26) for i, (a, b) in enumerate(zip(active, changed)) if a != b)):
            raise AssertionError(f"unexpected original consumption: {name}, {fragment}")
        supplied = bags(active)[:17*16].hex()
        mode = "--collection20" if common else "--items20"
        output = subprocess.check_output([str(probe), str(path), mode, supplied],
                                         cwd=ORIGINAL.parent, timeout=30)
        if common:
            row, = [line.split() for line in output.splitlines() if line.startswith(b"COLLECTION ")]
            _, payload = row
        else:
            row, = [line.split() for line in output.splitlines() if line.startswith(b"ITEMS ")]
            _, text, payload = row
            if int(text) != fragment:
                raise AssertionError("different story: "+name)
        if bytes.fromhex(payload.decode("ascii")) != bags(changed):
            raise AssertionError("different inventory response: "+name)
        changes = [[i//STRIDE, i%STRIDE, a, b] for i, (a, b) in enumerate(zip(active, changed)) if a != b]
        results.append(dict(branch=name, fragment=fragment, changes=changes, checked_bytes=len(bags(changed))))
        if common:
            results[-1]["original_fragment"] = results[-1].pop("fragment")
        if route:
            from hashlib import sha256
            actual = quest_items(changed, 75)
            if actual != (given if count == 5 else [(0, 100)]):
                raise AssertionError("unexpected recipient or remaining materials")
            results[-1].update(fixture=sha256(encoded).hexdigest(), supplied=given, received=actual)
    if sha(path) != digest:
        raise ValueError("source changed")
    return dict(input=digest, cases=results)


def recruit22(image, probe, path):
    """24754 局部，直接执行 24b14、24bde、回合判定及槽 17 退场。入队只比调用次序与编号。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    from fd2_original_cpu import with_stack_check_stub
    from verify_fd2_event_cells import STACK, STOP
    import subprocess
    digest = sha(path)
    state = decode_save(path)
    if (state[META:META+3] != bytes((15, 42, 22)) or state[META+9] != 21 or
            state[UNITS+10:UNITS+12] != bytes((0, 100)) or state[0x8a3+STRIDE*14+8] != 18):
        raise ValueError("wrong chapter 23 recruitment input")
    active, roster = 0x90000, 0x94000
    results = []
    if image[0x24836:0x24839] != b"\x6a\x0d\xe8":
        raise ValueError("unrecognized original chapter 23 predicate")
    for mode in range(16):
        member13 = bool(mode & 8)
        has_item, mitty, turn = bool(mode & 1), bool(mode & 2), 15 if mode & 4 else 14
        actors = bytearray(state[UNITS:UNITS+42*STRIDE])
        members = bytearray(state[0x8a3:0x8a3+21*STRIDE])
        if not has_item:
            actors[11] = 95
        if member13:
            members[20*STRIDE+8] = 13
        if not mitty:
            del members[14*STRIDE:15*STRIDE]
        cpu = with_stack_check_stub(image)
        cpu.mem_write(active, bytes(actors))
        cpu.mem_write(roster, bytes(members))
        for at, value in ((0x53a45, active), (0x53beb, 42), (0x53bf7, roster),
                          (0x53bfb, len(members)//STRIDE), (0x53bef, turn)):
            cpu.mem_write(at, struct.pack("<I", value))
        cpu.mem_write(STACK, struct.pack("<I", STOP))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        calls = []

        def record(c, address, length, _):
            if address == 0x11506:
                c.emu_stop()
                return
            sp = c.reg_read(UC_X86_REG_ESP)
            ret, first, second = struct.unpack("<III", c.mem_read(sp, 12))
            if address == 0x15f84:
                calls.append(f"STEP text {second}")
            elif address == 0x1366a:
                calls.append(f"STEP move {first}")
            elif address == 0x112a5:
                calls.append(f"STEP roster_append {first}")
            c.reg_write(UC_X86_REG_EIP, ret)
            c.reg_write(UC_X86_REG_ESP, sp+4)

        for va in (0x233c6, 0x15f84, 0x1366a, 0x112a5, 0x11506):
            cpu.hook_add(UC_HOOK_CODE, record, begin=va, end=va)
        cpu.emu_start(0x24754, STOP, count=100000)
        hidden = cpu.mem_read(active+17*STRIDE+5, 1)[0] & 1
        if (cpu.reg_read(UC_X86_REG_EIP) != 0x11506 or hidden != int(member13 or turn >= 15) or
                ("STEP roster_append 22" in calls) != has_item or
                ("STEP roster_append 19" in calls) != (not member13 and turn < 15)):
            raise AssertionError(f"unexpected original recruitment: {mode}, {calls}, {hidden}")
        def story(blocked):
            result = ["STEP text 8", "STEP roster_append 22"] if has_item else ["STEP text 9", "STEP move 71"]
            if blocked:
                result += ["STEP text 10", "STEP move 72", "STEP text 11"]
            elif turn < 15:
                result += ["STEP text 13", "STEP roster_append 19"]
            else:
                result += ["STEP text 12", "STEP move 72"]
            return result+[f"HIDDEN {int(blocked or turn >= 15)}"]

        if calls+[f"HIDDEN {hidden}"] != story(member13):
            raise AssertionError("unverified original story order")
        outcomes = {}
        settings = [(0, "default", mitty)]
        if has_item and mitty and not member13:
            settings += [(16, "always", False), (32, "already_recruited", True)]
        for offset, name, blocked in settings:
            raw = subprocess.check_output([str(probe), str(path), "--recruit-22", str(mode+offset)],
                                          cwd=ORIGINAL.parent, timeout=30)
            actual = [line for line in raw.decode("ascii").splitlines() if line.startswith(("STEP ", "HIDDEN "))]
            if actual != story(blocked):
                raise AssertionError(f"recruitment mismatch: {mode}, {name}, {actual} vs {story(blocked)}")
            outcomes[name] = actual
        results.append(dict(item100=has_item, mitty=mitty, member13=member13, turn=turn,
                            original=calls+[f"HIDDEN {hidden}"], expected_exception=mitty != member13, sdl=outcomes))
    if sha(path) != digest:
        raise AssertionError("changed source")
    return dict(input=digest, cases=results)


def item26_vectors(state):
    """从主角的实际持有格移走物品。活动槽 16 和后备队员分别检查。"""
    if state[META:META+3] != bytes((1, 63, 26)) or state[META+9] != 30:
        raise ValueError("expected the item 100 handoff in stage 26")
    deployed = state[UNITS+8:UNITS+16*STRIDE:STRIDE]
    if (deployed != state[0x8a3+8:0x8a3+16*STRIDE:STRIDE] or state[0x8a3+16*STRIDE+8] in deployed):
        raise ValueError("unverified reserve member")
    active = state[UNITS:UNITS+63*STRIDE]
    roster = state[0x8a3:0x8a3+30*STRIDE]
    from fd2_stage_settlement import quest_items
    if quest_items(active, 17) != [(0, 100)] or quest_items(roster, 30) != [(0, 100)]:
        raise ValueError("unexpected source items")
    offsets = [i for i in range(10, 26, 2) if active[i:i+2] == bytes((0, 100))]
    if (len(offsets) != 1 or active[10:26] != roster[10:26] or
            any(not active[i] & 128 for i in range(offsets[0]+2, 26, 2))):
        raise ValueError("unexpected item 100 backpack position")
    for branch in ("active15", "reserve", "active16", "last_bag_slot", "empty_slot"):
        changed = bytearray(state)
        for base in (UNITS, 0x8a3):
            start = base+offsets[0]
            changed[start:start+2] = bytes((128, 95))
            if (branch == "active15" or (branch == "reserve" and base == 0x8a3) or
                    (branch == "active16" and base == UNITS)):
                actor = base+(15 if branch == "active15" else 16)*STRIDE
                dest = next((i for i in range(actor+10, actor+26, 2) if state[i] & 128), None)
                if dest is None:
                    raise ValueError("no empty slot for the controlled transfer")
                changed[dest:dest+2] = state[start:start+2]
            if branch == "last_bag_slot":
                changed[start:base+26] = bytes((0, 95))*((24-offsets[0])//2)+bytes((0, 100))
            if branch == "empty_slot":
                changed[base+24:base+26] = bytes((128, 100))
        changed[-4:] = sum(changed[:-4]).to_bytes(4, "little")
        yield branch, bytes(changed)


def original_item26(image, state, start):
    # sub_33AF1 和 sub_250CC 的实际调用点。执行 sub_24B14 和 2aedb，到首个对白入口即停。
    from fd2_original_cpu import with_stack_check_stub
    from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    active, roster, stack = 0x90000, 0x94000, 0x88000
    if (start not in (0x33b3d, 0x25184) or image[start:start+3] != b"\x6a\x64\xe8" or
            start+7+struct.unpack_from("<i", image, start+3)[0] != 0x24b14):
        raise ValueError("unconfirmed item 100 caller")
    cpu = with_stack_check_stub(image)
    cpu.mem_write(active, state[UNITS:UNITS+63*STRIDE])
    cpu.mem_write(roster, state[0x8a3:0x8a3+30*STRIDE])
    for at, value in ((0x53a45, active), (0x53beb, 63), (0x53bf7, roster), (0x53bfb, 30)):
        cpu.mem_write(at, struct.pack("<I", value))
    cpu.reg_write(UC_X86_REG_ESP, stack)
    calls, writes = [], []

    def find(c, address, size, _):
        sp = c.reg_read(UC_X86_REG_ESP)
        calls.append(struct.unpack("<II", c.mem_read(sp+4, 8)))

    def write(c, access, address, size, value, _):
        if not stack-1024 <= address < address+size <= stack:
            writes.append((address, size))

    cpu.hook_add(UC_HOOK_CODE, find, begin=0x2aedb, end=0x2aedb)
    cpu.hook_add(UC_HOOK_MEM_WRITE, write)
    cpu.emu_start(start, 0x15f84, count=50000)
    if cpu.reg_read(UC_X86_REG_EIP) != 0x15f84 or writes:
        raise AssertionError("unexpected item check exit or non-stack write")
    fragment, = struct.unpack("<I", cpu.mem_read(cpu.reg_read(UC_X86_REG_ESP)+8, 4))
    return fragment, calls


def fixture_scratch(prefix):
    import tempfile
    root = (ORIGINAL.parent/"build/test-artifacts/runs").resolve(strict=True)
    for protected in (ORIGINAL, ORIGINAL.parent/"build/test-artifacts/dosbox-reference"):
        path = protected.resolve(strict=True)
        if root == path or path in root.parents or root in path.parents:
            raise ValueError("unsafe scratch directory")
    return tempfile.TemporaryDirectory(prefix=prefix, dir=root)


def item26(image, probe, directory):
    import subprocess
    from fd2_stage_settlement import route_source, differences
    source, comparison = route_source(directory.resolve(strict=True), "stage26-six")
    raw, state = source.read_bytes(), decode_save(source)
    digest = sha(source)
    results = []
    with fixture_scratch("item26-") as temp:
        for name, changed in item26_vectors(state):
            found = name in ("active15", "last_bag_slot")
            expected = [3, 9] if found else [4, 13]
            searches = [(i, 100) for i in range(1 if name == "last_bag_slot" else 16)]
            calls = [original_item26(image, changed, va) for va in (0x33b3d, 0x25184)]
            if any(c != searches or f != part for (f, c), part in zip(calls, expected)):
                raise AssertionError(f"wrong FD2 item search: {name} {calls}")
            path = Path(temp)/(name+".sav")
            path.write_bytes(bytes(a ^ b ^ c for a, b, c in zip(raw, state, changed)))
            if decode_save(path) != changed:
                raise AssertionError("unexpected item 100 fixture")
            before = sha(path)
            output = subprocess.check_output([str(probe), str(path), "--item26"], cwd=ORIGINAL.parent, timeout=30)
            if output.decode("ascii").splitlines() != [f"ITEM26 stage.entry.026 {expected[0]}",
                                                       f"ITEM26 stage.victory.026 {expected[1]}"] or sha(path) != before:
                raise AssertionError("different SDL item branch: "+name)
            results.append(dict(branch=name, fragments=expected, searched=len(searches),
                                fixture=before, changes=differences(state, changed)))
    if sha(source) != digest:
        raise AssertionError("item source changed")
    return dict(comparison=comparison, source=digest, cases=results)


def pair79_start(image, state):
    base = state[0x30a3+21]
    start, = struct.unpack_from("<I", image, 0x51b91+4*79)
    if (start != 0x3623c or state[META:META+3] != bytes((5, 87, 28)) or base != 84 or
            state[9:12] != bytes((5, 79, 0)) or any(state[UNITS+slot*STRIDE+5] for slot in range(84, 87))):
        raise ValueError("unverified random pair, schedule or original address")
    return start, base


def pair79(image, probe, path):
    """field_event_turn_slot2_random_pair @0x3623c（原 sub_3623C），只替代 Watcom 栈检查。"""
    from collections import Counter
    from hashlib import sha256
    import subprocess
    from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    from fd2_original_cpu import with_stack_check_stub
    from verify_fd2_strikes import RNG, STACK, STATE
    source = sha(path)
    state = decode_save(path)
    start, base = pair79_start(image, state)
    output = subprocess.check_output([str(probe), str(path), "--pair79"], cwd=ORIGINAL.parent, timeout=60)
    rows = output.splitlines()
    if len(rows) != 65536 or sha(path) != source:
        raise ValueError("incomplete pair sequence or changed input")
    active, events, header, stop = 0x90000, 0x93000, 0x94000, 0x81000
    cpu = with_stack_check_stub(image)
    for pos, value in ((0x53a45, active), (0x53ad5, events), (0x53a55, header), (0x53bef, 5), (0x53beb, 87)):
        cpu.mem_write(pos, struct.pack("<I", value))
    records = state[UNITS:UNITS+87*STRIDE]
    cpu.mem_write(active, records)
    cpu.mem_write(header, state[:0x83])
    cpu.mem_write(events, state[0x30a3:META])
    cpu.mem_write(STACK, struct.pack("<II", stop, 0))
    writes, draws = [], []

    def track(c, access, address, size, value, _):
        if not STACK-256 <= address < address+size <= STACK:
            writes.append((address, size, value))

    cpu.hook_add(UC_HOOK_MEM_WRITE, track)
    cpu.hook_add(UC_HOOK_CODE, lambda *args: draws.append(len(writes)), begin=RNG, end=RNG)
    counts = Counter()
    for seed, row in enumerate(rows):
        cpu.mem_write(STATE, struct.pack("<H", seed))
        cpu.mem_write(header+9, state[9:10])
        cpu.mem_write(active+base*STRIDE, records[base*STRIDE:])
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        writes.clear()
        draws.clear()
        cpu.emu_start(start, stop, count=500)
        result = int.from_bytes(cpu.mem_read(STATE, 2), "little")
        order = (base+result % 3, base+(result+1) % 3)
        expected = [(header+9, 1, 6), (STATE, 2, result)]+[(active+i*STRIDE+5, 1, 128) for i in order]
        if cpu.reg_read(UC_X86_REG_EIP) != stop or writes != expected or draws != [1]:
            raise AssertionError(f"unexpected pair writes at {seed}: {writes} {draws}")
        flags = cpu.mem_read(active+base*STRIDE, 3*STRIDE)[5::STRIDE]
        if list(map(int, row.split())) != [seed, 1, result, 6, *flags]:
            raise AssertionError(f"SDL and FD2 differ for pair at {seed}")
        counts[order] += 1
    if len(counts) != 3:
        raise AssertionError("missing a random pair")
    return dict(source=source, seeds=len(rows), turn=6, sequence=sha256(output).hexdigest(),
                pairs=[dict(order=order, count=count) for order, count in sorted(counts.items())],
                scope="action 79 only, no runtime seed or intervening phase inferred")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("probe", "image"):
        parser.add_argument("--"+arg, type=Path, required=True)
    parser.add_argument("--references", type=Path)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--hotel-pair", type=Path, nargs=2)
    group.add_argument("--item89", action="store_true", help="只测第 12 关非主角和满包分支")
    group.add_argument("--item211", action="store_true", help="只测第 14 关嵌套奖励满包分支")
    group.add_argument("--item213", action="store_true", help="只测第 16 关嵌套奖励满包分支")
    group.add_argument("--book-pair", type=Path, help="第 16 关含成员 18 的原版入场配对")
    group.add_argument("--items20", action="store_true", help="第 20 关物品 209–214 的计数、移除和物品 100 的去向")
    group.add_argument("--collection20", action="store_true", help="用第 20 关原指令单独对照无关卡绑定的 common.item.collection")
    group.add_argument("--item26", type=Path, help="第 26 关有物品 100 的入场配对，核对出阵和后备持有人")
    group.add_argument("--pair79", action="store_true", help="第 28 关动作 79 随机配对的全部 16 位初值")
    group.add_argument("--teleport82", action="store_true", help="第 29 关四种状态的传送参数、AI 和人数")
    group.add_argument("--late-tails", type=Path, metavar="SNAPSHOTS",
                       help="检查动作 84 的三种活动人数，用已存回调快照核对动作 64、71、83 的退场")
    group.add_argument("--materials-pairs", nargs=2, type=Path, metavar=("LATE", "EARLY"),
                       help="第 19 关晚胜、早胜的两份第 20 关入场配对目录")
    group.add_argument("--item101", action="store_true", help="第 21 关动作 51 的满包分支")
    group.add_argument("--exchange55", action="store_true", help="第 24 关交锋的无奖励与满包分支")
    group.add_argument("--recruit22", action="store_true", help="第 22 关原版成员 13 与默认修正成员 18 的交叉检查")
    group.add_argument("--waves", action="store_true", help="第 20、23 关首尾两批之间的增援")
    group.add_argument("--waves25", action="store_true", help="第 25 关第 4 至 17 回合的八批增援")
    group.add_argument("--late-ignored", action="store_true", help="第 25 至 28 关错误阵营、条件不足和完成后重复进入")
    args = parser.parse_args()
    if not args.references and not (args.book_pair or args.materials_pairs or args.item26):
        parser.error("--references is required except for --book-pair, --materials-pairs or --item26")
    from audit_fd2_checkpoints import recording
    from original_reference import REFERENCE, load_json
    probe = args.probe.resolve(strict=True)
    image, fixups = checked_image(ORIGINAL/"FD2.EXE", args.image)
    if args.teleport82:
        from fd2_late_event_evidence import teleport82
        print(json.dumps(dict(image=sha(args.image), fixups=fixups, probe=sha(probe),
                              teleport=teleport82(image, probe, args.references)), indent=2))
        return
    if args.late_tails:
        from fd2_late_event_evidence import late_tails
        with fixture_scratch("late-tails-") as temp:
            report = late_tails(image, probe, args.references, args.late_tails, Path(temp))
        print(json.dumps(dict(image=sha(args.image), fixups=fixups, probe=sha(probe), tails=report), indent=2))
        return
    if args.item26:
        print(json.dumps(dict(image=sha(args.image), fixups=fixups, probe=sha(probe),
                              item26=item26(image, probe, args.item26)), indent=2))
        return
    if args.late_ignored:
        print(json.dumps(dict(image=sha(args.image), fixups=fixups, probe=sha(probe),
                              ignored=late_ignored(image, probe, args.references)), indent=2))
        return
    if args.book_pair:
        print(json.dumps(dict(image=sha(args.image), fixups=fixups, probe=sha(probe),
                              item92=book_cases(image, probe, args.book_pair)), indent=2))
        return
    if args.materials_pairs:
        from fd2_stage_settlement import route_source
        results = []
        for folder, route in zip(args.materials_pairs, ("stage20-five", "stage20-six")):
            path, digest = route_source(folder.resolve(strict=True), route)
            results.append(dict(comparison=digest, **items20(image, probe, path, route)))
        print(json.dumps(dict(image=sha(args.image), fixups=fixups, probe=sha(probe), materials=results), indent=2))
        return
    if args.waves or args.waves25:
        field = (ORIGINAL/"FDFIELD.DAT").read_bytes()
        results = []
        sources = ([(25, "opcode57-chapter26", "turn-003.SAV")] if args.waves25 else
                   [(20, "opcode48-chapter21", "turn-004.SAV"), (23, "opcode54-turn2-chapter24", "turn-003.SAV")])
        for stage, name, filename in sources:
            source = args.references/name
            receipt = recording(source, load_json(REFERENCE))
            path = source/filename
            if receipt["issues"] or receipt["stage"] != stage or not any(
                    s["file"] == filename and s["sha256"] == sha(path) for s in receipt["saves"]):
                raise ValueError("unverified reinforcement input")
            results.append(dict(manifest=receipt["manifest_sha256"],
                                **middle_waves(probe, image, field, path, stage)))
        print(json.dumps(dict(image=sha(args.image), fixups=fixups, probe=sha(probe), waves=results), indent=2))
        return
    if not args.hotel_pair:
        if args.pair79:
            name, stage, key, check = "pair79", 28, "opcode79", pair79
        elif args.item89:
            name, stage, key, check = "item89", 12, "opcode8-chapter13", item89
        elif args.items20 or args.collection20:
            name, stage, key = ("collection20" if args.collection20 else "items20"), 20, "opcode47-chapter21"
            check = partial(items20, common=args.collection20)
        elif args.recruit22:
            name, stage, key, check = "recruit22", 22, "opcode52-chapter23", recruit22
        elif args.exchange55:
            name, stage, key, check = "exchange55", 24, "opcode55", exchange55
        else:
            action = 39 if args.item211 else 41 if args.item213 else 51
            check = partial(full_reward, action=action)
            name, stage, key = {39: ("item211", 14, "opcode39-chapter15"),
                                41: ("item213", 16, "opcode41-chapter17"),
                                51: ("item101", 21, "opcode51-chapter22")}[action]
        source = args.references/key
        receipt = recording(source, load_json(REFERENCE))
        path = source/"fixture.sav"
        if receipt["issues"] or receipt["stage"] != stage or sha(path) != receipt["fixture_sha256"]:
            raise ValueError("unverified reward input")
        result = check(image, probe, path, receipt) if args.exchange55 else check(image, probe, path)
        print(json.dumps(dict(image=sha(args.image), fixups=fixups, probe=sha(probe),
                              manifest=receipt["manifest_sha256"], **{name: result}), indent=2))
        return
    field = (ORIGINAL/"FDFIELD.DAT").read_bytes()
    paths = []
    for key, file in (("opcode26-25-linked-chapter7", "fixture.sav"), ("opcode27-chapter8", "turn-004.SAV")):
        source = args.references/key
        receipt = recording(source, load_json(REFERENCE))
        path = source/file
        if receipt["issues"] or (file.endswith(".SAV") and not any(
                s["file"] == file and s["sha256"] == sha(path) for s in receipt["saves"])):
            raise ValueError("unverified archive")
        paths.append(path)
    print(json.dumps(dict(image=sha(args.image), fixups=fixups, probe=sha(probe),
                          recruit=recruit(image, field, args.hotel_pair),
                          enemy=wrong_side(probe, paths[0], image),
                          reinforcements=reinforcements(probe, image, field, paths[1])), indent=2))


if __name__ == "__main__":
    main()
