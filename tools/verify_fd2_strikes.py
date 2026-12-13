"""首战反击和第 1 关村民受击的单击原指令对照。

入口 field_physical_attack_resolve @0x1ecc7（历史 FUN_0001c40f）。调用点
0x1e912，执行到共享尾声 0x111b2。只替代 Watcom 栈探测、地图查询和显示等待。
使用存档中的属性及站位作为局部输入，不推断实窗命中前的随机数或攻击顺序。
"""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

from fd2_original_cpu import checked_image, machine
from fd2_save_checks import decode_save
from run_original_comparison import archive_entry
from run_original_end_turn import META, STRIDE, UNITS

START, STOP = 0x1ecc7, 0x111b2
STACK, PAIR, RNG, STATE = 0x88100, 0x90000, 0x4ebe3, 0x627b8
ROW = struct.Struct("<10I")


def actor(save, raw):
    return save[UNITS+raw*STRIDE:UNITS+(raw+1)*STRIDE]


def terrain(grid, attrs, unit):
    width, height = struct.unpack_from("<HH", grid)
    x, y = unit[:2]
    if x >= width or y >= height:
        raise ValueError("actor outside map")
    cell, = struct.unpack_from("<I", grid, 4+4*(width*y+x))
    cost = attrs[4*(cell & 1023)+1]
    if cost >= 6:
        raise ValueError("unsupported terrain class")
    return cost


def inputs(original, paths):
    field = (original/"FDFIELD.DAT").read_bytes()
    shapes = (original/"FDSHAP.DAT").read_bytes()
    saves = []
    for path, expected in zip(paths, [(2, 12, 0), (3, 12, 0), (3, 21, 1), (4, 27, 1)]):
        data = decode_save(path)
        stage = expected[2]
        metadata = archive_entry(field, 3*stage+1)
        if data[META:META+3] != bytes(expected) or data[:len(metadata)] != metadata:
            raise ValueError(f"unexpected source at {path}")
        saves.append(data)
    second, third, village, arrived = saves
    # 用上一回合的 HP 和下一回合的位置，不把敌人移动或先后手当作已验证。
    player, enemy = actor(third, 2), actor(third, 11)
    villager = actor(arrived, 7)
    if (player[:2] != bytes((8, 16)) or enemy[:2] != bytes((7, 16)) or
            player[6:9] != bytes((2, 4, 4)) or enemy[6:9] != bytes((0, 96, 96)) or
            actor(second, 2)[64:66] != bytes((48, 0)) or player[64:66] != bytes((31, 0)) or
            enemy[64:66] != bytes((28, 0)) or villager[:2] != bytes((15, 6)) or
            actor(village, 7)[64:66] != bytes((42, 0)) or villager[6:9] != bytes((1, 134, 134))):
        raise ValueError("unexpected stage 0 or village encounter")
    target = villager[:5]+bytes((villager[5] & 0xfe,))+villager[6:64]
    cases = [
        ("stage0-11-to-2", 0, enemy, player[:64]+actor(second, 2)[64:66]+player[66:]),
        ("stage0-2-to-11", 0, player, enemy),
        ("village-21-to-7", 1, actor(arrived, 21), target+actor(village, 7)[64:66]+villager[66:]),
        ("village-23-to-7-hp20", 1, actor(arrived, 23), target+struct.pack("<H", 20)+villager[66:])]
    if len(paths) >= 6:
        walked, east = map(decode_save, paths[4:6])
        player = actor(walked, 1)
        enemy = actor(east, 8)
        if (walked[META:META+3] != bytes((3, 12, 0)) or east[META:META+3] != bytes((4, 14, 0)) or
                any(save[:937] != second[:937] for save in (walked, east)) or
                player[:2] != bytes((10, 15)) or player[6:9] != bytes((2, 9, 9)) or
                enemy[:2] != bytes((10, 14)) or enemy[6:9] != bytes((0, 96, 96)) or
                enemy[64:66] != bytes((7, 0)) or actor(walked, 8)[64:66] != enemy[64:66]):
            raise ValueError("unexpected turn 4 counterattack records")
        cases.append(("stage0-1-to-8", 0, player, enemy))
    if len(paths) == 8:
        after = [decode_save(path) for path in paths[6:]]
        if any(save[META:META+3] != bytes((5, 18, 0)) or save[:937] != second[:937] for save in after):
            raise ValueError("unexpected turn 5 saves")
        # 第 5 回合档中两名敌人坐标相同。每个单击分别取位置，保留受击前的属性和 HP。
        for attacker, defender, xy, hp in ((0, 4, (8, 12), 28), (0, 8, (9, 13), 7),
                                           (0, 10, (9, 13), 8), (12, 11, (10, 13), 28)):
            player, enemy = actor(east, attacker), actor(east, defender)
            if (player[6] != 2 or player[60] or enemy[6:9] != bytes((0, 96, 96)) or
                    enemy[64:66] != struct.pack("<H", hp) or
                    any(actor(save, attacker)[:2] != player[:2] or actor(save, defender)[:2] != bytes(xy)
                        for save in after)):
                raise ValueError("unexpected turn 5 counterattack records")
            cases.append((f"stage0-{attacker}-to-{defender}", 0, player, bytes(xy)+enemy[2:]))
    for name, stage, a, b in cases:
        if (abs(a[0]-b[0])+abs(a[1]-b[1]) != 1 or (a[5] | b[5]) & 1 or
                stage == 1 and a[6:9] != bytes((0, 96, 96))):
            raise ValueError("unexpected actor side or position")
        grid, attrs = archive_entry(field, 3*stage), archive_entry(shapes, 2*stage+1)
        yield name, a, b, [terrain(grid, attrs, unit) for unit in (a, b)]


def compare(image, probe, name, a, b, tiles, *, observed_hp=None):
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EBP, UC_X86_REG_EIP, UC_X86_REG_ESP

    raw = a+b+bytes(tiles)
    output = subprocess.check_output([str(probe.resolve(strict=True))], input=raw, timeout=30)
    if len(output) != ROW.size*65536:
        raise AssertionError("incomplete SDL strike results")
    cpu = machine(image)
    classes = {tuple(a[:2]): tiles[0], tuple(b[:2]): tiles[1]}
    calls, flashes, queries = [], [], []

    def read32(addr):
        return int.from_bytes(cpu.mem_read(addr, 4), "little")

    def observe(c, address, size, userdata):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret = read32(sp)
        if address == RNG:
            calls.append(ret-5)
            return
        if address == 0x12e38:
            xy = (read32(sp+4), read32(sp+8))
            queries.append(xy)
            c.mem_write(read32(sp+12)+5, bytes((classes[xy],)))
        if address == 0x11df2:
            flashes.append(read32(sp+12))
        c.reg_write(UC_X86_REG_ESP, sp+(8 if address == 0x3702f else 4))
        c.reg_write(UC_X86_REG_EIP, ret)

    for address in (RNG, 0x3702f, 0x12e38, 0x11df2, 0x3790a):
        cpu.hook_add(UC_HOOK_CODE, observe, begin=address, end=address)
    cpu.mem_write(0x53a45, struct.pack("<I", PAIR))
    cpu.mem_write(STACK, struct.pack("<III", 0x81000, 0, 1))
    counts, examples = Counter(), {}
    transitions = {} if observed_hp is not None else None
    for seed, expected in enumerate(ROW.iter_unpack(output)):
        calls.clear()
        flashes.clear()
        queries.clear()
        cpu.mem_write(PAIR, a+b)
        cpu.mem_write(STATE, struct.pack("<H", seed))
        cpu.mem_write(0x53ec8, struct.pack("<I", 777))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        cpu.emu_start(START, STOP, count=2500)
        missed = cpu.mem_read(0x53c6b, 1)[0]
        hp = int.from_bytes(cpu.mem_read(PAIR+STRIDE+64, 2), "little")
        damage = cpu.reg_read(UC_X86_REG_EBP)
        reward = read32(0x53ec8)
        state = int.from_bytes(cpu.mem_read(STATE, 2), "little")
        actual = (seed, len(calls), state, 1-missed, int(bool(flashes)), damage, hp,
                  reward, int.from_bytes(b[64:66], "little")-hp, int(hp == 0))
        if (cpu.reg_read(UC_X86_REG_EIP) != STOP or cpu.reg_read(UC_X86_REG_EAX) != hp or
                missed not in (0, 1) or calls != [0x1eebc, 0x1eee4, 0x1efa7][:len(calls)] or
                len(calls) not in ((1,) if missed else (2, 3)) or
                flashes not in ([], [63, 0, 63, 0]) or queries != list(classes) or
                cpu.mem_read(PAIR, 2*STRIDE) != a+b[:64]+struct.pack("<H", hp)+b[66:] or expected != actual):
            raise AssertionError(f"{name} seed={seed}: SDL={expected}, original={actual}, "
                                 f"calls={calls}, flashes={flashes}, map={queries}")
        key = (actual[3], actual[4], damage, hp, reward)
        counts[key] += 1
        examples.setdefault(key, seed)
        if observed_hp is not None and hp in observed_hp:
            transitions.setdefault(hp, {})[seed] = state
    result = dict(case=name, input_sha256=sha256(raw).hexdigest(), terrain=tiles,
                  output_sha256=sha256(output).hexdigest(), seeds=sum(counts.values()),
                  outcomes=[dict(hit=k[0], critical=k[1], damage=k[2], hp=k[3], reward=k[4],
                                 count=counts[k], first_seed=examples[k]) for k in sorted(counts)])
    return result if transitions is None else (result, transitions)


def counter_rewards(results, save):
    """检查四次独立单击的可行结果，不推断顺序或初值是否属于同一条随机数序列。"""
    by_name = {r["case"]: r["outcomes"] for r in results}
    checks = []
    for attacker, targets in ((0, (4, 8, 10)), (12, (11,))):
        contributions = []
        for raw in targets:
            unit = actor(save, raw)
            hp, = struct.unpack_from("<H", unit, 64)
            outcomes = by_name[f"stage0-{attacker}-to-{raw}"]
            matches = [o for o in outcomes if o["hp"] == hp]
            rewards = {o["reward"] for o in matches}
            if len(rewards) != 1 or bool(unit[5] & 1) != (hp == 0):
                raise AssertionError(f"unexpected HP, reward or removal at actor {raw}")
            contributions.append(dict(raw=raw, hp=hp, reward=rewards.pop(),
                                      seeds=sum(o["count"] for o in matches)))
        exp = actor(save, attacker)[60]
        if sum(row["reward"] for row in contributions) != exp:
            raise AssertionError(f"counterattack rewards differ from actor {attacker} experience")
        checks.append(dict(attacker=attacker, exp=exp, contributions=contributions))
    return checks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("image", "probe", "first-end", "third", "village"):
        parser.add_argument("--"+key, type=Path, required=True)
    parser.add_argument("--walk", type=Path)
    parser.add_argument("--east", type=Path)
    parser.add_argument("--fourth", type=Path, help="第 4 回合 END 后原版实跑目录")
    parser.add_argument("--fourth-sdl", type=Path, help="同一第 4 回合原版档启动的 SDL 实跑目录")
    args = parser.parse_args()
    if bool(args.walk) != bool(args.east):
        parser.error("supply --walk and --east together")
    if bool(args.fourth) != bool(args.fourth_sdl) or args.fourth and not args.east:
        parser.error("supply --fourth and --fourth-sdl together with --walk and --east")
    original = Path(__file__).resolve().parents[1]/"original_game"
    image, fixups = checked_image(original/"FD2.EXE", args.image)
    paths = [args.first_end/"measured.SAV", args.third/"turn-003.SAV",
             args.village/"turn-003.SAV", args.village/"turn-004.SAV"]
    if args.walk:
        paths.extend([args.walk/"turn-003.SAV", args.east/"turn-004.SAV"])
    if args.fourth:
        paths.extend([args.fourth/"turn-005.SAV", args.fourth_sdl/"turn-005.SAV"])
    rows = [compare(image, args.probe, *case) for case in inputs(original, paths)]
    extra = {}
    if args.fourth:
        extra["turn5"] = {name: counter_rewards(rows, decode_save(path))
                          for name, path in zip(("original", "sdl"), paths[6:])}
    files = [original/name for name in ("FD2.EXE", "FDFIELD.DAT", "FDSHAP.DAT")]
    print(json.dumps(dict(fixups=fixups, cases=sum(row["seeds"] for row in rows),
                          files={str(p): sha256(p.read_bytes()).hexdigest()
                                 for p in [*files, *paths, args.image, args.probe]},
                          scope="isolated strikes, 777 means unchanged reward, no runtime seed inference",
                          results=rows, **extra), indent=2))


if __name__ == "__main__":
    main()
