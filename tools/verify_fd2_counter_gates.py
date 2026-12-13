"""用当前 FD2.EXE 对照一次反击的资格判断，不代替出手、演出和写档。"""
import argparse
from collections import Counter, defaultdict
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

from fd2_original_cpu import checked_image, with_stack_check_stub

EXE = Path(__file__).resolve().parents[1] / "original_game/FD2.EXE"
ENTRY, STACK, RETURN, ACTORS = 0x1F0DC, 0x88100, 0x81000, 0x90000


def pair(slots=(), *, xy=(4, 3), status=None, first_status=0):
    data = bytearray(160)
    data[:2] = bytes((3, 3))
    data[38] = first_status
    data[80:82] = bytes(xy)
    for slot, flags, item in slots:
        struct.pack_into("BB", data, 90+2*slot, flags, item)
    if status:
        offset, value = status
        data[80+offset] = value
    return bytes(data)


def cases():
    yield "empty", "no-item", pair()
    for item in range(215):
        for slot in range(8):
            for flags in (0x40, 0x80):
                yield "all-items", f"{item}/{slot}/{flags}", pair([(slot, flags, item)])
    # 0 与 44 的最小距离分别为 1 和 2，128 不属于原版类型 0。
    for left, right in ((44, 0), (0, 44), (128, 0), (128, 44)):
        for flags in (0x40, 0x01, 0xc1):
            yield "order", f"{left}/{flags}/{right}", pair([(0, flags, left), (7, 0x40, right)])
    equipped = [(7, 0x40, 0)]
    for x in range(7):
        for y in range(7):
            if (x, y) != (4, 3):
                yield "position", f"{x}/{y}", pair(equipped, xy=(x, y))
    for offset in range(34, 40):
        for value in (1, 2, 255):
            yield "status", f"{offset}/{value}", pair(equipped, status=(offset, value))
    yield "other-side", "status-38", pair(equipped, first_status=1)


def original(cpu, data):
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP
    cpu.mem_write(ACTORS, data)
    cpu.mem_write(STACK, struct.pack("<III", RETURN, 0, 1))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    cpu.emu_start(ENTRY, RETURN, count=2000)
    value = cpu.reg_read(UC_X86_REG_EAX)
    if (cpu.reg_read(UC_X86_REG_EIP) != RETURN or cpu.reg_read(UC_X86_REG_ESP) != STACK+4
            or value not in (1, 0xffffffff) or cpu.mem_read(ACTORS, len(data)) != data):
        raise ValueError("原版反击检查未正常返回或改写了单位")
    return int(value == 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, type=Path)
    parser.add_argument("--probe", required=True, type=Path)
    args = parser.parse_args()
    image, count = checked_image(EXE, args.image)
    cpu = with_stack_check_stub(image)
    cpu.mem_write(0x53a45, struct.pack("<I", ACTORS))
    rows = list(cases())
    packet = b"".join(data for _, _, data in rows)
    if len(set(data for _, _, data in rows)) != len(rows) or len(packet) != 160*len(rows):
        raise ValueError("反击样本重复或长度错误")
    probe = sha256(args.probe.read_bytes()).hexdigest()
    answer = subprocess.check_output([args.probe.resolve(), "--counter-gates"], input=packet, timeout=60)
    if len(answer) != len(rows) or sha256(args.probe.read_bytes()).hexdigest() != probe:
        raise ValueError("探针输出长度或身份变化")
    expected = bytes(original(cpu, data) for _, _, data in rows)
    totals = defaultdict(Counter)
    differences = []
    for (kind, name, _), wanted, actual in zip(rows, expected, answer):
        totals[kind]["allow" if wanted else "deny"] += 1
        if wanted != actual:
            differences.append(dict(kind=kind, case=name, original=wanted, sdl=actual))
    print(json.dumps(dict(image=sha256(image).hexdigest(), fixups=count, exe=sha256(EXE.read_bytes()).hexdigest(),
                          entry=ENTRY, stub="watcom_stack_check", probe=probe, count=len(rows), totals=totals,
                          input=sha256(packet).hexdigest(), original=sha256(expected).hexdigest(),
                          sdl=sha256(answer).hexdigest(), differences=differences), indent=2))
    return int(bool(differences))


if __name__ == "__main__":
    raise SystemExit(main())
