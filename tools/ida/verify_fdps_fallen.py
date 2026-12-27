"""用实录活动档比较倒地分派、对白边界、增援和地形，不执行中间的随机战斗。

sub_26180 @0x26180 取掉落，sub_1D990 @0x1d990 经 0x601c4 分派。
sub_23830 @0x23830、sub_232B0 @0x232b0、sub_2E910 @0x2e910 运行原指令。
磁盘、分配、图标载入和画面输出只提供受控替身。
"""
from hashlib import sha256
import json
from pathlib import Path
from struct import pack, unpack_from
import subprocess
import sys
from zlib import crc32

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP

from verify_fdps_callbacks import (ACTORS, RETURN, ROOT, STACK, STATE, STRIDE, TABLE, decode_save,
                                   iter_resources, machine, original, put, word)

# 关卡号、按次序置零 HP 的单位、原录制中的存档摘要。关卡 25 先部署第 2 组。
CASES = [
    (5, [12], "80b23ba8690b9e6451796ff8614d4b060faa2c8080ce93debdfae9fbc11c1424"),
    (7, [14], "8c8913963ec87e66c6cbc9ad81385df32623c518e481fe5363b43de6e7a61d46"),
    (12, [37], "6cb73518f3e6a1e65d9b61b8c74fd2fa98883da72bdda7c482be1dd3aa2e2e1c"),
    (14, [16], "fdff3763257b4dbd8e1baf1cee30fe59802345aa3ff280f40e071bb5a5cf5991"),
    (25, list(range(80, 87)), "13b915d65a4927ad11cb9f9059e6b5bb42c42bab520228ba88dd8a15500c16c0"),
    (26, [13, 14, 15, 16], "dd9f935bf335b890758cdc20b5b18c8adf36bee09a34ff93483579b7a5c53396"),
    (29, [12, 13], "112dda00d5d9d8c03b2a426aa8ff2f6ec3f521f865babbeb9dbc83dafc57c9d8"),
]


def compare(image, assets, stage, plain, kills, lines):
    count = plain[0x30c4]
    initial = plain[0x12a3:0x12a3+count*STRIDE]
    cpu = machine(image, initial, stage, count)
    # sub_232B0 新建单位时没有写满记录。逐次记录原指令实际写入的偏移，不能把零填充当作原版默认值。
    writes = set()

    def observe_write(c, access, address, length, value, context):
        writes.update(range(address - ACTORS, address - ACTORS + length))

    cpu.hook_add(UC_HOOK_MEM_WRITE, observe_write, begin=ACTORS+count*STRIDE, end=ACTORS+96*STRIDE-1)
    cpu.mem_write(STATE, plain[0x30a3:0x30c3])
    camera = (0x69ce4, 0x69ce0, 0x69cd4, 0x69ccc)
    for addr, cell in zip(camera, plain[0x30c6:0x30ca], strict=True):
        put(cpu, addr, cell*24)
    cpu.mem_map(0x400000, 0x100000)
    arena = 0x400000

    def allocate(ptr, data):
        nonlocal arena
        base = arena
        arena += (len(data) + 15) & ~15
        assert arena <= 0x500000
        cpu.mem_write(base, bytes(data))
        if ptr:
            put(cpu, ptr, base)
        return base

    allocate(0x6013c, plain[:0x8a3])
    cod = allocate(None, assets[f"FIELD.VFS/MAP{stage:02}.COD"])
    mpl = assets[f"FIELD1.VFS/M{stage:02}0.MPL"]
    dtl = assets[f"FIELD1.VFS/M{stage:02}.DTL"]
    w, h = unpack_from("<HH", mpl, 7)
    dw, dh = unpack_from("<HH", dtl, 7)
    tiles = allocate(0x69cb0, mpl) + 11
    detail = allocate(0x60148, dtl) + 16
    allocate(0x69c98, assets[f"FIELD2.VFS/ATTR{stage:02}0.DAT"])
    allocate(0x60144, pack("<HH", w, h) + bytes(w*h*2))
    for addr, key in ((0x63fe0, "ITEM"), (0x63fd4, "ENEMYDAT"), (0x63fd8, "FRIAPRDA"), (0x63fec, "FRILEVUP")):
        allocate(addr, assets[f"MISC.VFS/{key}.DAT"])
    icons = list(dict.fromkeys(initial[7::STRIDE]))
    rows, frames = [], []
    active_event = 0

    def checkpoint(fragment):
        for _, frame in frames:
            sample = next(lines).split()
            assert sample[0] == "focus" and list(map(int, sample[1:])) == frame, (stage, frame, sample)
        actual = next(lines).split()
        size = word(cpu, 0x60150)
        units = bytes(cpu.mem_read(ACTORS, size*STRIDE))
        state = bytes(cpu.mem_read(STATE, 32))
        x, y = units[30*STRIDE:30*STRIDE+2] if frames else (0, 0)
        holds = sum(ret == 0x371b5 for ret, _ in frames)
        expected = [active_event, fragment, holds, x, y, crc32(cpu.mem_read(tiles, 2*w*h)),
                    crc32(cpu.mem_read(detail, dw*dh)), size]
        assert len(actual) == 10 and list(map(int, actual[:8])) == expected, (stage, actual[:8], expected)
        assert actual[8] == state.hex(), (stage, fragment, "map state")
        sdl = bytes.fromhex(actual[9])
        if units != sdl:
            diff = [(i//STRIDE, i%STRIDE, a, b) for i, (a, b) in enumerate(zip(units, sdl, strict=True)) if a != b]
            raise AssertionError((stage, fragment, "actor bytes", len(diff), diff[:8]))
        rows.append(dict(checkpoint=expected, units_sha256=sha256(units).hexdigest(), flags=state.hex(),
                         focus=list(frames)))
        frames.clear()

    def hook(c, pc, length, _):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, a, b, d = unpack_from("<4I", c.mem_read(sp, 16))
        value = 0
        if pc in (0x4265e, 0x39ab0):
            value = 1
        elif pc == 0x29400:
            assert d == 0x60140
            put(c, d, cod)
        elif pc == 0x4308c:
            assert a == ACTORS and b == (word(c, 0x60150)+1)*STRIDE and b <= 96*STRIDE
            value = a
        elif pc == 0x23050:
            if a not in icons:
                icons.append(a)
            value = icons.index(a)
        elif pc == 0x1ff60:
            assert d == 0xa0000
            checkpoint(b)
        elif pc == 0x2d7c0:
            assert active_event == 8 and c.mem_read(ACTORS+30*STRIDE, 2) == bytes((a//24, b//24))
            return
        elif pc == 0x2beb0:
            assert ret in (0x2da43, 0x371b5)
            frames.append((ret, [word(c, addr) for addr in camera]))
        elif pc == 0x23830:
            assert (a, b, d) == (stage, {0: 2, 8: 2, 43: 1, 48: 2, 49: 3}[active_event], int(active_event in (48, 49)))
            return
        c.reg_write(UC_X86_REG_EAX, value)
        c.reg_write(UC_X86_REG_EIP, ret)
        c.reg_write(UC_X86_REG_ESP, sp+4)

    for pc in (0x4265e, 0x39ab0, 0x42d41, 0x29400, 0x428be, 0x3d478, 0x4308c, 0x23050,
               0x1ff60, 0x2d7c0, 0x2beb0, 0x23830, 0x567b3):
        cpu.hook_add(UC_HOOK_CODE, hook, begin=pc, end=pc)

    def run(pc, *args):
        sp = STACK + 0xff00
        cpu.mem_write(sp, pack("<I", RETURN) + b"".join(pack("<I", a) for a in args))
        cpu.reg_write(UC_X86_REG_ESP, sp)
        try:
            cpu.emu_start(pc, RETURN, count=15000000)
        except Exception as error:
            raise ValueError((stage, active_event, hex(cpu.reg_read(UC_X86_REG_EIP)))) from error
        assert cpu.reg_read(UC_X86_REG_EIP) == RETURN and cpu.reg_read(UC_X86_REG_ESP) == sp + 4

    run(0x2e910)
    if stage == 25 and count == 80:
        run(0x23830, stage, 2, 0)
    checkpoint(0)
    for index in kills:
        actor = ACTORS + index*STRIDE
        assert index < word(cpu, 0x60150) and not cpu.mem_read(actor+5, 1)[0] & 1
        cpu.mem_write(actor + 64, bytes(2))
        pending = STACK + 0x1000
        run(0x26180, pending)
        assert cpu.reg_read(UC_X86_REG_EAX) == 1
        kind, active_event = unpack_from("<BH", cpu.mem_read(pending, 3))
        assert kind == 2 and active_event < 50
        cpu.mem_write(actor+3, bytes(1))
        cpu.mem_write(actor+5, bytes([1]))
        run(0x1d990, 0, 1, pending)
        checkpoint(0)
    if active_event in (42, 43):
        # 已经提交地图标志后再次分派，同一事件不再产生对白或追加单位。
        assert cpu.mem_read(STATE+18, 1) == b"\x01"
        run(0x1d990, 0, 1, pending)
        checkpoint(0)
        assert rows[-1] == rows[-2]
    assert next(lines, None) is None
    size = word(cpu, 0x60150)
    omitted = {}
    for index in range(count, size):
        missing = [i for i in range(STRIDE) if index*STRIDE+i not in writes]
        omitted[index] = missing
        # 未写入区只允许在确有此项原指令证据的新记录中单列。
        assert index*STRIDE in writes and index*STRIDE+64 in writes
        assert set(range(40,49)).issubset(missing), (stage, index, missing)
    rows[-1]["unwritten"] = omitted
    return rows


def verify(install, reference, probe, *, generated=None):
    image, _ = original("fdps", install/"FDPS.EXE")
    expected = json.loads((ROOT/"docs/fdps/reference-identity.json").read_bytes())["installation"]
    assets = {}
    for name, types in (("FIELD", ["COD"]), ("MISC", ["DAT"]), ("FIELD1", ["MPL", "DTL"]), ("FIELD2", ["DAT"])):
        path = install / (name + ".VFS")
        assert sha256(path.read_bytes()).hexdigest() == expected[path.name]["sha256"]
        for ext in types:
            assets.update(iter_resources(path, "." + ext))
    for stage, kills, digest in CASES:
        if generated is None:
            file = "turn-event-10/turn4/dos/FDE.SAV" if stage == 7 else f"stage{stage-1}-handoff/stage{stage}.SAV"
        else:
            file, kills, digest = generated[stage]
        save = reference / file
        assert sha256(save.read_bytes()).hexdigest() == digest
        plain = decode_save(save)
        assert plain[0x30c5] == stage
        if generated is not None:
            # sub_23050 在读档后按小像首次出现的顺序分配缓存，人工存档不携带运行时槽号。
            state = bytearray(plain)
            icons = []
            for i in range(state[0x30c4]):
                start = 0x12a3+i*STRIDE
                icon = state[start+7]
                if icon not in icons:
                    icons.append(icon)
                state[start+2] = icons.index(icon)
            plain = bytes(state)
        mode = "--loaded-fallen" if generated is not None else "--fallen"
        output = subprocess.check_output([probe, mode, install, save, *map(str, kills)], timeout=60)
        rows = compare(image, assets, stage, plain, kills, iter(output.decode("ascii").splitlines()))
        assert sha256(save.read_bytes()).hexdigest() == digest
        print(json.dumps(dict(stage=stage, source=file, digest=digest, kills=kills, rows=rows)), flush=True)


if __name__ == "__main__":
    verify(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
