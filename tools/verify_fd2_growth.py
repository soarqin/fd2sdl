"""对照 FD2 原指令与 SDL 的共享 RNG 单步、连续五项升级增量及消耗顺序。

依据 field_rng_next @0x4ebe3、field_unit_experience_reward_execute @0x1e292
的 0x1e451..0x1e4cf 调用块及 field_growth_stat_present_apply @0x1e529。
不运行渲染或等待，不推定实窗中的起始种子和其他调用者消耗量。
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

from unicorn import UC_HOOK_CODE
from unicorn.x86_const import (UC_X86_REG_EAX, UC_X86_REG_EBP, UC_X86_REG_EIP,
                               UC_X86_REG_ESI, UC_X86_REG_ESP)

from fd2_reward_oracle import GROWTH_FIELDS, GROWTH_VA, reward_tables
from fd2_original_cpu import checked_image, machine

RNG, STATE = 0x4ebe3, 0x627b8
START, STOP = 0x1e451, 0x1e4cf
STACK, UNIT = 0x88100, 0x90000
SEEDS = [i * 0x1111 for i in range(16)] + [0x5885, 0x6feb, 0x6fec, 0x7a18]


def check_image(executable, path):
    tables, proof = reward_tables(executable)
    if proof["growth_branch"] != "740e":
        raise ValueError("expected the unpatched random growth branch")
    image, count = checked_image(executable, path)
    growth = tables["growth"]
    if image[GROWTH_VA:GROWTH_VA+len(growth)] != growth:
        raise AssertionError("unexpected relocation in the growth table")
    return image, proof, count


def run(image, probe):
    rows = iter(subprocess.check_output([str(probe.resolve(strict=True))], timeout=60).splitlines())
    cpu = machine(image)

    def word(at):
        return int.from_bytes(cpu.mem_read(at, 2), "little")

    def dword(at):
        return int.from_bytes(cpu.mem_read(at, 4), "little")

    # 每种起始 WORD 独立调用原函数，保留 EAX 高位非零的入口以验证清零。
    cpu.mem_write(STACK, struct.pack("<I", STOP))
    rng_states = []
    for seed in range(65536):
        cpu.mem_write(STATE, struct.pack("<H", seed))
        cpu.reg_write(UC_X86_REG_EAX, 0xffffffff)
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        cpu.emu_start(RNG, STOP, count=20)
        result = int(next(rows))
        rng_states.append(result)
        if (cpu.reg_read(UC_X86_REG_EIP) != STOP or cpu.reg_read(UC_X86_REG_ESP) != STACK+4 or
                cpu.reg_read(UC_X86_REG_EAX) != result or word(STATE) != result):
            raise AssertionError(f"RNG mismatch at {seed:#06x}")

    def observe(cpu, address, size, user):
        nonlocal calls
        sp = cpu.reg_read(UC_X86_REG_ESP)
        if address == RNG:
            calls += 1
            return
        if address == 0x1e529:
            stat = len(targets)
            if stat and [calls, word(STATE)] != row[5*stat:5*stat+2]:
                raise AssertionError(f"original/SDL stream mismatch before attribute {stat}")
            offset, fragment = GROWTH_FIELDS[stat]
            if (dword(sp+4), dword(sp+8), dword(sp+12)) != (UNIT+offset, record+2*stat, fragment):
                raise AssertionError("unexpected growth argument or call order")
            targets.append(offset)
            return
        if address == 0x15f84:
            # 成长页面确认前，不能把界面上的增量提前写到单位。
            at = targets[-1]
            if word(UNIT+at) != 0xfffe or dword(sp+8) != GROWTH_FIELDS[len(targets)-1][1]:
                raise AssertionError("growth committed before acknowledgement or wrong message")
            messages.append((at, dword(0x53ae1)))
        cpu.reg_write(UC_X86_REG_EIP, dword(sp))
        cpu.reg_write(UC_X86_REG_ESP, sp + (8 if address == 0x3702f else 4))

    # 独立实例，在翻译首条指令前装上调用计数，避免复用上方未插桩的 RNG 译码。
    cpu = machine(image)
    # 只替代 Watcom 栈检查、滚屏、键盘清空、文字显示。RNG 和 5 个子调用都实跑。
    for address in (0x3702f, 0x16e24, 0x4e381, 0x15f84, RNG, 0x1e529):
        cpu.hook_add(UC_HOOK_CODE, observe, begin=address, end=address)
    draws = notices = 0
    for seed in SEEDS:
        for identity in range(68):
            row = list(map(int, next(rows).split()))
            if len(row) != 27 or row[:2] != [seed, identity]:
                raise AssertionError("missing SDL growth probe row")
            record = GROWTH_VA + 11*identity
            expected = bytearray(b"\xa5"*80)
            for offset, _ in GROWTH_FIELDS:
                struct.pack_into("<H", expected, offset, 0xfffe)
            cpu.mem_write(UNIT, bytes(expected))
            cpu.mem_write(STATE, struct.pack("<H", seed))
            cpu.mem_write(STACK+8, struct.pack("<I", record))
            cpu.reg_write(UC_X86_REG_ESP, STACK)
            cpu.reg_write(UC_X86_REG_ESI, UNIT)
            cpu.reg_write(UC_X86_REG_EBP, 2)
            calls, targets, messages = 0, [], []
            cpu.emu_start(START, STOP, count=1000)
            if (cpu.reg_read(UC_X86_REG_EIP) != STOP or cpu.reg_read(UC_X86_REG_ESP) != STACK or
                    targets != [offset for offset, _ in GROWTH_FIELDS]):
                raise AssertionError("incomplete original growth sequence")
            expected_messages = []
            expected_state, expected_calls = seed, 0
            for i, (offset, _) in enumerate(GROWTH_FIELDS):
                low, high, delta, count, state = row[2+5*i:7+5*i]
                if list(image[record+2*i:record+2*i+2]) != [low, high]:
                    raise AssertionError(f"growth limits differ at {identity}/{i}")
                if high != low:
                    expected_calls += 1
                    expected_state = rng_states[expected_state]
                if state != expected_state or count != expected_calls:
                    raise AssertionError(f"SDL growth stream differs at {identity}/{i}")
                if delta:
                    expected_messages.append((offset, delta))
                struct.pack_into("<H", expected, offset, (0xfffe+delta) & 0xffff)
            if (cpu.mem_read(UNIT, 80) != expected or messages != expected_messages or
                    calls != expected_calls or word(STATE) != expected_state):
                raise AssertionError(f"original/SDL growth mismatch at seed={seed:#06x}, row={identity}: "
                                     f"calls={calls}/{expected_calls}, state={word(STATE)}/{expected_state}, "
                                     f"messages={messages}/{expected_messages}")
            draws += calls
            notices += len(messages)
    if next(rows, None) is not None:
        raise AssertionError("extra SDL probe rows")
    return dict(rng_cases=65536, seeds=SEEDS, rows=68, attributes=len(SEEDS)*68*5,
                growth_rng_calls=draws, growth_messages=notices)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, required=True)
    parser.add_argument("--probe", type=Path, required=True)
    args = parser.parse_args()
    executable = Path(__file__).resolve().parents[1] / "original_game" / "FD2.EXE"
    image, proof, count = check_image(executable, args.image)
    result = run(image, args.probe)
    print(json.dumps(dict(**result, executable_sha256=proof["executable_sha256"],
                          probe_sha256=sha256(args.probe.read_bytes()).hexdigest(),
                          relocated_sha256=sha256(image).hexdigest(), fixups=count,
                          scope="single RNG step and five growth calls, no gameplay RNG or timing approval"),
                     indent=2))


if __name__ == "__main__":
    main()
