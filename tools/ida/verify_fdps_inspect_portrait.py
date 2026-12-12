"""用两位队员的原盘图块逐拍核对 sub_170C0 的跳跃轨迹及透明像素。"""
from hashlib import sha256
import json
from pathlib import Path
from struct import pack, unpack, unpack_from
import sys

from unicorn.x86_const import UC_X86_REG_EBP, UC_X86_REG_ESP
from verify_fdps_stage17_victory import ROOT, RETURN, decode_save, machine, read_model, relocate, run_to

sys.path.insert(0, str(ROOT/"tests/platform/windows"))
from fdps.index_inputs import iter_resources
from fdps_reference_cel import blit_frame, cel_frame
from PIL import Image


def verify(install, recording):
    report = json.loads((recording/"report.json").read_bytes())
    fixture = recording.parent/"village-church-services/CHURCH.SAV"
    assert report["passed"] and report["case"] == "village-inspect-jump" and sha256(fixture.read_bytes()).hexdigest() == report["fixture"]["sha256"]
    party = decode_save(fixture)[0x312b+5200:]
    assert party[2561] == 2
    ids = (party[7],party[87])
    identity = json.loads((ROOT/"docs/fdps/reference-identity.json").read_bytes())["installation"]
    for name in ("FDPS.EXE", "ICON.CEL", "MISC.VFS"):
        assert sha256((install/name).read_bytes()).hexdigest() == identity[name]["sha256"]
    _, objects, _, raw, fixups = read_model((install/"FDPS.EXE").read_bytes())
    cpu = machine(relocate(raw, fixups, {o.index:o.relbase for o in objects}), b"", 1, 0)
    def word(value):
        return pack("<I", value)
    def read(address):
        return unpack("<I", cpu.mem_read(address,4))[0]
    icons, page = 0x400000, 0x500000
    art = (install/"ICON.CEL").read_bytes()
    directory, _, _, count = unpack_from("<4H", art, 5)
    cpu.mem_map(icons, (len(art)+4095) & ~4095)
    cpu.mem_write(icons, art)
    cpu.mem_write(icons, art[directory:directory+4*count])
    cpu.mem_write(0x60138, word(icons))
    cpu.mem_map(page, 0x10000)
    board = cel_frame(dict(iter_resources(install/"MISC.VFS",".CEL"))["MISC.VFS/STATUS.CEL"], 0).convert("L")
    data = json.loads((ROOT/"data/static/fdps/tables/fdps_scene.json").read_bytes())
    motion = [(row["y"]+i*row["dy"], row["pose"], row["inverted"]) for row in data["inspect_motion"] for i in range(row["ticks"])]
    for step, y in enumerate(data["inspect_drop_y"]):
        motion[step] = (y, *motion[step][1:])
    stack = cpu.reg_read(UC_X86_REG_ESP)
    def enter(icon, observed, enabled):
        cpu.reg_write(UC_X86_REG_ESP, stack)
        cpu.mem_write(stack, pack("<4I",RETURN,page,icon,enabled))
        seed = observed["seed"]
        for _ in range(observed["roll_tick"] - observed["pressed"]):
            seed = (seed * 1103515245 + 12345) & 0xffffffff
        cpu.mem_write(0x6039c, word(seed))
        run_to(cpu,0x170c0,0x1710f)
        bp = cpu.reg_read(UC_X86_REG_EBP)
        hit = enabled and observed["roll"] % 200 == 0
        assert read(0x6039c) == (observed["final"] if enabled else seed)
        assert read(bp-0x24) == (0 if hit else 0xffffffff)
        return bp

    for row in report["rolls"]:
        for enabled in (False, True):
            enter(ids[0], row, enabled)
    hit = next(row for row in report["rolls"] if row["roll"] % 200 == 0)
    draws = 0
    for icon in ids:
        for phase in range(3):
            bp = enter(icon,hit,True)
            cpu.mem_write(bp-0x20, word(page))
            cpu.mem_write(bp-0x14, word(phase))
            for step in range(len(motion)+1):
                expected = board.copy()
                # 0x17277 每拍重新取当前站立图。最后一拍只保留面板。
                cpu.mem_write(bp-0x18, word(icons + read(icons + 4*(12*icon+phase))))
                if step < len(motion):
                    y, offset, inverted = motion[step]
                    sprite = cel_frame(art,12*icon+offset+phase)
                    if inverted:
                        sprite = sprite.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
                    blit_frame(expected,sprite,161,y)
                cpu.mem_write(page, board.tobytes())
                run_to(cpu,0x172f4,0x174a3)
                assert cpu.mem_read(page,64000) == expected.tobytes(), (icon,phase,step)
                draws += 1
            assert read(bp-0x24) == 0xffffffff
    print(f"FDPS.EXE sub_170C0: {2*len(report['rolls'])} option/RNG checks; {draws} complete 320x200 indexed frames match.")


if __name__ == "__main__":
    verify(*(Path(p).resolve(strict=True) for p in sys.argv[1:]))
