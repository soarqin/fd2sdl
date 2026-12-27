"""原版空操作、事件 84 的策略范围与第 26 关排程。仅执行表内入口。"""
import json
from pathlib import Path
from struct import pack, unpack_from
import sys

from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EBX, UC_X86_REG_EIP, UC_X86_REG_ESP

from fd2_original_cpu import STACK, STOP, checked_image, with_stack_check_stub
from run_original_comparison import archive_entry

ROOT = Path(__file__).resolve().parents[1]
TABLE, FLAGS, ACTIVE = 0x90000, 0x91000, 0x92000


def execute(image, metadata, entry, *, turn=1, side=0, count=0):
    cpu = with_stack_check_stub(image)
    cpu.mem_write(TABLE, metadata)
    actors = bytearray(96*80)
    for slot in range(96):
        actors[slot*80+52:slot*80+54] = bytes(((slot % 16)*16+3, slot))
    cpu.mem_write(ACTIVE, bytes(actors))
    for ptr, value in ((0x53a55, TABLE), (0x53ad5, FLAGS), (0x53bef, turn), (0x53a45, ACTIVE), (0x53beb, count)):
        cpu.mem_write(ptr, pack("<I", value))
    cpu.mem_write(STACK, pack("<II", STOP, side))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    dispatches, flashes, writes = [], [], []

    def observe(c, pc, size, _):
        if pc == 0x1a85a:
            code = c.reg_read(UC_X86_REG_EAX)
            dispatches.append((c.reg_read(UC_X86_REG_EBX), code))
            if code >= 90:
                c.emu_stop()
        elif pc == 0x35b78:
            sp = c.reg_read(UC_X86_REG_ESP)
            ret, x, y, group = unpack_from("<4I", c.mem_read(sp, 16))
            flashes.append((x, y, group))
            c.reg_write(UC_X86_REG_ESP, sp+4)
            c.reg_write(UC_X86_REG_EIP, ret)

    def changed(c, access, address, size, value, _):
        if not STACK-256 <= address < STACK:
            writes.append((c.reg_read(UC_X86_REG_EIP), address, size, value))

    for pc in (0x1a85a, 0x35b78):
        cpu.hook_add(UC_HOOK_CODE, observe, begin=pc, end=pc)
    cpu.hook_add(UC_HOOK_MEM_WRITE, changed)
    cpu.emu_start(entry, STOP, count=5000)
    end = cpu.reg_read(UC_X86_REG_EIP)
    if turn == 255 and side == 0:
        assert end == 0x1a85a and dispatches == [(0, 63), (1, 65), (2, 255)]
        assert flashes == [(3, 27, 1), (15, 27, 2)]
        assert writes == [(0x35d11, TABLE+3, 1, 255), (0x35d19, FLAGS+16, 1, 1)]
    else:
        assert end == STOP and cpu.reg_read(UC_X86_REG_ESP) == STACK+4
        assert not dispatches and not flashes
        expected = []
        for slot in range(16, count):
            index = slot*80+52
            actors[index] &= 0xf0
            expected.append((0x34526, ACTIVE+index, 1, actors[index]))
        assert writes == expected and cpu.mem_read(ACTIVE, len(actors)) == actors
    return dict(entry=entry, turn=turn, side=side, count=count, stop=end, calls=dispatches,
                flashes=flashes, writes=writes)


def verify(path):
    folder = ROOT / "original_game"
    image, _ = checked_image(folder/"FD2.EXE", path)
    field = (folder/"FDFIELD.DAT").read_bytes()
    metadata = archive_entry(field, 26*3+1)
    assert metadata[3:12] == bytes((255, 63, 0, 255, 65, 0, 255, 255, 0))
    slots = unpack_from("<90I", image, 0x51b91)
    assert slots[84:] == (0x36416, 0x3642e, 0x36439, 0x36440, 0x36447, 0x3644e)
    return dict(unused=[execute(image, metadata, pc) for pc in slots[85:]],
                strategies=[execute(image, metadata, slots[84], count=n) for n in (16, 17, 63, 80, 96)],
                schedule=[execute(image, metadata, 0x1a813, turn=t, side=s)
                          for t, s in ((254, 0), (255, 1), (255, 0))])


if __name__ == "__main__":
    print(json.dumps(verify(Path(sys.argv[1]))))
