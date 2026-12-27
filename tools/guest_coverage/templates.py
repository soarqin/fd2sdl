"""从原版 EXE 和关卡表构造测试用单位，不读取历史存档或进程快照。"""

import json
from pathlib import Path
from struct import pack, unpack_from
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tools/ida")]
from original_trace import original, digest
from fdps.index_inputs import iter_resources


def validate(folder, game):
    manifest, section = (
        ("formats/original-reference.json", "files")
        if game == "fd2"
        else ("fdps/reference-identity.json", "installation")
    )
    required = json.loads((ROOT / "docs" / manifest).read_bytes())[section]
    for name, info in required.items():
        if game == "fdps" and name == "FDE.SAV":
            continue  # 安装目录中的存档会随玩家进度变化，重建时不读取。
        path = folder / name
        if digest(path) != info["sha256"]:
            raise ValueError(f"wrong reference file {path}")


def fd2_units(home, players):
    # 与 verify_f1_boundaries 共用构造器。显式填零仅用于构造新档，不假设原版堆初值。
    from verify_f1_boundaries import machine
    from run_original_comparison import archive_entry

    image, _ = original("fd2", home / "FD2.EXE")
    field = (home / "FDFIELD.DAT").read_bytes()
    cpu, put, run, (_, roster, meta, placement) = machine(image)
    for who in range(32):
        put(0x53BFB, 0)
        players[f"hero{who}"] = run(0x112A5, [who], target=roster, preload=0)["record"]
    cpu.mem_write(0x53AFA, b"\x01")
    for stage in range(30):
        data = bytes(archive_entry(field, stage * 3 + 1))
        places = bytes(archive_entry(field, stage * 3 + 2))
        cpu.mem_write(meta, data)
        cpu.mem_write(placement, places)
        put(0x53C03, stage)
        units = []
        for i in range(data[2]):
            put(0x53BEB, 0)
            units.append(run(0x10C50, [i, 0], preload=0)["record"])
        yield data, units


def fdps_builders(home, stages):
    # sub_23830 读取 COD，按模板顺序调用 sub_232B0。沿用倒地探针的文件、内存及图标替身。
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP
    from verify_fdps_callbacks import machine, ACTORS, put

    image, _ = original("fdps", home / "FDPS.EXE")
    entries = dict(iter_resources(home / "FIELD.VFS", ".DAT"))
    cods = dict(iter_resources(home / "FIELD.VFS", ".COD"))
    layers = dict(iter_resources(home / "FIELD1.VFS", ".MPL"))
    tables = dict(iter_resources(home / "MISC.VFS", ".DAT"))
    for stage in stages:
        # 留一个空槽走已有队伍的追加路径，免去第一次调用 DOS 堆分配器。
        cpu = machine(image, bytes(80), stage, 1)
        cpu.mem_map(0x400000, 0x80000)
        data = bytes(entries[f"FIELD.VFS/MAP{stage:02}.DAT"])
        put(cpu, 0x6013C, 0x400000)
        mpl = layers[f"FIELD1.VFS/M{stage:02}0.MPL"]
        put(cpu, 0x69CB0, 0x460000)
        cpu.mem_write(0x460000, bytes(mpl))
        put(cpu, 0x60144, 0x470000)
        cpu.mem_write(0x470000, bytes(mpl[7:11]))
        cpu.mem_write(0x400000, data)
        cpu.mem_write(0x410000, bytes(cods[f"FIELD.VFS/MAP{stage:02}.COD"]))
        for i, (ptr, key) in enumerate(
            ((0x63FE0, "ITEM"), (0x63FD4, "ENEMYDAT"), (0x63FD8, "FRIAPRDA"), (0x63FEC, "FRILEVUP"))
        ):
            base = 0x420000 + 0x10000 * i
            put(cpu, ptr, base)
            cpu.mem_write(base, bytes(tables[f"MISC.VFS/{key}.DAT"]))

        def hook(c, pc, length, _):
            sp = c.reg_read(UC_X86_REG_ESP)
            ret, a, b, d = unpack_from("<4I", c.mem_read(sp, 16))
            value = 0
            if pc in (0x4265E, 0x39AB0):
                value = 1
            elif pc == 0x29400:
                assert d == 0x60140
                put(c, d, 0x410000)
            elif pc == 0x4308C:
                assert a in (0, ACTORS) and b <= 96 * 80
                value = ACTORS
            c.reg_write(UC_X86_REG_EAX, value)
            c.reg_write(UC_X86_REG_EIP, ret)
            c.reg_write(UC_X86_REG_ESP, sp + 4)

        for pc in (0x4265E, 0x39AB0, 0x42D41, 0x29400, 0x428BE, 0x3D478, 0x4308C, 0x23050, 0x567B3):
            cpu.hook_add(UC_HOOK_CODE, hook, begin=pc, end=pc)
        yield stage, data, cpu


def fdps_units(home, players):
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    from verify_fdps_callbacks import ACTORS, STACK, RETURN, put, word

    for stage, data, cpu in fdps_builders(home, range(30)):
        # 只在构造器的临时 MAP 中合并到第 0 组，一次按原表顺序生成所有模板，坐标取固定模式。
        batch = bytearray(data)
        for i in range(data[2]):
            batch[0x83 + 26 * i + 21] = 0
        cpu.mem_write(0x400000, bytes(batch))
        sp = STACK + 0xFF00
        if stage == 0:
            # sub_20E90 @0x20e9e 以角色 0 调用 sub_23BC0。名册在独立零初始化区，
            # 不继承本机 FDE.SAV 的进度，也不复制原堆中未写入的字节。
            roster = 0x47F000
            put(cpu, 0x64108, roster)
            put(cpu, 0x64114, 0)
            cpu.mem_write(sp, pack("<II", RETURN, 0))
            cpu.reg_write(UC_X86_REG_ESP, sp)
            cpu.emu_start(0x23BC0, RETURN, count=100000)
            assert cpu.reg_read(UC_X86_REG_EIP) == RETURN and word(cpu, 0x64114) == 1
            players["hero0"] = bytes(cpu.mem_read(roster, 80))
            put(cpu, 0x64114, 0)
        cpu.mem_write(sp, pack("<4I", RETURN, stage, 0, 1))
        cpu.reg_write(UC_X86_REG_ESP, sp)
        cpu.emu_start(0x23830, RETURN, count=5000000)
        assert cpu.reg_read(UC_X86_REG_EIP) == RETURN and word(cpu, 0x60150) == data[2] + 1, stage
        yield data, [bytes(cpu.mem_read(ACTORS + 80 * (i + 1), 80)) for i in range(data[2])]
