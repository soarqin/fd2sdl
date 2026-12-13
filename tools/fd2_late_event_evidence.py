"""第 26、27、29 关的 AI 改写、退场和传送。按顺序对照原版写入、呈现参数和 SDL 回调。"""

import struct

from fd2_opening_evidence import sha
from fd2_save_checks import decode_save
from run_original_end_turn import META, STRIDE, UNITS
from verify_fd2_event_checkpoints import replay, snapshot


LATE_TAILS = (
    (84, "opcode84", "fixture.sav", 255, 26, 63),
    (84, "opcode62-63-chapter27", "turn-003.SAV", 255, 26, 75),
    (84, "opcode64-second-chapter27", "turn-003.SAV", 255, 26, 84),
    (64, "opcode64-third-chapter27", "fixture.sav", 26, 26, 84),
    (71, "opcode71-second", "fixture.sav", 20, 27, 46),
    (83, "opcode83", "fixture.sav", 20, 29, 27),
)


def tail_original(image, state, code, target):
    """35c40、35ec1、363de 的退场和 36416 的全体 AI。令镜头在无人退场的地图左上角。"""
    from fd2_original_cpu import with_stack_check_stub
    from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    start, = struct.unpack_from("<I", image, 0x51b91+code*4)
    if start != {64: 0x35c40, 71: 0x35ec1, 83: 0x363de, 84: 0x36416}[code]:
        raise ValueError("unconfirmed callback")
    active, events, stack, stop = 0x90000, 0x93000, 0x88000, 0x81000
    count = state[META+1]
    size = count*STRIDE
    controlled = bytearray(state)
    first = 20 if code in (71, 83) else 16
    if code != 84:
        pos = UNITS+STRIDE*target
        if (not first <= target < count or state[pos+5] & 1 or state[pos+64:pos+66] != bytes((1, 0))):
            raise ValueError("missing one-HP target")
        controlled[pos+5] = 1
        controlled[pos+64:pos+66] = bytes(2)
        for i in range(count):
            actor = controlled[UNITS+i*STRIDE:UNITS+(i+1)*STRIDE]
            if (not actor[5] & 1 and actor[0] <= 13 and actor[1] <= 9 and
                    (i >= first or not any(actor[64:66]))):
                raise ValueError("defeat visible from the control camera")
    cpu = with_stack_check_stub(image)
    for key, value in ((0x53a45, active), (0x53ad5, events), (0x53beb, count),
                       (0x53aa9, 0), (0x53aad, 0), (0x51a87, 13), (0x51a8b, 8)):
        cpu.mem_write(key, struct.pack("<I", value))
    cpu.mem_write(active, bytes(controlled[UNITS:UNITS+size]))
    cpu.mem_write(events, bytes(controlled[0x30a3:META]))
    cpu.mem_write(stack, struct.pack("<II", stop, 0))
    cpu.reg_write(UC_X86_REG_ESP, stack)
    calls, writes = [], []

    def text(c, address, length, _):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, _, part = struct.unpack("<III", c.mem_read(sp, 12))
        calls.append(["story", part])
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    def write(c, access, address, n, value, _):
        if not stack-1024 <= address < address+n <= stack+8:
            writes.append((address, n, value))

    cpu.hook_add(UC_HOOK_CODE, text, begin=0x15f84, end=0x15f84)
    cpu.hook_add(UC_HOOK_MEM_WRITE, write)
    cpu.emu_start(start, stop, count=100000)
    if cpu.reg_read(UC_X86_REG_EIP) != stop:
        raise AssertionError("callback did not return")
    actual = controlled.copy()
    actual[UNITS:UNITS+size] = cpu.mem_read(active, size)
    actual[0x30a3:META] = cpu.mem_read(events, META-0x30a3)
    return controlled, actual, calls, writes


def tail_contract(controlled, code):
    """逐笔写入顺序可以区分重复清零、首个受影响槽和隐藏步骤。"""
    first = 20 if code in (71, 83) else 16
    count = controlled[META+1]
    if not first < count <= 128:
        raise ValueError("invalid active unit count")
    active, events = 0x90000, 0x93000
    if code == 84:
        return [], [(active+i*STRIDE+52, 1, controlled[UNITS+i*STRIDE+52] & 0xf0)
                    for i in range(first, count)]
    if code not in (64, 71, 83):
        raise ValueError("not a terminal action")
    writes = [(active+i*STRIDE+64, 2, 0) for i in range(first, count)]
    for i in range(count):
        at = UNITS+i*STRIDE+64
        if i >= first or not any(controlled[at:at+2]):
            writes.append((active+i*STRIDE+5, 1, 1))
    if code in (64, 71):
        index, value = (16, 3) if code == 64 else (19, 2)
        if controlled[0x30a3+index] != value-1:
            raise ValueError("unexpected counter before last defeat")
        writes.append((events+index, 1, value))
    return [["story", 8 if code == 83 else 2]], writes


def verify_tail_step(row, manifest, digest, code, target, calls, after):
    """沿用实测 SDL 回调返回时的状态，不拿后续战斗的存档作期望值。"""
    stage = after["stage"]
    if (row["manifest"] != manifest or row["stage"] != stage or row["actions"] != [code] or
            not row["notices_match"] or len(row["steps"]) != 1):
        raise ValueError("unverified terminal recording")
    step, = row["steps"]
    if (step["input"] != "fixture.sav" or step["sha256"] != digest or step["terminal"] != "victory" or
            step["calls"] != [[code, 0, target, 0]] or step["leaves"] != [calls] or
            step["bindings"] != [f"stage.{stage:03d}.action.{code:03d}"] or step["after"] != after):
        raise AssertionError(f"terminal mismatch in action {code}")


def late_tails(image, probe, directory, snapshots, scratch):
    from audit_fd2_checkpoints import recording
    from original_reference import REFERENCE, load_json
    ref, archive = load_json(REFERENCE), load_json(snapshots)
    results = []
    for code, key, filename, target, stage, count in LATE_TAILS:
        source = directory/key
        path = source/filename
        receipt = recording(source, ref)
        files = {v["file"]: v["sha256"] for v in receipt["saves"]}
        files["fixture.sav"] = receipt["fixture_sha256"]
        digest = sha(path)
        state = bytearray(decode_save(path))
        if (receipt["issues"] or receipt["stage"] != stage or files.get(filename) != digest or
                state[META+1:META+3] != bytes((count, stage))):
            raise ValueError(f"unconfirmed late save: {key}/{filename}")
        original = state.copy()
        if code == 84:
            # 所有槽的低半字节非零，高半字节轮换，能检测越界清除和误清高位。
            for i in range(count):
                state[UNITS+STRIDE*i+52] = (i % 16)*16 + 12
            struct.pack_into("<I", state, len(state)-4, sum(state[:-4]))
        controlled, actual, calls, writes = tail_original(image, state, code, target)
        if (calls, writes) != tail_contract(controlled, code):
            raise AssertionError(f"unexpected FD2 writes or story for {key}")
        after = snapshot(actual)
        info = dict(action=code, source=key, file=filename, sha256=digest, units=count,
                    manifest=receipt["manifest_sha256"], writes=len(writes), leaves=calls)
        if code == 84:
            derived = scratch/(key+".sav")
            derived.write_bytes(bytes(a ^ b ^ c for a, b, c in zip(path.read_bytes(), original, state)))
            if decode_save(derived) != state:
                raise AssertionError("AI pattern differs")
            event, = replay(probe, derived, [(84, 0, 255, 0)])
            if event["draws"] or event["leaves"] or event["after"] != after:
                raise AssertionError(f"AI range mismatch for {key}")
            info.update(derived=sha(derived))
        else:
            if key in archive["failures"]:
                raise ValueError("failed terminal snapshot")
            verify_tail_step(archive["cases"][key], info["manifest"], digest, code, target, calls, after)
            info.update(defeated=target)
        if sha(path) != digest:
            raise AssertionError("input changed")
        results.append(info)
    return dict(cases=results, snapshots=sha(snapshots), snapshot_probe=archive["probe_sha256"],
                scope="84 with patterned AI, 64/71/83 after last hit off camera, story calls only")


def teleport_original(image, state):
    """执行 sub_362E8 和 sub_33F78，记录镜头、对白、追加、焦点和传送参数。"""
    from fd2_original_cpu import with_stack_check_stub
    from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    active, events, stack, stop = 0x90000, 0x93000, 0x88000, 0x81000
    start, = struct.unpack_from("<I", image, 0x51b91+82*4)
    if start != 0x362e8:
        raise ValueError("unconfirmed action 82")
    cpu = with_stack_check_stub(image)
    for key, value in ((0x53a45, active), (0x53ad5, events), (0x53beb, state[META+1])):
        cpu.mem_write(key, struct.pack("<I", value))
    cpu.mem_write(active, bytes(state[UNITS:UNITS+state[META+1]*STRIDE]))
    cpu.mem_write(events, bytes(state[0x30a3:META]))
    cpu.mem_write(stack, struct.pack("<II", stop, 0))
    cpu.reg_write(UC_X86_REG_ESP, stack)
    steps, writes = [], []
    hooks = {0x135dd: ("pan", 2), 0x15f84: ("story", 2), 0x12cea: ("focus_cell", 2),
             0x22253: ("teleport_begin", 5), 0x10b4e: ("group", 1)}

    def observe(c, address, length, _):
        name, count = hooks[address]
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, *args = struct.unpack("<"+"I"*(count+1), c.mem_read(sp, (count+1)*4))
        steps.append([name, *args[1:]] if name == "story" else [name, *args])
        if name == "teleport_begin":
            steps.append(["call_teleport"])
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    def write(c, access, address, n, value, _):
        if not stack-1024 <= address < address+n <= stack+8:
            writes.append((address, n, value))

    for address in hooks:
        cpu.hook_add(UC_HOOK_CODE, observe, begin=address, end=address)
    cpu.hook_add(UC_HOOK_MEM_WRITE, write)
    cpu.emu_start(start, stop, count=10000)
    if cpu.reg_read(UC_X86_REG_EIP) != stop:
        raise AssertionError("action 82 did not return")
    return steps, writes


def teleport_contract(index):
    if index not in (1, 2, 3, 4):
        raise ValueError("unknown event state")
    steps = [["pan", 16, 1], ["story", index+2], ["pan", 16, 14]]

    def teleport(actor, x):
        steps.extend([["focus_cell", x, 18], ["teleport_begin", actor, x, 18, x, 18], ["call_teleport"]])

    teleport(24-index, 22)
    if index < 4:
        steps.append(["group", index])
        teleport(25+2*index, 21)
        teleport(26+2*index, 23)
    writes = [(0x51a83, 4, 0), (0x90000+(24-index)*STRIDE+52, 1, 11 if index == 4 else 0), (0x51a83, 4, 1)]
    return steps, writes


def teleport82(image, probe, directory):
    import json
    import subprocess
    from audit_fd2_checkpoints import recording
    from fd2_opening_evidence import ORIGINAL
    from original_reference import REFERENCE, load_json
    ref = load_json(REFERENCE)
    results = []
    for index in range(1, 5):
        source = directory/f"stage29-81-82-state{index}"
        receipt = recording(source, ref)
        before, after = receipt["saves"]
        path, output = source/before["file"], source/after["file"]
        state, saved = decode_save(path), decode_save(output)
        count, turn, actor = 25+2*index, 2*index, 24-index
        size = count+(2 if index < 4 else 0)
        if (receipt["issues"] or receipt["stage"] != 29 or receipt["actions"] != [81, 82] or
                state[META:META+3] != bytes((turn, count, 29)) or state[3:6] != bytes((turn, 82, 0)) or
                state[0x30b3] != index or state[UNITS+actor*STRIDE+52] != 8 or
                saved[META:META+3] != bytes((turn+1, size, 29)) or
                saved[UNITS+actor*STRIDE:UNITS+actor*STRIDE+2] != bytes((22, 18))):
            raise ValueError(f"invalid teleport source or output in state {index}")
        calls, writes = teleport_original(image, state)
        if (calls, writes) != teleport_contract(index):
            raise AssertionError(f"unexpected FD2 teleport sequence in state {index}")
        raw = subprocess.check_output([str(probe), str(path), "--teleport82"], cwd=ORIGINAL.parent, timeout=30)
        event, = [json.loads(line[6:]) for line in raw.splitlines() if line.startswith(b"EVENT ")]
        if (sha(path) != before["sha256"] or sha(output) != after["sha256"] or
                event["binding"] != "stage.029.action.082" or event["before"] != snapshot(state) or
                event["leaves"] != [call for call in calls if call[0] != "group"] or
                len(event["after"]["units"]) != size or len(event["appended"]) != size-count or
                event["after"]["units"][actor][3] != writes[1][2] or
                saved[UNITS+actor*STRIDE+52] != writes[1][2]):
            raise AssertionError(f"SDL teleport or follow-up mismatch in state {index}")
        results.append(dict(manifest=receipt["manifest_sha256"], before=before, after=after, index=index,
                            calls=calls, writes=writes, count=size, draws=event["draws"]))
    return dict(cases=results, scope="presentation arguments, main actor AI and next save position, "
                "group construction, animation and intervening movements excluded")
