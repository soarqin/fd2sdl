"""用 FDPS.EXE 复算第 26 关首领自然施法、追击和反击后写出的整份存档。"""
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import pack, unpack, unpack_from
import sys

from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_ESP
from verify_fdps_duel_spells import spell_machine
from verify_fdps_stage17_victory import ACTORS, ROOT, RETURN, STACK, checksum, crypt, decode_save, read_model, relocate, run_to
from fdps.index_inputs import iter_resources


def round_machine(install, actors, stage=26):
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())["installation"]
    for name in ("FDPS.EXE", "MISC.VFS", "FIELD1.VFS", "FIELD2.VFS"):
        assert sha256((install / name).read_bytes()).hexdigest() == identity[name]["sha256"], name
    _, objects, _, raw, fixups = read_model((install / "FDPS.EXE").read_bytes())
    image = relocate(raw, fixups, {obj.index: obj.relbase for obj in objects})
    tables = dict(iter_resources(install / "MISC.VFS", ".DAT"))
    assert len(actors) % 80 == 0
    cpu = spell_machine(image, actors, stage, tables)
    field = install / "FIELD1.VFS"
    mpl = dict(iter_resources(field, ".MPL"))[f"FIELD1.VFS/M{stage:02d}0.MPL"]
    detail = dict(iter_resources(field, ".DTL"))[f"FIELD1.VFS/M{stage:02d}.DTL"]
    attrs = dict(iter_resources(install / "FIELD2.VFS", ".DAT"))[f"FIELD2.VFS/ATTR{stage:02d}0.DAT"]
    width, height = unpack_from("<HH", mpl, 7)
    # sub_2BA00 同时读取地形和占用格。两支队伍在这些格子的实际站位取自输入存档。
    grid = bytearray(bytes(mpl[7:11]) + bytes((0, 255)) * (width * height))
    for slot in range(len(actors) // 80):
        x, y = actors[80*slot:80*slot+2]
        if not actors[80*slot+5] & 1:
            grid[5 + 2*(x+width*y)] = slot
    address = STACK + 0x2000
    for pointer, data in ((0x63fe0, tables["MISC.VFS/ITEM.DAT"]), (0x69cb0, mpl), (0x69c98, attrs),
                          (0x60148, detail), (0x60144, grid)):
        assert address + len(data) <= STACK + 0xf000
        cpu.mem_write(pointer, pack("<I", address))
        cpu.mem_write(address, bytes(data))
        address += (len(data) + 3) & ~3
    return cpu


def verify(install, recording, run):
    sums = dict(line.split("  ", 1)[::-1] for line in (recording / "SHA256SUMS").read_text().splitlines())
    for name in ("report.json", "fixture.sav", "round13.SAV", "AFTER-ACTORS.BIN"):
        assert sha256((recording / name).read_bytes()).hexdigest() == sums[name], name
    native = json.loads((recording / "report.json").read_bytes())
    assert native["passed"] and native["case"] in ("field-ai-spell13-duel", "field-ai-spell13-map")
    begin = decode_save(recording / "fixture.sav")
    original = decode_save(recording / "round13.SAV")
    actor, count = 0x12a3, 67*80
    assert original[actor:actor+count] == (recording / "AFTER-ACTORS.BIN").read_bytes()
    assert begin[0x30c3:0x30ca] == bytes((12,67,26,4,10,10,16))
    assert original[0x30c3:0x30ca] == bytes((13,67,26,4,11,11,17))
    cpu = round_machine(install, begin[actor:actor+count])
    log = (run / "game.log").read_text(encoding="utf-8")

    def call(address, *args):
        cpu.mem_write(STACK+0xff00, pack("<" + "I"*(len(args)+1), RETURN, *args))
        cpu.reg_write(UC_X86_REG_ESP, STACK+0xff00)
        run_to(cpu, address, RETURN)
        return cpu.reg_read(UC_X86_REG_EAX)

    def word(address):
        return unpack("<H", cpu.mem_read(address, 2))[0]

    def dword(address):
        return unpack("<I", cpu.mem_read(address, 4))[0]

    def byte(address):
        return cpu.mem_read(address, 1)[0]

    def damage(slot, amount):
        pos = ACTORS + 80*slot + 64
        cpu.mem_write(pos, pack("<H", max(0, word(pos)-amount)))

    assert word(ACTORS+12*80+68) == 100 and byte(call(0x18bd0, 13)+5) == 100
    cpu.mem_write(ACTORS+12*80+68, pack("<H", 0))
    duel = bool(begin[0x30d1])
    if duel:
        impacts = re.findall(r"FDPS field spell impact target=(\d+) HP=(\d+)->(\d+) RNG=(\w+)->(\w+)", log)
        assert [int(i[0]) for i in impacts] == [0,1]
    else:
        seed, = re.findall(r"FDPS map spell resolve id=13 RNG=0x(\w+)", log)
        cpu.mem_write(0x6039c, pack("<I", int(seed,16)))
        results = re.findall(r"FDPS map spell result id=13 target=(\d+) hp=(\d+) mp=0 status=(\d+),(\d+),(\d+) exp=0", log)
        assert [int(i[0]) for i in results] == [0,1]
    for slot in (0, 1):
        pos = ACTORS+80*slot
        if duel:
            _, before, after, seed, end = impacts[slot]
            assert word(pos+64) == int(before)
            cpu.mem_write(0x6039c, pack("<I", int(seed,16)))
        if call(0x28320, 12, slot, 13):
            call(0x28ee0, slot)
        if duel:
            assert word(pos+64) == int(after) and dword(0x6039c) == int(end,16)
        else:
            assert [word(pos+64), *cpu.mem_read(pos+37, 3)] == list(map(int, results[slot][1:]))
    assert dword(0x69cec) == 0
    # 首领施法后走到目标北邻格。原版的追击、交还控制和存档按键另由两份 DOSBox-X 实录固定。
    assert re.findall(r"FDPS field AI attack unit=(\d+) landing=\((\d+),(\d+)\) target=(\d+)", log) == [("12","12","15","1")]
    cpu.mem_write(ACTORS+80*12, bytes((12,15)))
    grid = dword(0x60144)
    at = grid + 5 + 2*(11+15*word(grid))
    assert byte(at) == 12 and byte(at+2) == 255
    cpu.mem_write(at, b"\xff")
    cpu.mem_write(at+2, b"\x0c")
    counters = byte(ACTORS+80+38) == 0
    rows = re.findall(r"FDPS field strike side=(\d+) index=(\d+) RNG=0x(\w+) damage=(\d+)", log)
    assert rows
    attacks = [0, 0]
    for side_text, index_text, seed_text, shown in rows:
        side, index, seed = int(side_text), int(index_text), int(seed_text,16)
        striker, defender = ((12,1),(1,12))[side]
        if index == 0:
            # sub_196D0 先取两次连击投点，再把当前状态交给 sub_19F80。
            previous = ((seed-12345)*pow(1103515245, -1, 2**32)) & 0xffffffff
            item = call(0x25200, striker, call(0x25140, striker, 0))
            weapon = call(0x18b40, item)
            twice = byte(weapon+9) == 2 or any((s >> 16 & 32767) % 100 < 3 for s in (previous, seed))
            attacks[side] = 1 + int(twice)
        cpu.mem_write(0x6039c, pack("<I", seed))
        amount = call(0x19f80, striker, defender, STACK+0x100)
        assert dword(STACK+0x114) == amount == int(shown), (side, index, amount, shown)
        damage(defender, amount)
    assert bool(attacks[1]) == counters
    assert [(int(s),int(i)) for s,i,_,_ in rows] == [(s,i) for s,n in enumerate(attacks) for i in range(n)]
    points = min(99, dword(0x69cec)*15//10)
    assert points + byte(ACTORS+80+60) < 100
    cpu.mem_write(ACTORS+80+60, bytes((byte(ACTORS+80+60)+points,)))
    for slot in (0,1):
        pos = ACTORS+80*slot
        if byte(pos+37):
            damage(slot, word(pos+66)//10)
        cpu.mem_write(pos+37, bytes(max(0,n-1) for n in cpu.mem_read(pos+37,3)))
    expected = bytearray(begin)
    expected[actor:actor+count] = cpu.mem_read(ACTORS, count)
    expected[0x30c3:0x30ca] = original[0x30c3:0x30ca]
    actual = (run / "FDE.SAV").read_bytes()
    encoded = crypt(checksum(expected))
    differences = [i for i,(a,b) in enumerate(zip(encoded,actual,strict=True)) if a != b]
    assert not differences, (native["case"], [hex(n) for n in differences])
    raw_diffs = sum(a != b for a,b in zip((recording / "round13.SAV").read_bytes()[:-4], actual[:-4], strict=True))
    print(f"{native['case']}: {len(rows)} physical strikes, {points} experience; all {len(actual)} SDL save bytes "
          f"match the original routines at the recorded rolls ({raw_diffs} payload bytes differ across natural runs).")


def replay_archive(install, reference, runs):
    # 只选每种攻防次数的一份存档。从实际日志提取随机种子，再按原指令重建全部存档字节。
    for mode in ("duel", "map"):
        directory = runs / f"fdps-ai-spell13-{mode}"
        recording = reference / f"field-ai-spell13-{mode}"
        variants = set()
        for receipt in sorted(directory.glob("*/report.json")):
            run = receipt.parent
            saved = run / "FDE.SAV"
            if not saved.is_file() or not (run / "game.log").is_file():
                continue
            report = json.loads(receipt.read_bytes())
            if not report.get("saved"):
                continue
            digest = sha256(saved.read_bytes()).hexdigest()
            if digest != report["saved"]["sha256"]:
                raise ValueError(f"save identity mismatch: {run}")
            log = (run / "game.log").read_bytes()
            strikes = tuple(re.findall(rb"FDPS field strike side=(\d+) index=(\d+)", log))
            if not strikes or strikes in variants:
                continue
            print(run.name, digest, sha256(log).hexdigest())
            verify(install, recording, run)
            variants.add(strikes)
        if not variants:
            raise ValueError(f"missing spell 13 combat logs: {directory}")


if __name__ == "__main__":
    archive = sys.argv[1] == "--round-archive"
    main = replay_archive if archive else verify
    main(*(Path(arg).resolve(strict=True) for arg in sys.argv[2 if archive else 1:]))
