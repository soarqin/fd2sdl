"""以原版触发存档在 0x51b91 分派表逐个执行回调，对照当前 SDL 的同一返回边界。

按历史 373e5c0b 的 convert_stage_callbacks.source_trace 和现行 event_probe 组织。
实际执行组追加、模板构造、AI、背包和事件表写入。文件、显示、输入、等待用替身。
"""
import argparse
import json
from pathlib import Path
from struct import pack, unpack_from
import tempfile

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP

from audit_fd2_checkpoints import ROOT, inventory, load_json, sha
from fd2_original_cpu import STACK, STOP, checked_image, with_stack_check_stub
from fd2_g2_battle_oracle import checksum, crypt
from fd2_save_checks import META, STRIDE, UNITS, decode_save
from run_original_comparison import archive_entry
from verify_fd2_event_cells import load_map
from verify_fd2_event_checkpoints import callback_sequence, replay, snapshot
from verify_fd2_event_gates import flat_segments

ACTIVE, ROSTER, FLAGS, PLACES = 0x100000, 0x102000, 0x103000, 0x104000
ORIGINAL = ROOT / "original_game"
TABLE = 0x51b91


def callbacks(image, field, shapes, plain, calls, events):
    stage = plain[META+2]
    grid, metadata, places = [archive_entry(field, 3*stage+i) for i in range(3)]
    cpu = with_stack_check_stub(image)
    flat_segments(cpu)
    cpu.mem_map(ACTIVE, 0x10000)
    load_map(cpu, grid, plain[:len(metadata)], archive_entry(shapes, 2*metadata[0]+1))
    cpu.mem_write(PLACES, places)
    cpu.mem_write(ACTIVE, plain[UNITS:0x30a3])
    cpu.mem_write(ROSTER, plain[0x8a3:UNITS])
    cpu.mem_write(FLAGS, plain[0x30a3:META])

    def word(at):
        return int.from_bytes(cpu.mem_read(at, 4), "little")

    def put(at, value):
        cpu.mem_write(at, pack("<I", value))

    for at, value in ((0x53a45, ACTIVE), (0x53bf7, ROSTER), (0x53bfb, plain[META+9]),
                      (0x53ad5, FLAGS), (0x53beb, plain[META+1]), (0x53bef, plain[META]),
                      (0x53be3, metadata[2]), (0x53c03, stage), (0x627b8, 0),
                      (0x53aa9, plain[META+3]), (0x53aad, plain[META+4]),
                      (0x51a87, 13), (0x51a8b, 8)):
        put(at, value)

    def current():
        state = bytearray(plain)
        state[3:51] = cpu.mem_read(0x9b003, 48)
        state[UNITS:0x30a3] = cpu.mem_read(ACTIVE, 96 * STRIDE)
        state[0x30a3:META] = cpu.mem_read(FLAGS, 32)
        state[META] = word(0x53bef)
        state[META+1] = word(0x53beb)
        state[META+9] = word(0x53bfb)
        return snapshot(state)

    # 与 event_probe 一样，观察显示操作的第一个参数。对白的片段号是第二个参数。
    presentation = {0x135dd: "pan", 0x11cac: "refresh_map", 0x3790a: "delay_ms",
                    0x17aa9: "delay_ticks", 0x1366a: "move", 0x11df2: "palette_add",
                    0x16559: "portrait_frame", 0x16c57: "wait_key"}
    leaves, groups, draws, animation = [], [], [], []

    def boundary(c, address, size, _):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, a, b, d = unpack_from("<4I", c.mem_read(sp, 16))
        result = 0
        if address == 0x4ebe3:
            draws.append(word(0x627b8))
            return
        if address == 0x10b4e:
            groups.append(a)
            return
        if address == 0x32999:
            # 特效内部也调用 field_actor_group_append，沿用原栈的组号和返回点。
            leaves.extend([["arrival_prepare", 0], ["arrival_frames", 0], ["arrival_close", 0]])
            c.reg_write(UC_X86_REG_EIP, 0x10b4e)
            return
        if address == 0x37324:
            result = 1  # FDICON.B24 / FD2.TMP 的本地文件替身
        elif address == 0x377a3:
            result = d
        elif address == 0x111ba:
            if d == stage * 3 + 2:
                result = PLACES
            elif action == 61 and d == 45:
                leaves.append(["raw_animation", d])
                result = 0x105000
            else:
                raise ValueError(f"unexpected resource {d}")
        elif address == 0x2eb9f:
            if (a, b, d) != (0x105000, len(animation), 703716):
                raise ValueError("wrong FDOTHER[45] frame")
            animation.append(b)
        elif address == 0x17aa9 and action == 61:
            if not animation or animation[-1] is None or a != 2:
                raise ValueError("wrong FDOTHER[45] wait")
            animation[-1] = None
        elif address == 0x15f84:
            if d not in (0xa0000, 0xa951f):
                raise ValueError("unexpected dialogue destination")
            leaves.append(["story" if d == 0xa0000 else "message", b])
        elif address == 0x1956b:
            if a != c.mem_read(ACTIVE+actor*STRIDE+7, 1)[0]:
                raise ValueError("wrong portrait")
            leaves.append(["notice_actor", -1])
        elif address == 0x196cb:
            leaves.append(["close_box", 0])
        elif address == 0x4e381:
            leaves.append(["clear_keys", 0])
        elif address in presentation:
            leaves.append([presentation[address], a])
        elif address == 0x1aa1d:
            # 只接受普通物品描述符，满包选择由 event_gates 单独覆盖。
            kind, item = unpack_from("<BH", c.mem_read(d, 3))
            if kind or b != 1 or a != actor or item > 255:
                raise ValueError("unexpected drop")
            if c.mem_read(ACTIVE+a*STRIDE+6, 1)[0] == 2:
                leaves.append(["loot", 432, item, a])
                put(sp+8, item)
                c.reg_write(UC_X86_REG_EIP, 0x1bb8c)
                return
        c.reg_write(UC_X86_REG_EAX, result)
        c.reg_write(UC_X86_REG_ESP, sp+4)
        c.reg_write(UC_X86_REG_EIP, ret)

    for pc in (*presentation, 0x4ebe3, 0x10b4e, 0x32999, 0x37324, 0x3759c, 0x377a3, 0x3776e,
               0x111ba, 0x11019, 0x15f84, 0x1956b, 0x196cb, 0x4e381, 0x1aa1d, 0x12263, 0x2eb9f):
        cpu.hook_add(UC_HOOK_CODE, boundary, begin=pc, end=pc)
    rows = []
    for (action, actor, target, offset), event in zip(calls, events, strict=True):
        leaves.clear()
        groups.clear()
        draws.clear()
        animation.clear()
        if action in (53, 64, 71, 83):
            # 与 fd2_late_event_evidence.tail_original 一样，在视口外执行完整的 1db65 退场写入。
            put(0x53aa9, 0)
            put(0x53aad, 0)
        put(0x53bef, word(0x53bef) + offset)
        if target != 255:
            cpu.mem_write(ACTIVE+target*STRIDE+5, bytes([1]))
            cpu.mem_write(ACTIVE+target*STRIDE+64, bytes(2))
        if current() != event["before"]:
            raise ValueError("different starting state")
        start = unpack_from("<I", image, TABLE + action * 4)[0]
        cpu.mem_write(STACK, pack("<II", STOP, actor))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        try:
            cpu.emu_start(start, STOP, count=2000000)
        except Exception as error:
            raise ValueError(f"action {action} at {cpu.reg_read(UC_X86_REG_EIP):#x}: {error}") from error
        if cpu.reg_read(UC_X86_REG_EIP) != STOP or cpu.reg_read(UC_X86_REG_ESP) != STACK+4:
            raise ValueError("callback did not return")
        observed = current()
        if animation != ([None] * 59 if ["raw_animation", 45] in leaves else []):
            raise ValueError("incomplete FDOTHER[45] animation")
        for field, value in dict(**observed, leaves=leaves, draws=len(draws)).items():
            wanted = event["after"][field] if field in observed else event[field]
            if value != wanted:
                raise ValueError(f"action {action}: {field} original={value} SDL={wanted}")
        rows.append(dict(binding=event["binding"], entry=start, leaves=list(leaves), groups=list(groups),
                         draws=list(draws), after=observed))
    return rows


def fixtures(reference, source):
    early = reference / "early-stages"
    for code, turn in ((0, 3), (1, 4), (2, 5), (3, 6), (4, 12), (6, 3)):
        path = early / (f"natural-stage0/turn-{turn:03}.SAV" if code != 6 else "stage1-turn3/fixture.sav")
        if f"{sha(path)}  {path.name}" not in (path.parent/"SHA256SUMS").read_text().splitlines():
            raise ValueError(f"wrong early save: {path}")
        yield path, [(code, 0, 255, turn-decode_save(path)[META])]
    directory = reference / "stage-opcodes"
    for tag, record in source["recordings"].items():
        # 55、58、82 与第 26 关的 65 由专用校验器检查交锋、箱子、传送和调度。
        if tag.endswith("-original-motion") or record["actions"] in ([55], [58]):
            continue
        if record["issues"]:
            raise ValueError(record["issues"])
        folder = directory / tag
        report = load_json(folder / "report.json")
        digests = {row["file"]: row["sha256"] for row in record["saves"]}
        names = list(digests)
        digests["fixture.sav"] = record["fixture_sha256"]
        if record["actions"] != [9]:
            names.insert(0, "fixture.sav")
        if len(names) > 1 and record["actions"] != [73, 77, 78]:
            names.pop()
        for index, name in enumerate(names):
            path = folder / name
            if sha(path) != digests[name]:
                raise ValueError(f"changed event fixture: {path}")
            calls = callback_sequence(report, decode_save(path), record["actions"], index)
            if calls[0][0] != 82:
                yield path, calls


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, required=True)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--reference", type=Path, required=True)
    args = parser.parse_args()
    image, _ = checked_image(ORIGINAL/"FD2.EXE", args.image)
    field, shapes = ((ORIGINAL / name).read_bytes() for name in ("FDFIELD.DAT", "FDSHAP.DAT"))
    source = inventory(ORIGINAL, args.reference / "stage-opcodes")
    if source["failures"]:
        raise ValueError(source["failures"])
    required = {(s["stage"], code) for s in source["stages"] for code in s["action_sources"]}
    required -= {(24, 55), (25, 58), (26, 65), (29, 82)}
    results, errors, seen = [], {}, set()
    scratch = ROOT / "build/test-artifacts/runs"
    if scratch.resolve() != scratch or any(scratch.is_relative_to(p.resolve()) for p in (ORIGINAL, args.reference)):
        raise ValueError("unsafe callback scratch directory")
    with tempfile.TemporaryDirectory(dir=scratch) as tmp:
        for path, calls in fixtures(args.reference, source):
            label = path.relative_to(args.reference).as_posix()
            try:
                fixture = path
                if calls == [(6, 0, 255, 2)]:
                    # 第 1 关的存档是回合 1。只在副本设为事件到期的第 3 回合。
                    data = bytearray(decode_save(path))
                    if data[3:6] != bytes((3, 6, 1)) or data[META+2] != 1:
                        raise ValueError("wrong stage 1 turn slot")
                    data[META] = 3
                    fixture = Path(tmp)/"turn3.sav"
                    fixture.write_bytes(crypt(checksum(data)))
                    calls = [(6, 0, 255, 0)]
                plain = decode_save(fixture)
                events = replay(args.probe.resolve(), fixture, calls)
                rows = callbacks(image, field, shapes, plain, calls, events)
                seen.update((plain[META+2], call[0]) for call in calls)
                results.append(dict(file=label, sha256=sha(path), input_sha256=sha(fixture),
                                    calls=calls, callbacks=rows))
            except (ValueError, AssertionError) as error:
                errors[label] = str(error)
    if seen != required or len(required) != 82:
        errors["bindings"] = dict(missing=sorted(required-seen), extra=sorted(seen-required))
    print(json.dumps(dict(probe=sha(args.probe), bindings=sorted(seen), cases=results, errors=errors)))
    return int(bool(errors or not results))


if __name__ == "__main__":
    raise SystemExit(main())
