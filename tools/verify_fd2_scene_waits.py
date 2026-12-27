"""核对第 20、22、26、28、29 关胜利演出的原版调用顺序。只核对调用，不推定实窗耗时。"""
import argparse
from collections import Counter
import json
from pathlib import Path
import struct

from audit_fd2_checkpoints import ROOT, sha
from audit_fd2_flow_trace import inventory
from fd2_original_cpu import STACK, STOP, checked_image, with_stack_check_stub

ORIGINAL = ROOT / "original_game"


def original_movie(image):
    """运行 sub_24336 @0x24336 到共用尾部 0x22bb7。对外调用只记录参数。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP

    cpu = with_stack_check_stub(image)
    # 只用地址区分三种缓冲区和图库，没有实际读写这些像素。
    vga, snapshot, scratch, sheet = 0xa0000, 0x90000, 0xb0000, 0xc0000
    pages = {vga: 0, snapshot: 1, scratch: 5}
    cpu.mem_write(0x53a49, struct.pack("<I", scratch))
    cpu.mem_write(STACK, struct.pack("<I", STOP))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    events = []
    calls = {0x135dd: ("pan", 2), 0x3706e: ("cin_page_alloc", 1), 0x3771c: ("cin_copy", 3),
             0x111ba: ("cin_sheet_open", 3), 0x2eb9f: ("cin_sheet_blit", 5),
             0x4e31c: ("cin_water", 0), 0x17aa9: ("delay_ticks", 1), 0x4e381: ("clear_keys", 0),
             0x20421: ("cin_animation", 3), 0x11df2: ("palette_add", 3), 0x3790a: ("delay", 1),
             0x3776e: ("free", 1)}

    def observe(c, address, length, _):
        op, count = calls[address]
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, *args = struct.unpack("<"+"I"*(count+1), c.mem_read(sp, 4*(count+1)))
        if not 0x24336 < ret < 0x244b6:
            raise ValueError("unexpected caller")
        if op == "cin_page_alloc":
            c.reg_write(UC_X86_REG_EAX, snapshot)
            args = [1, *args]
        elif op == "cin_sheet_open":
            if image[args[0]:args[0]+12] != b"FDOTHER.DAT\0":
                raise ValueError("wrong resource")
            c.reg_write(UC_X86_REG_EAX, sheet)
            args = args[1:]
        elif op == "cin_sheet_blit":
            if args[0] != sheet or args[4] != 0xffffffff:
                raise ValueError("unexpected sheet or transparency")
            args = [0, args[1], pages[args[2]], 0, 0, args[3]]
        elif op == "cin_copy":
            dest, src, size = args
            if size != 64000:
                raise ValueError("unexpected page size")
            c.reg_write(UC_X86_REG_EAX, dest)
            args = [pages[src], pages[dest], 0, 0, 320, 200, 320, 320]
        elif op == "free":
            op, args = {snapshot: ("cin_page_free", [1]), sheet: ("cin_sheet_close", [0])}[args[0]]
        events.append((op, args))
        if op == "cin_copy" and args[1] == 0:
            events.append(("cin_present", []))
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for va in calls:
        cpu.hook_add(UC_HOOK_CODE, observe, begin=va, end=va)
    cpu.emu_start(0x24336, 0x22bb7, count=10000)
    if cpu.reg_read(UC_X86_REG_EIP) != 0x22bb7:
        raise ValueError("incomplete cinematic")
    return events


def check_movie(nodes, expected, fragment=9, *, following=None):
    start, = [n for n in nodes.values() if n["op"] == "text" and n["args"] == [fragment]]
    key = start["on"]["next"]
    found = []
    for op, args in expected:
        node = nodes[key]
        if node["op"] != op or node.get("args", []) != args:
            raise ValueError(f"{key}: {node['op']} {node.get('args')} vs {op} {args}")
        found.append(dict(node=key, operation=op, arguments=args))
        key = node["on"]["next"]
    if nodes[key]["op"] != "text" or nodes[key]["args"] != [fragment+1 if following is None else following]:
        raise ValueError("wrong next fragment")
    return found


def original_late_scene(image, stage):
    """从上一段对白返回到下一次对白调用。执行画面循环，绘制、地图和计时接口仅记实参。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP

    start, stop, previous, following = {22: (0x249fa, 0x24b05, 16, 17),
                                        29: (0x2581b, 0x25921, 10, 0)}[stage]
    cpu = with_stack_check_stub(image)
    # 页和图块使用隔离标识，不读取像素。第 22 关只取受控机位与槽 1，半径和帧号与位置无关。
    page, temp, lut, actors = 0xb0000, 0xe0000, 0x91000, 0x92000

    def put(addr, *values):
        cpu.mem_write(addr, struct.pack("<"+"I"*len(values), *values))

    def get(addr):
        return int.from_bytes(cpu.mem_read(addr, 4), "little")

    put(0x53a45, actors, page)
    put(0x53a6d, lut)
    put(0x53c03, stage)
    put(0x51a83, 0 if stage == 22 else 1)
    put(lut+6, *(0x100*(i+1) for i in range(10)))
    cpu.mem_write(actors+80, bytes((20, 17)))
    camera = [14, 14] if stage == 22 else [16, 18]
    put(0x53aa9, *camera, *camera)
    put(STACK-36, 0, previous, 0xa0000, 320, 205, 76, 74, 19, 1)
    cpu.reg_write(UC_X86_REG_ESP, STACK-36)
    events, finish = [], []
    buffers = {69: 0x93000, 46: 0x94000, 47: 0x95000}
    calls = {
        0x3790a: ("delay", 1), 0x17aa9: ("delay_ticks", 1), 0x11df2: ("palette_add", 3),
        0x11cac: ("refresh", 1), 0x135dd: ("pan", 2), 0x12cea: ("focus_cell", 2),
        0x1366a: ("move", 1), 0x25089: ("roster_restore", 0), 0x1d4cb: ("bank80_validate", 0),
        0x10652: ("background_rebuild", 0), 0x4df4c: ("map_reset_cells", 1),
        0x1088d: ("credits_setup", 1), 0x111ba: ("archive", 3), 0x3706e: ("malloc", 1),
        0x3776e: ("free", 1), 0x11eee: ("tiles", 6), 0x3771c: ("copy", 3),
        0x11eb0: ("present", 6), 0x25a96: ("sfx", 3), 0x127a9: ("actors", 0),
        0x219ad: ("circle", 7), 0x22046: ("transition", 6),
    }
    frame = 0
    entries = []

    def observe(c, address, size, _):
        nonlocal frame
        sp = c.reg_read(UC_X86_REG_ESP)
        op, count = calls[address]
        ret, *args = struct.unpack("<"+"I"*(count+1), c.mem_read(sp, 4*(count+1)))
        if not (start < ret <= stop or 0x2189a < ret < 0x219ad or 0x24618 < ret < 0x24754):
            raise ValueError(f"unexpected scene caller {ret:#x}")

        def require(expected):
            if args != expected:
                raise ValueError(f"{op} at {ret:#x}: {args} != {expected}")

        def emit(name, *values):
            (finish if 0x2471c < ret < 0x2474a else events).append((name, list(values)))

        if op == "malloc":
            require([0x25680])
            c.reg_write(UC_X86_REG_EAX, temp)
        elif op == "tiles":
            require([temp+32904, 456, 13, 8, *camera])
            if stage == 22:
                emit("cin_circle_prepare", 1)
            else:
                emit("transition_begin", 0, 1)
        elif op == "sfx":
            require([get(0x53b13), 11, 1])
            emit("transition_sfx")
        elif op == "copy":
            require([page, temp, 0x25680])
        elif op == "circle":
            require([156, 90, 30+16*frame, 12, 0, 192, lut+256*(frame+1)])
            emit("cin_circle_frame", 1, args[2], frame)
        elif op == "transition":
            require([156, 160, 10+8*frame, 0, 192, lut+256*(10-frame)])
            emit("transition_frame", 9-frame, args[2])
        elif op == "actors":
            require([])
        elif op == "present":
            require([656644, 320, page+32904, 456, 312, 192])
            frame += 1
            if stage == 22:
                emit("cin_present")
        elif op == "free":
            require([temp])
            emit("cin_circle_close" if stage == 22 else "transition_release")
            if stage == 29:
                emit("call_transition_finish")
        elif op == "archive":
            entries.append(args[2])
            c.reg_write(UC_X86_REG_EAX, buffers[args[2]])
        elif op == "map_reset_cells":
            require([buffers[69]])
            if entries != [69, 46, 47] or [get(a) for a in (0x53a51, 0x53a5d, 0x53a69)] != list(buffers.values()):
                raise ValueError("map or shape changed")
            emit("map_replace", entries[0], entries[1]//2)
            emit(op)
        elif op == "pan":
            camera[:] = args
            put(0x53aa9, *camera, *camera)
            emit(op, *args)
        elif op == "focus_cell":
            put(0x53ab9, args[0]-camera[0], args[1]-camera[1])
            emit(op, *args)
        elif op == "move":
            emit(op, *args, get(0x51a83))
        elif op == "roster_restore":
            if get(0x53c03) == 30:
                emit("next_stage", 30)
            emit(op)
        elif op == "credits_setup":
            require([30])
            emit("display_mode", get(0x51a83))
            emit(op)
        else:
            if stage == 29 and ret == 0x258bb:
                if get(0x53ab9) or get(0x53abd):
                    raise ValueError("credit focus not reset")
                emit("view_set", *(get(0x53aa9+4*i) for i in range(4)))
            emit(op, *args)
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for addr in calls:
        cpu.hook_add(UC_HOOK_CODE, observe, begin=addr, end=addr)
    cpu.emu_start(start, stop, count=10000)
    if (cpu.reg_read(UC_X86_REG_EIP) != stop or cpu.reg_read(UC_X86_REG_ESP) != STACK-36 or
            get(STACK-32) != following or frame != (10 if stage == 22 else 9)):
        raise AssertionError("unexpected presentation count or dialogue endpoint")
    return events, finish


def check_transition_finish(nodes, expected):
    key = "delay_initial"
    for op, args in expected:
        node = nodes[key]
        if (node["op"], node["args"]) != (op, args):
            raise ValueError(f"{key}: transition tail differs")
        key = node["on"]["next"]
    if nodes[key]["op"] != "end":
        raise ValueError("incomplete transition tail")
    return len(expected)


def original_shake(image):
    """第 28 关对白 14 返回到调用对白 15，保留震屏和闪光函数内部的真实循环。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP

    cpu = with_stack_check_stub(image)
    scratch = 0x90000
    source = scratch+32904
    cpu.mem_write(0x53a49, struct.pack("<I", scratch))
    cpu.mem_write(0x53aa9, struct.pack("<II", 9, 9))
    cpu.mem_write(0x51a83, struct.pack("<I", 1))
    cpu.reg_write(UC_X86_REG_ESP, STACK-36)
    cpu.mem_write(STACK-36, struct.pack("<9I", 0, 14, 0xa0000, 320, 205, 76, 74, 19, 1))
    events = []
    counts = {0x11eee: 6, 0x11cac: 1, 0x11eb0: 6, 0x11df2: 3, 0x3790a: 1}

    def observe(c, address, length, _):
        sp = c.reg_read(UC_X86_REG_ESP)
        n = counts[address]+1
        ret, *args = struct.unpack("<"+"I"*n, c.mem_read(sp, 4*n))
        if not (0x24b4d < ret < 0x24bde or 0x25633 < ret < 0x256d7 or 0x361b0 < ret < 0x36214):
            raise ValueError(f"unexpected caller {ret:#x}")
        if address == 0x11eee:
            if args != [source, 456, 13, 9, 9, 9] or any(c.mem_read(0x51a83, 4)):
                raise ValueError("different shake view")
        elif address == 0x11cac:
            if args != [0] or ret != 0x24b8c:
                raise ValueError("different shake setup")
            events.append(("cin_shake_prepare", []))
        elif address == 0x11eb0:
            row, remainder = divmod(args[2]-source, 456)
            if row not in (0, 1) or remainder or args != [656644, 320, source+row*456, 456, 312, 192]:
                raise ValueError("different shake blit")
            events.extend([("cin_shake_frame", [row]), ("cin_present", [])])
        else:
            events.append(("palette_add" if address == 0x11df2 else "delay", args))
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for va in counts:
        cpu.hook_add(UC_HOOK_CODE, observe, begin=va, end=va)
    cpu.emu_start(0x25633, 0x256d7, count=50000)
    if (cpu.reg_read(UC_X86_REG_EIP) != 0x256d7 or cpu.reg_read(UC_X86_REG_ESP) != STACK-36 or
            struct.unpack("<8I", cpu.mem_read(STACK-32, 32)) != (15, 0xa0000, 320, 205, 76, 74, 19, 1)):
        raise ValueError("incomplete scene or unexpected next dialogue")
    return events


def original_focus(image, camera, start, target):
    """运行 dialog_box_open 的非零气泡分支，停在移镜结束、标记动画开始之前。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP

    cpu = with_stack_check_stub(image)
    cpu.mem_write(0x53aa9, struct.pack("<8I", 9, camera, 15, start, 6, start-camera, 31, 64))
    cpu.mem_write(0x51a83, struct.pack("<I", 1))
    cpu.mem_write(STACK, struct.pack("<IIII", STOP, 15, target, 2))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    rows = []
    counts = Counter()

    def observe(c, address, length, _):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, arg = struct.unpack("<II", c.mem_read(sp, 8))
        if not (0x11b48 <= ret < 0x11cac or 0x12cea <= ret < 0x12d7f):
            raise ValueError(f"unexpected focus caller {ret:#x}")
        if any(c.mem_read(0x51a83, 4)):
            raise ValueError("dialogue must suppress the cursor throughout the move")
        if address == 0x11cac:
            if arg != 0:
                raise ValueError("unexpected redraw mode")
            rows.append(struct.unpack("<I", c.mem_read(0x53aad, 4))[0])
        counts[address] += 1
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for va in (0x11cac, 0x17aa9, 0x4e381):
        cpu.hook_add(UC_HOOK_CODE, observe, begin=va, end=va)
    # 0x165ac 调用 0x12cea 后恢复 dword_51A83。到此不执行实际 VGA、键盘或计时函数。
    cpu.emu_start(0x165ac, 0x165e8, count=10000)
    if (cpu.reg_read(UC_X86_REG_EIP) != 0x165e8 or cpu.mem_read(0x51a83, 4) != b"\x01\0\0\0"
            or struct.unpack("<II", cpu.mem_read(0x53ab1, 8)) != (15, target)):
        raise ValueError("incomplete focus move")
    return [camera, start, target, counts[0x4e381], counts[0x17aa9], *rows]


def check_focus(image, probe):
    observed = probe.read_text(encoding="utf-8-sig").splitlines() if isinstance(probe, Path) else probe
    cases = ((8, 10, 60), (54, 60, 10), (9, 10, 60))
    if len(observed) != len(cases):
        raise ValueError("incomplete SDL focus probe")
    results = []
    for line, case in zip(observed, cases):
        values = original_focus(image, *case)
        if line.split() != ["focus", *map(str, values)]:
            raise ValueError(f"unexpected SDL focus trace for {case}")
        results.append(dict(camera=values[0], start=values[1], target=values[2],
                            key_clears=values[3], tick_delays=values[4], redraw_rows=values[5:]))
    return results


def original_ani0(image, archive):
    """按 0x24336 参数运行 animation_play，保留 AFM 字节码、外层循环和逐帧数据。"""
    from hashlib import sha256
    from PIL import Image
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP

    cpu = with_stack_check_stub(image)
    cpu.mem_map(0xa0000, 0x10000)
    cpu.mem_write(STACK, struct.pack("<4I", STOP, 0, 15, 0))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    palette, buffer, handle = 0x89000, 0x90000, 1
    file_pos = 0
    end = struct.unpack_from("<I", archive, 10)[0]
    inputs = {0x3706e: 1, 0x37324: 2, 0x37940: 3, 0x373ca: 4, 0x3790a: 1,
              0x4e381: 0, 0x3759c: 1, 0x3776e: 1}
    frames = []
    clears = 0
    freed = []

    def observe(c, address, length, _):
        nonlocal file_pos, clears
        sp = c.reg_read(UC_X86_REG_ESP)
        n = inputs[address]+1
        ret, *args = struct.unpack("<"+"I"*n, c.mem_read(sp, 4*n))
        if not 0x20421 < ret < 0x205b4:
            raise ValueError(f"unexpected animation caller {ret:#x}")
        value = 0
        if address == 0x3706e:
            value = {768: palette, 64000: buffer}[args[0]]
        elif address == 0x37324:
            if image[args[0]:args[0]+8] != b"ANI.DAT\0" or image[args[1]:args[1]+3] != b"rb\0":
                raise ValueError("wrong archive")
            value = handle
        elif address == 0x37940:
            if args[0] != handle or args[2] != 0:
                raise ValueError("wrong seek")
            file_pos = args[1]
        elif address == 0x373ca:
            dest, size, value, fd = args
            if size != 1 or fd != handle or file_pos+value > end:
                raise ValueError("unexpected read")
            if value:
                c.mem_write(dest, archive[file_pos:file_pos+value])
            file_pos += value
        elif address == 0x3790a:
            if args != [15] or clears != len(frames)+1:
                raise ValueError("unexpected delay or buffer clear")
            pixels = bytes(c.mem_read(0xa0000, 64000))
            dac = bytes(c.mem_read(palette, 768))
            frame = Image.frombytes("P", (320, 200), pixels)
            frame.putpalette([v << 2 | v >> 4 for v in dac])
            frames.append(dict(index=len(frames), end=file_pos, wait_ms=args[0],
                               indices=sha256(pixels).hexdigest(), dac=sha256(dac).hexdigest(),
                               rgb=sha256(frame.convert("RGB").tobytes()).hexdigest()))
        elif address == 0x4e381:
            clears += 1
        elif address == 0x3776e:
            freed.append(args[0])
        elif args != [handle]:
            raise ValueError("unexpected close")
        c.reg_write(UC_X86_REG_EAX, value)
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for va in inputs:
        cpu.hook_add(UC_HOOK_CODE, observe, begin=va, end=va)
    cpu.emu_start(0x20421, 0x19518, count=30000000)
    if (cpu.reg_read(UC_X86_REG_EIP) != 0x19518 or file_pos != end or len(frames) != 96
            or clears != 97 or freed != [palette, buffer]):
        raise ValueError(f"incomplete AFM: {len(frames)} frames, {file_pos} vs {end}, {clears} clears")
    return frames


def check_ani0(image, probe):
    from hashlib import sha256
    import subprocess

    archive = ORIGINAL/"ANI.DAT"
    rows = original_ani0(image, archive.read_bytes())
    stream = subprocess.check_output([str(probe.resolve(strict=True)), "--ani0"], cwd=ORIGINAL.parent, timeout=30)
    stride = 64000+768
    if len(stream) != len(rows)*stride:
        raise ValueError("incomplete SDL AFM stream")
    for i, row in enumerate(rows):
        pixels = stream[i*stride:i*stride+64000]
        palette = stream[i*stride+64000:(i+1)*stride]
        if sha256(pixels).hexdigest() != row["indices"] or sha256(palette).hexdigest() != row["dac"]:
            raise ValueError(f"SDL AFM mismatch at frame {i}")
    return dict(archive=sha(archive), program=sha(probe), stream=sha256(stream).hexdigest(), frames=rows)


def original_flashes(image):
    """执行第 26 关物品齐全分支的六个 0x25052 循环，保留调用者的实参和间隔。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP

    cpu = with_stack_check_stub(image)
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    events = []
    calls = {0x11df2: ("palette_add", 3), 0x3790a: ("delay", 1), 0x15f84: ("text", 9)}

    def observe(c, address, length, _):
        op, count = calls[address]
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, *args = struct.unpack("<"+"I"*(count+1), c.mem_read(sp, 4*(count+1)))
        if not (0x25052 < ret < 0x25089 or 0x25240 < ret < 0x252dd):
            raise ValueError(f"unexpected caller {ret:#x}")
        if op == "text":
            if args[1:] != [12, 655360, 320, 205, 76, 74, 19, 1]:
                raise ValueError("wrong dialogue")
            args = [args[1]]
        events.append((op, args))
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for va in calls:
        cpu.hook_add(UC_HOOK_CODE, observe, begin=va, end=va)
    cpu.emu_start(0x25240, 0x252dd, count=20000)
    if cpu.reg_read(UC_X86_REG_EIP) != 0x252dd or cpu.reg_read(UC_X86_REG_ESP) != STACK:
        raise ValueError("incomplete flash sequence")
    return events


def check_flashes(nodes, expected):
    start, = [n for n in nodes.values() if n["op"] == "text" and n["args"] == [11]]
    key = start["on"]["next"]
    found = []
    for op, args in expected:
        node = nodes[key]
        if (node["op"] != op or node.get("args", []) != args or node["on"].get("error") != "failed"
                or node["views"] != ["logic", "present"]):
            raise ValueError(f"{key}: {node['op']} {node.get('args')} vs {op} {args}")
        found.append(dict(node=key, operation=op, arguments=args))
        key = node["on"]["next"]
    if nodes[key]["op"] != "bank80_validate":
        raise ValueError("different transition after six flashes")
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, type=Path)
    cases = parser.add_mutually_exclusive_group()
    cases.add_argument("--focus-probe", type=Path, help="fd2_scene_handoff_test --dialog-focus 的输出")
    cases.add_argument("--shake", action="store_true", help="第 28 关对白片段 14 和 15 之间的演出")
    cases.add_argument("--flashes", action="store_true", help="第 26 关物品齐全路线的六次闪光")
    cases.add_argument("--late-scene", type=int, choices=(22, 29), help="第 22 关换图或第 29 关转入片尾")
    cases.add_argument("--ani0-probe", type=Path, help="第 20 关动画的 fd2_scene_cinematic_test 程序")
    args = parser.parse_args()
    exe = ORIGINAL/"FD2.EXE"
    image, fixups = checked_image(exe, args.image)
    if args.ani0_probe:
        print(json.dumps(dict(original=sha(exe), image=sha(args.image), fixups=fixups,
                              **check_ani0(image, args.ani0_probe)), indent=2))
        return
    if args.focus_probe:
        results = check_focus(image, args.focus_probe)
        print(json.dumps(dict(original=sha(exe), image=sha(args.image), fixups=fixups,
                              probe=sha(args.focus_probe), moves=results), indent=2))
        return
    files, routes, _ = inventory()
    finish = []
    if args.late_scene:
        expected, finish = original_late_scene(image, args.late_scene)
        _, _, nodes = routes[f"stage.source.victory.{args.late_scene:03}"]
        if args.late_scene == 29:
            events = check_movie(nodes, expected, fragment=10, following=0)
            check_transition_finish(routes["stage.palette.transition.finish"][2], finish)
        else:
            events = check_movie(nodes, expected, fragment=16)
    elif args.flashes:
        _, _, nodes = routes["stage.source.victory.026"]
        events = check_flashes(nodes, original_flashes(image))
    elif args.shake:
        _, _, nodes = routes["stage.source.victory.028"]
        events = check_movie(nodes, original_shake(image), fragment=14)
    else:
        _, _, nodes = routes["stage.source.victory.020"]
        events = check_movie(nodes, original_movie(image))
    result = dict(original=sha(exe), image=sha(args.image), fixups=fixups, stage=files["stage"],
                  counts=Counter(r["operation"] for r in events), events=events)
    if args.late_scene:
        result.update(scene=args.late_scene, transition_finish=finish,
                      delay_ms=sum(a[0] for op, a in expected+finish if op == "delay"),
                      bios_ticks=sum(a[0] for op, a in expected+finish if op == "delay_ticks"))
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
