"""用原版 x86 指令核对关卡 17 的胜负、物品交换和胜利脚本选择。"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_X86, UC_MODE_32
from unicorn.x86_const import (UC_X86_REG_CS, UC_X86_REG_DS, UC_X86_REG_EIP, UC_X86_REG_ES,
                               UC_X86_REG_ESP, UC_X86_REG_GDTR, UC_X86_REG_SS)

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from fd2_save_checks import decode_save
from fd2_g2_battle_oracle import checksum, crypt
from fdps.check_le import read_model, relocate

FIXTURE = "772ac8faa10244322084311a0690b317897d4ad66c4240e853dc34f24509e3a4"
ACTORS, STACK, RETURN = 0x200000, 0x300000, 0x310000
STRIDE = 80


def run_to(cpu, start, stop):
    cpu.emu_start(start, stop, count=100000)
    if cpu.reg_read(UC_X86_REG_EIP) != stop:
        raise ValueError(f"original execution did not reach {stop:#x} from {start:#x}")


def machine(image, actors, stage, actor_count):
    cpu = Uc(UC_ARCH_X86, UC_MODE_32)
    # Watcom memmove 保存并重载段寄存器，须提供 32 位平坦的数据段和栈段。
    gdt = 0x320000
    descriptors = struct.pack("<QQQ", 0, 0x00cf9a000000ffff, 0x00cf92000000ffff)
    cpu.mem_map(gdt, 0x1000)
    cpu.mem_write(gdt, descriptors)
    cpu.reg_write(UC_X86_REG_GDTR, (0, gdt, len(descriptors) - 1, 0))
    cpu.reg_write(UC_X86_REG_CS, 8)
    for register in (UC_X86_REG_DS, UC_X86_REG_ES, UC_X86_REG_SS):
        cpu.reg_write(register, 16)
    cpu.mem_map(0x10000, ((len(image) + 0xfff) & ~0xfff) - 0x10000)
    cpu.mem_write(0x10000, bytes(image[0x10000:]))
    cpu.mem_map(ACTORS, 0x2000)
    cpu.mem_write(ACTORS, bytes(actors))
    cpu.mem_map(STACK, 0x11000)
    cpu.mem_write(STACK + 0xff00, struct.pack("<I", RETURN))
    cpu.reg_write(UC_X86_REG_ESP, STACK + 0xff00)
    for address, value in ((0x69cd8, ACTORS), (0x60150, actor_count), (0x69cf4, stage), (0x69da0, 0)):
        cpu.mem_write(address, struct.pack("<I", value))
    return cpu


def check_script(image, victory, actors, expected, name):
    cpu = machine(image, actors, 17, 60)
    # sub_39E10、sub_23980 为敌人退场和名册同步。两者之前核对全活动区，再读 sub_21650 的脚本参数。
    run_to(cpu, victory, 0x3ae2d)
    assert cpu.mem_read(ACTORS, len(expected)) == expected
    run_to(cpu, 0x3ae37, 0x21650)
    stack = cpu.reg_read(UC_X86_REG_ESP)
    script = struct.unpack("<I", cpu.mem_read(stack + 4, 4))[0]
    actual = bytes(cpu.mem_read(script, 14)).split(b"\0", 1)[0].decode("ascii").upper()
    assert actual == name, (actual, name)


def write_test_save(output, plain):
    scratch = (ROOT / "build/test-artifacts").resolve(strict=True)
    references = (scratch / "dosbox-reference").resolve()
    if not output.is_relative_to(scratch) or output.is_relative_to(references):
        raise ValueError(f"Choose a test artifact path outside the original recordings: {output}")
    output.parent.mkdir(parents=True, exist_ok=True)
    checked = checksum(plain)
    encoded = crypt(checked)
    try:
        with output.open("xb") as target:
            target.write(encoded)
    except FileExistsError:
        if output.read_bytes() != encoded:
            raise ValueError(f"Different file already present: {output}") from None
    assert decode_save(output) == checked
    print(f"{output} ({len(encoded)} bytes, SHA-256 {sha256(encoded).hexdigest()})")


def write_special_fixture(output, plain, image, victory, last_enemy):
    # 从原版回合档复制。保持最后一敌、攻击者、队伍名册、三个手工槽及未知字节。
    actor_start = 0x12a3
    modified = bytearray(plain)
    for slot in range(9):
        offset = actor_start + STRIDE * slot
        modified[offset + 7] = plain[offset + 8]
    item = next(i for i in range(10, 26, 2) if plain[actor_start + i] & 0x80)
    assert item == 24
    modified[actor_start + item:actor_start + item + 2] = bytes((0, 169))

    # 只在机器码对照的内存里将最后一敌退场，交给玩家输入的磁盘存档仍保留其 338 HP。
    actors = bytearray(modified[actor_start:0x30a3])
    assert struct.unpack_from("<H", actors, last_enemy + 64)[0] == 338
    actors[last_enemy + 5] |= 1
    struct.pack_into("<H", actors, last_enemy + 64, 0)
    after = bytearray(actors)
    after[item + 1] = 219
    check_script(image, victory, actors, after, "WIN17-1.DAT")

    write_test_save(output, modified)


def verify(executable, fixture, special_output=None):
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    program = executable.read_bytes()
    assert sha256(program).hexdigest() == identity["installation"]["FDPS.EXE"]["sha256"]
    assert sha256(fixture.read_bytes()).hexdigest() == FIXTURE
    _, objects, _, flat, fixups = read_model(program)
    image = relocate(flat, fixups, {obj.index: obj.relbase for obj in objects})
    gate = struct.unpack_from("<I", image, 0x6028c + 4 * 17)[0]
    victory = struct.unpack_from("<I", image, 0x60304 + 4 * 17)[0]
    assert (gate, victory) == (0x3ad80, 0x3ada0)
    plain = decode_save(fixture)
    assert plain[0x30c3:0x30c6] == bytes((13, 60, 17))
    original = plain[0x12a3:0x30a3]
    enemies = [slot for slot in range(60)
               if original[STRIDE * slot + 6] == 0 and not (original[STRIDE * slot + 5] & 1)]
    assert enemies == [57]
    last_enemy = STRIDE * enemies[0]
    assert struct.unpack_from("<H", original, last_enemy + 64)[0] == 338
    for last_absent, leader_absent, expected in ((False, False, 0), (True, False, 2),
                                                 (False, True, 1), (True, True, 1)):
        actors = bytearray(original)
        actors[last_enemy + 5] |= last_absent
        actors[5] |= leader_absent
        cpu = machine(image, actors, 17, 60)
        run_to(cpu, gate, RETURN)
        assert struct.unpack("<I", cpu.mem_read(0x69da0, 4))[0] == expected
        assert cpu.mem_read(ACTORS, len(actors)) == actors

    # 改动只在各用例的内存副本内。物品放在第 2 格，使删除、尾项前移和新物品追加均可观察。
    for label, insert, matching, expected_trade in (
        ("natural", False, 0, False), ("item-only", True, 0, False),
        ("nine-icons-only", False, 9, False), ("last-icon-differs", True, 8, False),
        ("all-nine-and-item", True, 9, True),
    ):
        actors = bytearray(original)
        actors[last_enemy + 5] |= 1
        struct.pack_into("<H", actors, last_enemy + 64, 0)
        if insert:
            actors[12:14] = bytes((0, 169))
        for slot in range(matching):
            actors[STRIDE * slot + 7] = actors[STRIDE * slot + 8]
        if label == "last-icon-differs":
            actors[STRIDE * 8 + 5] |= 1
        expected = bytearray(actors)
        if expected_trade:
            expected[12:24] = actors[14:26]
            expected[24] = 0x80
            empty = next(i for i in range(10, 26, 2) if expected[i] & 0x80)
            expected[empty:empty + 2] = bytes((0, 219))
        name = "WIN17-1.DAT" if expected_trade else "WIN17.DAT"
        check_script(image, victory, actors, expected, name)
        print(f"{label}: {name}, {len(expected)} actor bytes match")
    if special_output:
        if any(special_output.is_relative_to(path) for path in (executable.parent, fixture.parent,
                                                                 (ROOT / "original_game").resolve())):
            raise ValueError("The test save must be outside the original installation and input directory")
        write_special_fixture(special_output, plain, image, victory, last_enemy)
    assert executable.read_bytes() == program and sha256(fixture.read_bytes()).hexdigest() == FIXTURE
    print("4/4 original field outcomes, 5/5 inventory and victory-script branches")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("fixture", type=Path, help="原版 turn-event-25/turn13/dos/FDE.SAV")
    parser.add_argument("--special-save", type=Path, help="生成可在第 13 回合打出隐藏胜利剧情的测试副本")
    args = parser.parse_args()
    verify(args.executable.resolve(strict=True), args.fixture.resolve(strict=True),
           args.special_save.resolve() if args.special_save else None)
