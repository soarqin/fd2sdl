"""逐关比较原版胜负回调与 SDL 玩家操作后的判定，记录每段剧情确认前的锁存。

原表及分支沿用 S2 的地址记录。按关号进入当前绑定，另测条件相撞、
全部组员逐个保留、最后一个名册位置和旧结果保留。只用受控数据。
"""
import argparse
from collections import Counter
from dataclasses import dataclass
from hashlib import sha256
from itertools import product
import json
from pathlib import Path
import struct
import subprocess
import sys

from fd2_original_cpu import checked_image, machine


# 按 0x51b19 原表各入口访问的槽生成输入，不使用冷图作预期。
GROUPS = {
    1: (range(5, 11),), 9: ((50,), (51,)), 11: ((14,),),
    12: (range(15, 27), (59,)), 14: ((64,),), 15: ((65,),), 16: ((52,),),
    17: ((16,), (17,), (52,)), 18: ((64,),),
    19: (range(53, 61), (52,), range(36, 52), range(61, 83)),
    20: ((16,), (17,)), 21: ((1,),), 22: ((1,), (16,), (17,), (18,)),
    24: ((16,),), 25: ((1,), (2,)), 26: ((1,),), 27: ((1,),),
    28: ((1,),), 29: ((1,), (20,)),
}
UNIT, ROSTER, EVENTS, STACK, STOP = 0x90000, 0x92000, 0x93000, 0x88000, 0x80000
RESULT, TEXT, STACK_CHECK = 0x53ecc, 0x15f84, 0x3702f


@dataclass(frozen=True)
class Case:
    stage: int
    hidden: frozenset
    turn: int = 7
    initial: int = 0
    events: int = 0
    member: int = 32
    enemy: int = 1
    hp: int = 100

    def line(self, index):
        flags = "".join("1" if i in self.hidden else "0" for i in range(96))
        return f"{index} {self.stage} {self.turn} {self.initial} {self.events} {self.member} {self.enemy} {self.hp} {flags}"


def inputs():
    for stage in range(30):
        groups = ((0,),) + GROUPS.get(stage, ())
        turns = (5, 6, 7, 0x7fffffff, 0x80000000) if stage in (12, 18) else (7,)
        members = (0, 31, 32) if stage == 16 else (32,)
        for mask, turn, initial, events, member, enemy in product(
                range(1 << len(groups)), turns, range(3), range(8 if stage == 28 else 1), members, range(2)):
            hidden = frozenset(i for bit, group in enumerate(groups) if mask & (1 << bit) for i in group)
            yield Case(stage, hidden, turn, initial, events, member, enemy)
        # 对每个全隐藏谓词留下一人。第 19 关的 36–51 和 61–82 是一个条件。
        for group in groups:
            if len(group) <= 1:
                continue
            whole = set(group)
            if stage == 19 and group.start in (36, 61):
                whole = set(range(36, 52)) | set(range(61, 83))
            for visible in group:
                yield Case(stage, frozenset(whole - {visible}))
        for hp, leader, enemy_hidden in product((0, 65535), range(2), range(2)):
            yield Case(stage, frozenset(i for i, flag in ((0, leader), (94, enemy_hidden)) if flag), hp=hp)


def interior_roster():
    # 既有用例覆盖槽 0、31 与缺席。槽 52 隐藏时另查中间每个名册槽是否阻止迟到的战败对白。
    for member in range(1, 31):
        for leader, enemy in ((0, 1), (1, 1), (0, 0)):
            yield Case(16, frozenset((0, 52) if leader else (52,)), member=member, enemy=enemy)


def compared_probe(probe, cases, trace=None):
    payload = "".join(case.line(i)+"\n" for i, case in enumerate(cases)).encode("ascii")
    command = [str(probe.resolve(strict=True))]
    if trace is None:
        output = subprocess.check_output(command, input=payload, timeout=90)
    else:
        process = subprocess.run([*command, "--trace-cases"], input=payload, timeout=90,
                                 check=True, capture_output=True)
        output = process.stdout
        trace.extend(process.stderr)
    lines = iter(output.decode("ascii").splitlines())
    replies = []
    for i, case in enumerate(cases):
        stories = []
        row = next(lines, "")
        while row.startswith("story "):
            _, index, fragment, latch = row.split()
            if int(index) != i or len(stories) >= 2:
                raise AssertionError(f"unexpected story at {i}")
            stories.append((int(fragment), int(latch)))
            row = next(lines, "")
        result = next(lines, "").split()
        if len(result) != 3 or result[:2] != ["result", str(i)] or result[2] not in ("0", "1", "2"):
            raise AssertionError(f"missing final outcome at {i}")
        outcome = int(result[2])
        value = (0, 2, 1)[outcome]
        if row != f"field result query: stage={case.stage} result={value} caller=player actor=95":
            raise AssertionError(f"missing player return at {i}: {row}")
        replies.append((outcome, stories))
    if next(lines, None) is not None:
        raise AssertionError("extra probe output")
    return replies, sha256(payload).hexdigest()


def stage_exits(trace, cases, routes, decisions):
    """按 stderr 中首次经过出口时的输入编号取证。共享胜负函数也须分关统计。"""
    from audit_fd2_flow_trace import parse
    stage = cases[0].stage
    if any(case.stage != stage for case in cases):
        raise ValueError("mixed stages in result trace")
    binding, = [k for k in (f"stage.result.{stage:03d}", f"stage.{stage:03d}.result") if k in routes]
    domain, key, _ = routes[binding]
    caller = "common_event_advance" if domain == "common_event" else "fd2_field_game_result_query_flow"
    index = -1
    hits = {}
    for line in trace.decode("ascii").splitlines():
        if line == f"FD2CASE\t{index+1}\t{stage}" and index+1 < len(cases):
            index += 1
            continue
        if index < 0 or not line.startswith("FD2FLOW\t"):
            raise ValueError(f"missing or unexpected marker at stage {stage}, row {index+1}")
        edge, (name, actual) = parse(line, routes)
        if edge not in decisions or edge[0] != key or name not in (binding, key) or actual != caller:
            raise ValueError(f"unexpected result exit at stage {stage}: {line}")
        hits.setdefault(edge, index)
    if index+1 != len(cases) or not hits:
        raise ValueError(f"no complete trace for stage {stage}, check FD2SDL_TEST_FLOW_TRACE")
    rows = []
    for edge, (_, op, target) in decisions.items():
        if edge[0] == key:
            i = hits.get(edge)
            rows.append(dict(node=edge[1], port=edge[2], operation=op, target=target,
                             input=cases[i].line(i) if i is not None else None))
    return dict(stage=stage, binding=binding, flow=key, caller=caller, trace_sha256=sha256(trace).hexdigest(),
                cases=len(cases), observed=len(hits), total=len(rows), exits=rows)


def traced_probe(probe, cases):
    from audit_fd2_flow_trace import inventory
    definitions, routes, decisions = inventory()
    replies = [None]*len(cases)
    reports = []
    # 日志在同一进程中按节点和调用点去重。相同函数跨关复用时必须隔离进程。
    for stage in sorted({c.stage for c in cases}):
        positions = [i for i, case in enumerate(cases) if case.stage == stage]
        group = [cases[i] for i in positions]
        trace = bytearray()
        results, digest = compared_probe(probe, group, trace)
        report = stage_exits(trace, group, routes, decisions)
        report.update(inputs_sha256=digest)
        reports.append(report)
        for i, result in zip(positions, results, strict=True):
            replies[i] = result
    payload = "".join(case.line(i)+"\n" for i, case in enumerate(cases)).encode("ascii")
    coverage = dict(definitions=definitions, stages=reports, observed=sum(r["observed"] for r in reports),
                    total=sum(r["total"] for r in reports))
    return replies, sha256(payload).hexdigest(), coverage


def original_runner(image, chunks):
    from unicorn import UC_HOOK_BLOCK, UC_HOOK_CODE, UC_HOOK_MEM_WRITE
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP

    cpu = machine(image)
    spans = [span for ranges in chunks.values() for span in ranges]
    stories = []

    def read(at):
        return int.from_bytes(cpu.mem_read(at, 4), "little")

    def put(at, value):
        cpu.mem_write(at, struct.pack("<I", value))

    def guard(cpu, address, size, _):
        if address in (TEXT, STACK_CHECK):
            return
        if not any(a <= address and address+size <= b for a, b in spans):
            raise AssertionError(f"unexpected original block {address:#x}+{size}")

    def write(cpu, access, address, size, value, _):
        if STACK-1024 <= address and address+size <= STACK:
            return
        if address != RESULT or size != 4 or value not in (0, 1, 2):
            raise AssertionError(f"unexpected original write {address:#x}")

    def substitute(cpu, address, size, _):
        sp = cpu.reg_read(UC_X86_REG_ESP)
        if address == TEXT:
            args = [read(sp+i*4) for i in range(1, 10)]
            if args[0] != 0x94000 or args[2:] != [655360, 320, 205, 76, 74, 19, 1]:
                raise AssertionError("unexpected story layout")
            stories.append((args[1], read(RESULT)))
            cpu.reg_write(UC_X86_REG_EAX, 0)
        cpu.reg_write(UC_X86_REG_EIP, read(sp))
        cpu.reg_write(UC_X86_REG_ESP, sp + (4 if address == TEXT else 8))

    cpu.hook_add(UC_HOOK_BLOCK, guard)
    cpu.hook_add(UC_HOOK_MEM_WRITE, write)
    for at in (TEXT, STACK_CHECK):
        cpu.hook_add(UC_HOOK_CODE, substitute, begin=at, end=at)
    for at, value in ((0x53a45, UNIT), (0x53beb, 96), (0x53bf7, ROSTER), (0x53bfb, 32),
                      (0x53ad5, EVENTS), (0x53a79, 0x94000), (STACK, STOP)):
        put(at, value)

    def run(target, case):
        actors, roster = bytearray(96*80), bytearray(32*80)
        for i in range(96):
            at = i*80
            actors[at+5] = (0 if i == 95 else 0x84) | int(i in case.hidden)
            actors[at+6] = 2 if i in (0, 95) else 0 if i == 94 and case.enemy else 1
            actors[at+8] = 18
            struct.pack_into("<H", actors, at+64, case.hp)
        for i in range(32):
            roster[i*80+5] = 1
            roster[i*80+8] = 18 if i == case.member else 17
        flags = bytes(255 if case.events & (1 << i) else 0 for i in range(3))
        cpu.mem_write(UNIT, bytes(actors))
        cpu.mem_write(ROSTER, bytes(roster))
        cpu.mem_write(EVENTS, bytes(18) + flags + bytes(11))
        put(0x53bef, case.turn)
        put(RESULT, case.initial)
        stories.clear()
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        cpu.emu_start(target, STOP, count=20000)
        if cpu.reg_read(UC_X86_REG_EIP) != STOP or cpu.reg_read(UC_X86_REG_ESP) != STACK+4:
            raise AssertionError(f"original result callback did not return: {target:#x}")
        return read(RESULT), stories.copy()

    return run


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, required=True)
    parser.add_argument("--probe", type=Path, required=True)
    parser.add_argument("--roster-interior", action="store_true", help="仅执行第 16 关名册槽 1–30 的补测")
    parser.add_argument("--trace-exits", action="store_true", help="分关启动启用分支日志的探针，列出首次命中的输入和未覆盖出口")
    args = parser.parse_args()
    sys.path.insert(0, str(Path(__file__).resolve().parent / "ida"))
    from s2_result_source import TABLE_VA, SLOTS, CHUNKS

    executable = Path(__file__).resolve().parents[1] / "original_game" / "FD2.EXE"
    image, fixups = checked_image(executable, args.image)
    slots = struct.unpack_from("<30I", image, TABLE_VA)
    if slots != SLOTS or len(set(slots)) != 18:
        raise ValueError("unexpected stage result dispatch")
    original = original_runner(image, CHUNKS)
    cases = list(interior_roster())
    if not args.roster_interior:
        cases = list(inputs()) + cases
    extra = {}
    if args.trace_exits:
        replies, digest, coverage = traced_probe(args.probe, cases)
        extra["branches"] = coverage
    else:
        replies, digest = compared_probe(args.probe, cases)
    stages = [dict(stage=i, address=hex(va), cases=0, outcomes=[0, 0, 0], stories=Counter())
              for i, va in enumerate(slots)]
    differences = []
    for i, case in enumerate(cases):
        sdl = replies[i]
        row = stages[case.stage]
        expected = original(slots[case.stage], case)
        row["cases"] += 1
        row["outcomes"][expected[0]] += 1
        row["stories"].update(f"{fragment}@{latch}" for fragment, latch in expected[1])
        if expected != sdl:
            differences.append(dict(input=case.line(i), original=expected, sdl=sdl))
    if args.roster_interior:
        stages = [stages[16]]
        if stages[0]["stories"] or stages[0]["outcomes"] != [30, 30, 30]:
            raise AssertionError("unexpected late defeat or dialogue in a roster case")
    if any(0 in row["outcomes"] for row in stages):
        raise AssertionError("missing stage outcome")
    print(json.dumps(dict(executable_sha256=sha256(executable.read_bytes()).hexdigest(),
                          relocated_sha256=sha256(image).hexdigest(), fixups=fixups,
                          probe_sha256=sha256(args.probe.read_bytes()).hexdigest(), inputs_sha256=digest,
                          scope="controlled player post-action callbacks, stack check and text stubs",
                          outcomes=["ongoing", "defeat", "victory"], stages=stages, cases=len(cases),
                          story_entries=sum(sum(row["stories"].values()) for row in stages),
                          differences=differences, **extra), indent=2))
    return int(bool(differences))


if __name__ == "__main__":
    raise SystemExit(main())
