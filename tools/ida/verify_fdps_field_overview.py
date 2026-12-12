"""用 FDPS.EXE 和原版图块回放七级展开、十六拍阵营标记及六级收图。"""
from hashlib import sha256
import json
from pathlib import Path
from struct import pack, unpack_from
import sys
from zlib import crc32

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP
from verify_fdps_stage17_victory import ROOT, RETURN, machine, read_model, relocate, decode_save
from fdps.index_inputs import archived_entries


def replay(image, field1, field2, stage, camera, cursor, actors):
    cpu = machine(image, actors, stage, len(actors)//80)
    vga, arena = 0xa0000, 0x400000
    cpu.mem_map(vga, 0x10000)
    cpu.mem_map(arena, 0x400000)

    def allocate(data):
        nonlocal arena
        base = arena
        arena += (len(data) + 15) & ~15
        assert arena <= 0x800000
        cpu.mem_write(base, bytes(data))
        return base

    def word(address, value):
        cpu.mem_write(address, pack("<I", value))

    name = f"FIELD1.VFS/M{stage:02}0"
    for addr, suffix in ((0x69cb0, ".MPL"), (0x69c20, ".CEL")):
        data = dict(archived_entries(field1, "FIELD1.VFS", suffix))[name + suffix]
        word(addr, allocate(data))
    attrs = dict(archived_entries(field2, "FIELD2.VFS", ".DAT"))[f"FIELD2.VFS/ATTR{stage:02}0.DAT"]
    word(0x69c98, allocate(attrs))
    # sub_2BA00 另读地形权值和地形编号。全图只使用该函数记录的基础图块编号。
    unused = allocate(bytes(0x4000))
    for addr in (0x60144, 0x60148):
        word(addr, unused)
    for addr, coord in zip((0x69ce4, 0x69ce0, 0x69cd4, 0x69ccc), (*camera, *cursor), strict=True):
        word(addr, coord * 24)

    def hook(address, fn):
        cpu.hook_add(UC_HOOK_CODE, lambda *_: fn(), begin=address, end=address)

    def skip_call(result=None):
        sp = cpu.reg_read(UC_X86_REG_ESP)
        ret, = unpack_from("<I", cpu.mem_read(sp, 4))
        if result is not None:
            cpu.reg_write(UC_X86_REG_EAX, result)
        cpu.reg_write(UC_X86_REG_ESP, sp + 4)
        cpu.reg_write(UC_X86_REG_EIP, ret)

    def call_target(address):
        assert image[address] == 0xe8
        return address + 5 + unpack_from("<i", image, address+1)[0]

    def malloc():
        size, = unpack_from("<I", cpu.mem_read(cpu.reg_read(UC_X86_REG_ESP)+4, 4))
        skip_call(allocate(bytes(size)))

    hook(call_target(0x2e1ee), malloc)
    hook(call_target(0x2e5af), skip_call)
    hook(0x567b3, skip_call)
    frames = []
    def capture():
        frames.append(bytes(cpu.mem_read(vga, 64000)))

    # 捕获真实 memmove 完成后的显存，以及整批方点画完后的显存。
    for pc in (0x2e365, 0x2e504, 0x2e5a3):
        hook(pc, capture)
    def poll_key():
        word(0x69d64, 2 * len(frames))
        skip_call(0xff if len(frames) < 23 else 1)
    hook(0x567be, poll_key)
    cpu.emu_start(0x2e160, RETURN, count=150_000_000)
    assert cpu.reg_read(UC_X86_REG_EIP) == RETURN and len(frames) == 29
    assert frames[-6:] == frames[5::-1] and frames[7:15] == frames[22:14:-1]
    return crc32(b"".join(frames))


def verify(install, references):
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())["installation"]
    names = ("FDPS.EXE", "FIELD1.VFS", "FIELD2.VFS")
    exe, field1, field2 = ((install / name).read_bytes() for name in names)
    for name, data in zip(names, (exe, field1, field2), strict=True):
        assert sha256(data).hexdigest() == identity[name]["sha256"]
    _, objects, _, raw, fixups = read_model(exe)
    image = relocate(raw, fixups, {obj.index: obj.relbase for obj in objects})
    fixture = references / "stage21-handoff/stage22.SAV"
    report = json.loads((references / "field-overview/report.json").read_bytes())
    assert report["passed"] and sha256(fixture.read_bytes()).hexdigest() == report["fixture"]["sha256"]
    saved = decode_save(fixture)
    actors = saved[0x12a3:0x12a3 + saved[0x30c4]*80]
    opening = report["overviews"][0]
    assert sha256(actors).hexdigest() == opening["actors_sha256"] and saved[0x30c5] == 22
    for stage, camera, cursor, units, expected in (
        (22, opening["camera"], opening["cell"], actors, 0x72ce1f72),
        (32, [0, 0], [0, 0], b"", 0xc395c940),
    ):
        crc = replay(image, field1, field2, stage, camera, cursor, units)
        assert crc == expected, (stage, hex(crc), hex(expected))
        print(f"Map {stage}: 7 zoom frames, 16 marker frames, 6 return frames; indexed CRC32 {crc:08x}", flush=True)


if __name__ == "__main__":
    verify(*(Path(a).resolve(strict=True) for a in sys.argv[1:]))
