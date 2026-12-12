"""执行 FDPS.EXE 的命中与伤害例程，遍历带背景动画法术的投点、幸存与击倒。"""
from hashlib import sha256
import json
from pathlib import Path
from struct import pack, unpack_from
import sys

from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_ESP
from verify_fdps_stage17_victory import ACTORS, ROOT, RETURN, STACK, decode_save, machine, read_model, relocate, run_to
from fdps.index_inputs import iter_resources
from fdps.verify_field_damage_session import duel_parameters, status13_cases


def advance(seed):
    return (1103515245*seed+12345) & 0xffffffff


def spell_machine(image, actors, stage, tables):
    cpu = machine(image, actors, stage, len(actors)//80)
    cpu.mem_map(0x400000, 0x3000)
    # sub_18B10、sub_18B70、sub_18BD0 分别从这三个指针索引原版表。
    for i, (ptr, name) in enumerate(((0x63fd4,"ENEMYDAT"), (0x63fd0,"PROMAP"), (0x63ff0,"MAGICDAT"))):
        table = 0x400000 + i*0x1000
        cpu.mem_write(ptr, pack("<I",table))
        cpu.mem_write(table, bytes(tables[f"MISC.VFS/{name}.DAT"]))
    return cpu


def verify_status13(image, tables, install, folder):
    state = json.loads((folder / "report.json").read_bytes())["states"]
    actors = decode_save(folder / "fixture.sav")[0x12a3:0x12a3+67*80]
    cpu = spell_machine(image, actors, 26, tables)
    count = 0
    for (seed, *_), initial, amounts, final, expected in status13_cases(folder, install, state):
        cpu.mem_write(ACTORS, initial)
        cpu.mem_write(0x6039c, pack("<I", seed))
        cpu.mem_write(0x69cec, pack("<I", 0))
        for slot, amount in enumerate(amounts):
            cpu.mem_write(STACK+0xff00, pack("<4I", RETURN, 12, slot, 13))
            cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
            run_to(cpu, 0x28320, RETURN)
            damage = cpu.reg_read(UC_X86_REG_EAX)
            assert damage == amount
            if damage:
                cpu.mem_write(STACK+0xff00, pack("<2I", RETURN, slot))
                cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
                run_to(cpu, 0x28ee0, RETURN)
        assert cpu.mem_read(ACTORS, len(actors)) == expected and cpu.mem_read(0x6039c, 4) == pack("<I", final)
        assert cpu.mem_read(0x69cec, 4) == bytes(4)
        count += 1
    assert count == 72
    return count


def verify(install, references):
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())["installation"]
    for name in ("FDPS.EXE", "MISC.VFS"):
        assert sha256((install / name).read_bytes()).hexdigest() == identity[name]["sha256"]
    _, objects, _, raw, fixups = read_model((install / "FDPS.EXE").read_bytes())
    image = relocate(raw, fixups, {obj.index: obj.relbase for obj in objects})
    tables = dict(iter_resources(install / "MISC.VFS", ".DAT"))
    enemies = tables["MISC.VFS/ENEMYDAT.DAT"]
    seeds = {}
    for seed in range(2000):
        hit = advance(seed)
        seeds.setdefault((hit >> 16 & 32767) % 100, (seed, hit))
    assert len(seeds) == 100
    checked = 0
    for spell in (26,27,28,29,30,31,34,35,36,38,39):
        folder = references / f"field-spell{spell}"
        fixture = folder / "fixture.sav"
        report = json.loads((folder / "report.json").read_bytes())
        assert report["passed"] and report["case"] == folder.name
        assert sha256(fixture.read_bytes()).hexdigest() == report["fixture"]["sha256"]
        actors = decode_save(fixture)[0x12a3:0x12a3+52*80]
        cpu = spell_machine(image, actors, 27, tables)
        caster = report["states"]["caster"]
        for slot in report["states"]["targets"]:
            cpu.mem_write(ACTORS, actors)
            off = slot*80
            base, chance, *_ = duel_parameters(install, actors, caster, slot, spell)
            original_hp, maximum = unpack_from("<HH",actors,off+64)
            reward = enemies[(actors[off+7]-60)*10+9]*actors[off+33]
            assert base > 0 and actors[off+6] == 0
            for hp in (original_hp, 1):
                for chance_roll, (seed, hit) in seeds.items():
                    did_hit = chance_roll < chance
                    final = advance(hit) if did_hit else hit
                    amount = base*9//10 + base*((final >> 16 & 32767) % 100)//1000 if did_hit else 0
                    remaining = max(0,hp-amount)
                    expected = bytearray(actors)
                    expected[off+64:off+66] = pack("<H", remaining)
                    cpu.mem_write(ACTORS+off+64, pack("<H",hp))
                    cpu.mem_write(0x69cec, pack("<I",0))
                    cpu.mem_write(0x6039c, pack("<I",seed))
                    cpu.mem_write(STACK+0xff00, pack("<4I",RETURN,caster,slot,spell))
                    cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
                    run_to(cpu, 0x28320, RETURN)
                    assert cpu.reg_read(UC_X86_REG_EAX) == amount and cpu.mem_read(0x6039c,4) == pack("<I",final)
                    points = reward*amount//maximum if remaining else reward
                    assert cpu.mem_read(0x69cec,4) == pack("<I",points) and cpu.mem_read(ACTORS,len(actors)) == expected
                    checked += 1
    print(f"FDPS.EXE 0x28320/0x28460: {checked} hit, damage, RNG, HP and reward checks passed for 11 spells.")
    total = sum(verify_status13(image, tables, install, references / f"field-ai-spell13-{mode}") for mode in ("map", "duel"))
    print(f"FDPS.EXE 0x28320/0x28ee0: {total} two-target spell 13 casts match damage, status, RNG and all 5360 actor bytes.")


if __name__ == "__main__":
    verify(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
