"""用 FD2.EXE 的评分函数核对法术和物品。输入为受控目标，不代替实际回合。"""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

from fd2_original_cpu import checked_image, with_stack_check_stub

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / "original_game/FD2.EXE"
STACK, RETURN, ACTORS, INDICES = 0x88100, 0x81000, 0x90000, 0x88000
ENTRIES = (0x15b77, 0x15880)


def unit(hp=100, *, maximum=900, text=9, actor=9, profile=5, race=0, flags=0, status=0, magic=0):
    data = bytearray(80)
    data[7:9] = bytes((actor, text))
    data[26:31] = magic.to_bytes(5, "little")
    data[31:33] = bytes((race, profile))
    data[34:40] = bytes([status]*6)
    data[52] = flags
    struct.pack_into("<HH", data, 64, hp, maximum)
    return bytes(data)


def groups():
    yield "empty", []
    for hp in (1, 50, 100, 299, 300, 301, 449, 450, 451, 900):
        yield f"hp-{hp}", [unit(hp)]
        yield f"flags-{hp}", [unit(hp, flags=0x81, text=0)]
    yield "fifth-byte", [unit(magic=1 << 35)]
    yield "status", [unit(status=2, magic=1)]
    for key, kw in (("profile19", dict(profile=19)), ("race4", dict(race=4)), ("race5", dict(race=5))):
        yield key, [unit(**kw)]
        yield key + "-exception", [unit(actor=28, **kw)]
        yield key + "-mixed", [unit(1, text=0, **kw), unit(900, magic=5), unit(1, flags=1)]
    yield "max-targets", [unit(1+8*i, actor=i, profile=19 if i%2 else 7,
                               magic=i, flags=i, status=i%3) for i in range(96)]


def original(cpu, kind, index, units):
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP
    records = b"".join(units)
    if records:
        cpu.mem_write(ACTORS, records)
    cpu.mem_write(STACK, struct.pack("<IIII", RETURN, index, len(units), INDICES))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    cpu.emu_start(ENTRIES[kind], RETURN, count=200000)
    if (cpu.reg_read(UC_X86_REG_EIP) != RETURN or cpu.reg_read(UC_X86_REG_ESP) != STACK+4 or
            records and cpu.mem_read(ACTORS, len(records)) != records):
        raise ValueError(f"原版函数返回或目标状态异常 {kind}/{index}")
    return cpu.reg_read(UC_X86_REG_EAX)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, type=Path)
    parser.add_argument("--probe", required=True, type=Path)
    parser.add_argument("--failed", type=Path, help="仅核对前一次的差异项")
    args = parser.parse_args()
    image, count = checked_image(EXE, args.image)
    cpu = with_stack_check_stub(image)
    cpu.mem_write(0x53a45, struct.pack("<I", ACTORS))
    cpu.mem_write(INDICES, bytes(range(96)))
    fixtures = list(groups())
    identity = dict(image=sha256(image).hexdigest(), fixups=count, exe=sha256(EXE.read_bytes()).hexdigest(),
                    groups={name: sha256(b"".join(actors)).hexdigest() for name, actors in fixtures},
                    entries=list(ENTRIES), stub="watcom_stack_check")
    selected = None
    prior = None
    if args.failed:
        raw = args.failed.read_bytes()
        prior = sha256(raw).hexdigest()
        result = json.loads(raw.decode("utf-8-sig"))
        if result["identity"] != identity or not result["differences"]:
            raise ValueError("旧回执与当前输入不符或无差异")
        selected = {(p["name"], p["kind"], p["id"]): p["original"] for p in result["differences"]}
    packet, rows = bytearray(), []
    for name, units in fixtures:
        for kind, limit in enumerate((36, 215)):
            for index in range(limit):
                label = ("magic", "item")[kind]
                if selected is not None and (name, label, index) not in selected:
                    continue
                packet.extend(bytes((kind, index, len(units))) + b"".join(units))
                score = original(cpu, kind, index, units)
                if selected is not None and selected[name, label, index] != score:
                    raise ValueError("原版评分变化")
                rows.append(dict(name=name, kind=label, id=index, original=score))
    if not rows or selected is not None and len(rows) != len(selected):
        raise ValueError("用例不完整")
    probe = sha256(args.probe.read_bytes()).hexdigest()
    answer = subprocess.check_output([args.probe.resolve(), "--ai-scores"], input=packet, timeout=60)
    if len(answer) != 4*len(rows) or sha256(args.probe.read_bytes()).hexdigest() != probe:
        raise ValueError("探针输出长度或身份变化")
    for row, (value,) in zip(rows, struct.iter_unpack("<i", answer)):
        row["sdl"] = value
    differences = [row for row in rows if row["sdl"] != row["original"]]
    print(json.dumps(dict(identity=identity, probe=probe, prior=prior, count=Counter(x["kind"] for x in rows),
                          input=sha256(packet).hexdigest(), output=sha256(answer).hexdigest(),
                          differences=differences), indent=2))
    return int(bool(differences))


if __name__ == "__main__":
    raise SystemExit(main())
