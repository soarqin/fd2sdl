"""只定位实窗存档中的 HP 分歧。穷举局部原指令和生产函数的随机输入，不还原当场种子。"""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

from audit_fd2_checkpoints import ROOT, load_json, sha
from fd2_item_list_oracle import item_table
from fd2_original_cpu import checked_image, machine
from fd2_save_checks import decode_save
from run_original_comparison import archive_entry
from run_original_end_turn import META, STRIDE
from verify_fd2_strikes import PAIR, RNG, STACK, STATE, actor, compare, terrain


# 受击者及候选援军均由同回合档的实测活动槽定位。不同地点的取数结果须独立对照。
CASES = {8: ("opcode30-31-linked-chapter9", (11,), ()),
         9: ("opcode32-chapter10", (22, 23), (53, 54, 55)),
         12: ("opcode5-chapter13", (40,), (59,))}


def hp(unit):
    return int.from_bytes(unit[64:66], "little")


def heal(image, probe, target, power):
    """原 field_hp_heal_apply @0x1c916（原 sub_1C916），只跳过 Watcom 栈探测。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP

    raw = target+struct.pack("<H", power)
    output = subprocess.check_output([str(probe), "--item-heal"], input=raw, timeout=30)
    if len(output) != 20*65536:
        raise ValueError("short item recovery response")
    cpu = machine(image)
    calls = []

    def hook(c, address, size, data):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret = int.from_bytes(c.mem_read(sp, 4), "little")
        if address == RNG:
            calls.append(ret)
            return
        c.reg_write(UC_X86_REG_ESP, sp+8)
        c.reg_write(UC_X86_REG_EIP, ret)

    for address in (RNG, 0x3702f):
        cpu.hook_add(UC_HOOK_CODE, hook, begin=address, end=address)
    cpu.mem_write(0x53a45, struct.pack("<I", PAIR))
    cpu.mem_write(STACK, struct.pack("<III", 0x81000, 0, power))
    counts = Counter()
    for seed, expected in enumerate(struct.iter_unpack("<5I", output)):
        calls.clear()
        cpu.mem_write(STATE, struct.pack("<H", seed))
        cpu.mem_write(PAIR, target)
        cpu.mem_write(0x53ec8, bytes(4))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        cpu.emu_start(0x1c916, 0x81000, count=600)
        record = cpu.mem_read(PAIR, STRIDE)
        reward = int.from_bytes(cpu.mem_read(0x53ec8, 4), "little")
        actual = (seed, len(calls), int.from_bytes(cpu.mem_read(STATE, 2), "little"), hp(record), reward)
        if (cpu.reg_read(UC_X86_REG_EIP) != 0x81000 or actual != expected or len(calls) != 1 or
                not 0x1c916 < calls[0] < 0x1c9dd or record[:64]+record[66:] != target[:64]+target[66:]):
            raise AssertionError(f"recovery mismatch at seed {seed}: {actual}, {expected}")
        counts[hp(record)] += 1
    return dict(input_sha256=sha256(raw).hexdigest(), output_sha256=sha256(output).hexdigest(),
                power=power, seeds=sum(counts.values()), after_hp=dict(sorted(counts.items())))


def item_receipt(original, image, probe, before, left, right, slot):
    table, _ = item_table(original/"FD2.EXE")
    code, power = struct.unpack_from("<BH", table, 193*23+13)
    a, b, c = (actor(state, slot) for state in (before, left, right))
    if (code != 5 or power != 120 or hp(a) != 1 or a[6:9] != bytes((0, 118, 118)) or
            b[6:9] != bytes((1, 6, 6)) or b[:64]+b[66:] != c[:64]+c[66:] or
            a[20:24] != bytes((0, 193, 128, 255)) or b[10:26] != a[10:20]+a[22:26]+a[24:26] or
            a[32:34] != b[32:34] or a[66:68] != b[66:68]):
        raise ValueError("unexpected action 30 ally, HP or item use")
    # 取动作 30 后身份及用药前 HP，背包取自原输入。该函数不读消耗槽。
    target = b[:10]+a[10:26]+b[26:64]+a[64:66]+b[66:]
    result = heal(image, probe, target, power)
    if not all(hp(t) in result["after_hp"] for t in (b, c)):
        raise AssertionError("recorded HP outside measured healing outcomes")
    return result


def witnesses(hits, damage):
    """单次结果及最多两次普通命中组合。只组合伤害，不能由最终 HP 反推攻击次数。"""
    one = sorted({r["damage"] for r in hits if r["hit"] and r["damage"] == damage})
    normal = sorted({r["damage"] for r in hits if r["hit"] and not r["critical"]})
    two = [[a, b] for a in normal for b in normal if a <= b and a+b == damage]
    return dict(damage=damage, single=one, two_normal=two)


def strike_receipt(original, image, probe, before, left, right, targets, attackers):
    stage = left[META+2]
    grid = archive_entry((original/"FDFIELD.DAT").read_bytes(), 3*stage)
    attrs = archive_entry((original/"FDSHAP.DAT").read_bytes(), left[0]*2+1)
    # 同型援军只略去位置和构造未写区，地形修正须相同。各目标掉落不同，独立跑原指令。
    group = [actor(left, i) for i in attackers]
    signatures = {(u[2:40]+u[49:], terrain(grid, attrs, u)) for u in group}
    if len(signatures) != 1 or any(u[5] & 1 or u[6] != 1 for u in group):
        raise ValueError("mixed battle inputs")
    for slot in attackers:
        a, b = actor(left, slot), actor(right, slot)
        if slot < before[META+1] or slot >= left[META+1] or a[:40]+a[49:] != b[:40]+b[49:]:
            raise ValueError("unexpected reinforcement")
    samples, results = [], []
    for slot in targets:
        defender = actor(before, slot)
        if defender[5] & 1 or defender[6]:
            raise ValueError("wrong enemy target")
        units = (group[0], defender)
        tiles = [terrain(grid, attrs, u) for u in units]
        outcomes = compare(image, probe, f"stage-{stage}-slot-{slot}", *units, tiles)
        results.append(outcomes)
        for kind, state in (("original", left), ("sdl", right)):
            a, b = actor(before, slot), actor(state, slot)
            if a[3:40]+a[49:64]+a[66:] != b[3:40]+b[49:64]+b[66:]:
                raise ValueError("defender attributes changed")
            values = witnesses(outcomes["outcomes"], hp(a)-hp(b))
            if not values["single"] and not values["two_normal"]:
                raise AssertionError("observed damage outside strike model")
            samples.append(dict(slot=slot, kind=kind, **values))
    return dict(strike=results[0], other_targets=results[1:], candidates=attackers, samples=samples)


def run(original, references, pairs, stage, image, probe):
    key, targets, attackers = CASES[stage]
    row = pairs[key]
    source = references/key
    candidate = Path(row["sdl_directory"])
    if (row["stage"] != stage or sha(source/"fixture.sav") != row["fixture_sha256"] or
            sha(source/"SHA256SUMS") != row["manifest_sha256"] or
            sha(candidate/"report.json") != row["sdl"]["report"]):
        raise ValueError("wrong source identity")
    before = decode_save(source/"fixture.sav")
    points = []
    for receipt in row["saves"]:
        name = receipt["file"]
        paths = source/name, candidate/name
        if [sha(v) for v in paths] != [receipt["original"], receipt["sdl"]]:
            raise ValueError("changed pair")
        a, b = map(decode_save, paths)
        values = [[hp(actor(s, i)) for s in (a, b)] for i in targets]
        if (a[META:META+3] != b[META:META+3] or a[META+2] != stage or a[META] != receipt["turn"] or
                any(x == y for x, y in values) or points and values != points[0]["hp"]):
            raise ValueError("different state or new HP divergence")
        points.append(dict(turn=a[META], hp=values, original=receipt["original"], sdl=receipt["sdl"]))
        if len(points) == 1:
            first = a, b
    if not points:
        raise ValueError("no matching saves")
    result = (strike_receipt(original, image, probe, before, *first, targets, attackers) if attackers
              else item_receipt(original, image, probe, before, *first, targets[0]))
    return dict(case=key, stage=stage, fixture=row["fixture_sha256"], targets=targets, points=points,
                sdl=row["sdl"]["app"], calculation=result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "pairs", "references", "probe"):
        parser.add_argument("--"+name, type=Path, required=True)
    parser.add_argument("--stage", type=int, choices=CASES, required=True)
    args = parser.parse_args()
    original = ROOT/"original_game"
    image, fixups = checked_image(original/"FD2.EXE", args.image)
    result = run(original, args.references, load_json(args.pairs)["pairs"], args.stage, image,
                 args.probe.resolve(strict=True))
    result.update(fixups=fixups, image=sha(args.image), probe=sha(args.probe), pairs=sha(args.pairs),
                  scope="Exhaustive local outcomes only. No inferred runtime seed, AI choice or attack order.")
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
