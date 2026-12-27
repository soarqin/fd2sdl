"""复核历史取指及介质重建结果，先计算净增量，再对有贡献的路线运行离屏对照。"""

import argparse
from bisect import bisect_left
import json
import os
from pathlib import Path
from struct import iter_unpack
import tempfile
import zlib

if __package__:
    from . import recover, report
else:
    import recover
    import report
from guest_coverage.report import check, read, ROOT, WORK, REFERENCES

MEDIA = REFERENCES.with_name("recovered-pc")


def load_pcs(folder, game, kind):
    lines = (folder / f"{game}-{kind}.tsv").read_text("ascii").splitlines()
    return {int(line.split()[0], 16) for line in lines[1:]}


def baseline(audit, args, output):
    # 分开审计。两种来源有同名微测试，不能用最后一次结果覆盖另一种来源。
    game = audit.name
    guest, merged = set(), set()
    sources = [("media", MEDIA, args.legacy)]
    if args.archive:
        sources.append(("archive", REFERENCES, args.archive))
    for label, root, traces in sources:
        folder = output / label
        folder.mkdir(exist_ok=True)
        result = audit.run(root.resolve(strict=True), traces, args.ida, folder, base_only=True)
        required = read(recover.recipe_path(game))["routes"]
        observed = {name[len(game) + 1:-17] for name in result["cases"]}
        check(not required.keys() - observed, f"{label}: incomplete guest baseline")
        for key, table in result["guest"]["tables"].items():
            check(key == "unused" or not table["missing"], f"{label}: missing {key} targets")
        expected = {"media": {"fd2": 33, "fdps": 4}, "archive": {"fd2": 60, "fdps": 48}}
        count = len(result["legacy_traces"])
        check(count >= expected[label][game], f"{label}: incomplete local baseline")
        (folder / f"{game}.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf8")
        guest |= load_pcs(folder, game, "guest")
        merged |= load_pcs(folder, game, "merged")
        print(game, label, len(result["cases"]), "guest,", count, "local", flush=True)
    return guest, merged


def selection(base, groups, size):
    # 对全部旧证据做差，去掉可由本批其他路线完全替代的用例。
    chosen = report.compact({name: report.bits(pcs - base, size) for name, pcs in groups.items()})
    seen = set(base)
    gains = {}
    for name in chosen:
        gains[name] = groups[name] - seen
        check(gains[name], "empty contribution")
        seen |= groups[name]
    check(all(pcs <= seen for pcs in groups.values()), "lost coverage during selection")
    return gains


def verified_prior(earlier, rows, groups):
    # 上一批只标明已取过证的路线。所有地址来自本次重新解压并核验的原始记录。
    known = set()
    for key, previous in earlier.items():
        check(key in rows and all(previous[k] == rows[key][k] for k in
                                  ("reference", "report_sha256", "trace_sha256", "fixture")),
              f"previous route missing or changed: {key}")
        known.update(groups[key])
    return known


def function_gaps(functions, instructions, guest, merged):
    """按函数块统计仍可增加取指覆盖的地址，不把函数间隙或共享尾部当作死代码。"""
    starts = sorted(instructions)
    rows = []
    for entry, name, chunks in functions:
        pcs = set()
        for begin, end in chunks:
            pcs.update(starts[bisect_left(starts, begin):bisect_left(starts, end)])
        if pcs - guest:
            rows.append((entry, name, len(pcs), len(pcs - guest), len(pcs - merged)))
    return sorted(rows, key=lambda r: (-r[4], -r[3], r[0]))


def missing_entries(instructions, incoming, hits, boundary):
    """按未执行路径的静态范围排序。只用 IDA 代码引用，绝不据此增加取指或扣减分母。"""
    check([pc for pc, _, _ in incoming] == list(instructions), "incomplete IDA reference table")
    missing = {pc for pc in instructions if pc < boundary and pc not in hits}
    successors = {}
    entries = {}
    for dest, sources, data in incoming:
        if dest not in missing:
            continue
        parents = set(sources)
        for pc in parents & missing:
            successors.setdefault(pc, set()).add(dest)
        if parents & hits:
            entries[dest] = parents & hits
    rows, reached = [], set()
    for dest, sources in entries.items():
        pending = [dest]
        seen = set()
        while pending:
            pc = pending.pop()
            if pc not in seen:
                seen.add(pc)
                pending.extend(successors.get(pc, ()))
        reached.update(seen)
        rows.append((dest, sorted(sources), len(seen), sum(instructions[p] for p in seen)))
    return sorted(rows, key=lambda r: (-r[3], r[0])), missing - reached


def no_static_path(instructions, incoming, hits, fixups):
    """保守地将数据引用、表外来源和 LE 代码指针都视作可能入口，跨运行库边界搜索。"""
    roots = hits | {report.BASE + off for _, target, off in fixups.values() if target == 1}
    roots.update(pc for pc, sources, data in incoming if data or any(s not in instructions for s in sources))
    _, isolated = missing_entries(instructions, incoming, roots, max(instructions) + 1)
    return isolated


def write_entries(database, game, output, static, merged, fixups):
    boundary = report.LIBRARY_START[game]
    incoming = database["incoming"]
    rows, isolated = missing_entries(static, incoming, merged, boundary)

    def addresses(items):
        return ",".join(hex(pc) for pc in items)

    def write_rows(name, candidates):
        (output / f"{game}-{name}.tsv").write_text(
            "destination\thit_sources\tpossible_instructions\tpossible_bytes\n"
            + "".join(f"{dest:#x}\t{addresses(sources)}\t{n}\t{size}\n"
                      for dest, sources, n, size in candidates), encoding="ascii")

    write_rows("entries", rows)
    # 运行库起点后还包含手写绘制例程。只按地址分区，保留从前半段进入的引用。
    late, _ = missing_entries({a: n for a, n in static.items() if a >= boundary},
                              [row for row in incoming if row[0] >= boundary], merged, max(static) + 1)
    write_rows("runtime-entries", late)
    (output / f"{game}-isolated.tsv").write_text(
        "va\tsize\tcode_sources\tdata_sources\n"
        + "".join(f"{pc:#x}\t{static[pc]}\t{addresses(sources)}\t{addresses(data)}\n"
                  for pc, sources, data in incoming if pc in isolated), encoding="ascii")
    unknown = no_static_path(static, incoming, merged, fixups)
    (output / f"{game}-no-path.tsv").write_text(
        "va\tsize\n" + "".join(f"{pc:#x}\t{static[pc]}\n" for pc in sorted(unknown)), encoding="ascii")
    paths = dict(entries=len(rows), isolated=len(isolated), isolated_bytes=sum(static[pc] for pc in isolated))
    unresolved = {}
    for label, early in (("before_runtime", True), ("from_runtime", False)):
        part = [pc for pc in unknown if (pc < boundary) == early]
        unresolved[label] = dict(instructions=len(part), bytes=sum(static[pc] for pc in part))
    return paths, unresolved


RUNTIME_SWITCHES = ("no87", "ail_log", "tz_rules", "fd2_mdi", "sound_card", "guest_time", "miles", "empty_disc")


def without_diagnostics(groups, plans):
    """单独统计普通运行也取得的指令。诊断路线与普通路线可以有重叠。"""
    return set().union(*(pcs for key, pcs in groups.items() if not any(plans[key].get(k) for k in RUNTIME_SWITCHES)))


def ai_magic_scores(audit, database):
    """只在内存中运行原版选择器，枚举得分相对次序。这里的执行不进入覆盖统计。"""
    from collections import Counter
    from itertools import product
    from struct import pack
    from unicorn import Uc, UC_ARCH_X86, UC_MODE_32, UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EBP, UC_X86_REG_EIP, UC_X86_REG_ESP

    fd2 = audit.name == "fd2"
    image = audit.image
    if fd2:
        start, end, reject, cast = 0x14f62, 0x15041, 0x14f7d, 0x15311
        physical, magic, item, number = 0x53c4f, 0x53c23, 0x53c33, 0x53c2f
        direct, choices = 0x13e1c, {0x14fdb}
        stops = {0x14f9b, 0x15006, 0x15039}
        check(image[0x13e11:0x13e1c] == bytes.fromhex("833d233c0500067c0a5756") and
              image[0x1534f:0x1535c] == bytes.fromhex("833d233c0500060f8c29010000"), "FD2 spell threshold")
    else:
        start, end, reject, cast = 0x12c8f, 0x12e26, 0x12cae, 0x13c90
        physical, magic, item, number = 0x63f78, 0x63f88, 0x63f8c, 0x63f90
        direct, choices = 0x106a4, {0x12d4f, 0x12d67, 0x12df0}
        stops = {0x12cde, 0x12d3d, 0x12d79, 0x12db0, 0x12dc2, 0x12e1e}
        check(image[0x10693:0x106a4] == bytes.fromhex("833d883f0600067c108b4518508b451450") and
              image[0x13cd9:0x13ce6] == bytes.fromhex("833d883f0600060f8c13010000"), "FDPS spell threshold")
    parents = {pc: set(src) for pc, src, _ in database["incoming"]}
    check(parents[cast] == choices | {direct} and
          all(start <= p < end for pc, src in parents.items() if start < pc < end for p in src),
          "unexpected AI selector entrance")
    cpu = Uc(UC_ARCH_X86, UC_MODE_32)
    cpu.mem_map(0x10000, 0x90000)
    cpu.mem_write(0x10000, bytes(image[0x10000:]))
    if not fd2:
        cpu.mem_write(0x63ff0, pack("<I", 0x80000))  # 给原版表查询提供独立的 7 字节记录。
    for pc in stops | choices | {reject}:
        cpu.hook_add(UC_HOOK_CODE, lambda uc, *_: uc.emu_stop(), begin=pc, end=pc)
    results = Counter()
    # 三项得分只相互比较及与 6 比较。两侧各取三个不同值，包含并列。
    for a, m, i in product(range(3, 9), repeat=3):
        for pc, score in zip((physical, magic, item), (a, m, i), strict=True):
            cpu.mem_write(pc, pack("<I", score))
        for spell, prefer, power in product((0, 20), (0, 1), (-256, 256)):
            cpu.mem_write(number, pack("<I", spell))
            cpu.reg_write(UC_X86_REG_ESP, 0x90000)
            cpu.reg_write(UC_X86_REG_EBP, prefer if fd2 else 0x91000)
            if fd2:
                cpu.mem_write(0x90000, pack("<i", power))
            else:
                cpu.mem_write(0x91000 - 0x1c, pack("<ii", prefer, power))
            cpu.emu_start(start, end, count=100)
            dest = cpu.reg_read(UC_X86_REG_EIP)
            check(dest in stops | choices | {reject, end} and (dest == reject) == (max(a, m, i) < 6) and
                  (dest not in choices or m == max(a, m, i) >= 6), "unexpected AI spell choice")
            results[dest] += 1
    check(set(results) == stops | choices | {reject, end}, "untested AI score decision")
    return dict(cases=sum(results.values()), cast=sum(results[p] for p in choices),
                exits={hex(pc): n for pc, n in sorted(results.items())})


def attack_markers(audit):
    """核对实际动作表的命中标记，区分空动作和缺少标记的非空动作。"""
    from struct import unpack_from

    code = audit.image
    if audit.name == "fd2":
        from analyze_fd2_audio import archive_entries

        data = (audit.home / "FIGANI.DAT").read_bytes()
        check(report.checksum(data) == read(ROOT / "docs/formats/original-reference.json")["files"]["FIGANI.DAT"]["sha256"]
              and code[0x2ec4d:0x2ec71] == bytes.fromhex(
                  "0fb6450039c77d1589f88b5c85080fb6442b0485c074e8ff442460ebe2837c2460007508"),
              "different FD2 motion table or marker loop")
        slots = archive_entries(data)
        check(len(slots) == 408, "different FIGANI count")
        empty, usable = [], []
        for unit, motion in enumerate(slots[1::3]):
            if motion == b"\x00\x00\x0a":
                empty.append(unit)
                if slots[3 * unit][0]:
                    usable.append(unit)
                continue
            offsets = unpack_from(f"<{motion[0]}I", motion, 8)
            check(any(motion[p + 4] for p in offsets), f"missing FD2 marker for {unit}")
        return dict(marked=len(slots) // 3 - len(empty), empty=empty, empty_with_idle=usable)

    import re
    from guest_coverage.templates import iter_resources

    identity = read(ROOT / "docs/fdps/reference-identity.json")["installation"]
    check(code[0x1978b:0x1979f] == bytes.fromhex("8078050074068b45b4ff45b4ebd4837db4007507") and
          code[0x1adb2:0x1adc6] == bytes.fromhex("8078050074068b45b0ff45b0ebd4837db0007518"),
          "different FDPS marker loop")
    marked = {}
    for file, pattern in (("FIGACT.VFS", r"ACT\d{3}\.SAF"), ("MISC.VFS", r"[ME]L\d\d\.SAF")):
        path = audit.home / file
        check(report.asset(path) == identity[file]["sha256"], f"different {file}")
        marked[file] = 0
        for name, clip in iter_resources(path, ".SAF"):
            if re.fullmatch(pattern, name.rsplit("/", 1)[-1]):
                count, table = unpack_from("<HI", clip, 12)
                offsets = unpack_from(f"<{count}I", clip, table)
                check(any(clip[p + 5] for p in offsets), f"missing FDPS marker in {name}")
                marked[file] += 1
    check(marked == {"FIGACT.VFS": 91, "MISC.VFS": 37}, "incomplete SAF action set")
    return marked


def fd2_animation_commands(home):
    """按帧内命令数和长度双重校验，跳过调色板和像素载荷。"""
    from analyze_fd2_audio import archive_entries
    from collections import Counter
    from struct import unpack_from

    data = (home / "ANI.DAT").read_bytes()
    identity = read(ROOT / "docs/formats/original-reference.json")["files"]["ANI.DAT"]
    check(report.checksum(data) == identity["sha256"], "different ANI.DAT")
    entries = archive_entries(data)
    frames, counts = 0, Counter()
    for entry in entries:
        count, width, height, pixels = unpack_from("<4H", entry, 0xa5)
        check(width * height == pixels, "different AFM dimensions")
        frames += count
        pos = 0xad
        for _ in range(count):
            size, commands = unpack_from("<HH", entry, pos)
            pos += 8
            end = pos + size
            for _ in range(commands):
                op = entry[pos]
                pos += 1
                counts[op] += 1
                if op in (1, 4, 5):
                    pos += {1: 768, 4: 1, 5: pixels}[op]
                elif op in (2, 6):
                    remaining = 768 if op == 2 else pixels
                    while remaining > 0:
                        code = entry[pos]
                        pos += 1
                        if code >= 0xc0:
                            pos += 1
                            remaining -= code & 63
                        else:
                            remaining -= 1
                    check(remaining == 0, "wrong AFM run length")
                elif op in (7, 8, 9):
                    runs, = unpack_from("<H", entry, pos)
                    pos += 2
                    if op == 9:
                        for _ in range(runs):
                            pos += 3 + entry[pos + 2]
                    else:
                        pos += runs * (3 if op == 7 else 4)
                else:
                    raise ValueError(f"unexpected ANI.DAT command {op}")
            check(pos == end, "wrong AFM command boundary")
        check(pos == len(entry), "wrong AFM frame boundary")
    return dict(entries=len(entries), frames=frames, commands=dict(counts))


def alternating_runs(data, width, height):
    """两作的定宽 RLE 每条 01 指令占用两倍列数。区分段内命中与刚好写到行末。"""
    check(width > 0 and height > 0, "invalid image extent")
    pos = runs = ends = 0
    for _ in range(height):
        remaining = width
        while remaining > 0:
            check(pos < len(data), "short image row")
            kind, size = divmod(data[pos], 64)
            count = size + 1
            pos += 1 + (1, 1, count, 0)[kind]
            runs += kind == 1
            remaining -= 2 * count if kind == 1 else count
        check(remaining == 0, "image row overflow")
        ends += kind == 1
    check(pos == len(data), "wrong image boundary")
    return runs, ends


def tile_runs(audit):
    """复核 sub_4E016、sub_4E0A2 和 sub_56A0D 等路径上的行末条件。"""
    from struct import unpack_from

    result = {}

    def inspect(key, data, width, height, offsets):
        row = result.setdefault(key, dict(images=0, runs=0, at_row_end=0))
        for start, end in zip(offsets, offsets[1:]):
            check(0 <= start < end <= len(data), "tile outside resource")
            runs, ends = alternating_runs(data[start:end], width, height)
            row["images"] += 1
            row["runs"] += runs
            row["at_row_end"] += ends

    if audit.name == "fd2":
        from analyze_fd2_audio import archive_entries

        for file in ("FDSHAP.DAT", "FDOTHER.DAT"):
            entries = archive_entries((audit.home / file).read_bytes())
            for sheet in (entries[::2] if file == "FDSHAP.DAT" else entries[1:2]):
                width, height, count = unpack_from("<HHH", sheet)
                check(width == height == 24, "wrong tile size")
                offsets = unpack_from(f"<{count}I", sheet, 6)
                inspect(file, sheet, width, height, (*offsets, len(sheet)))
        expected = {"FDSHAP.DAT": 8256, "FDOTHER.DAT": 20}
    else:
        from guest_coverage.templates import iter_resources

        for _, data in iter_resources(audit.home, ".CEL"):
            index, width, height, count, kind = unpack_from("<5H", data, 5)
            if kind == 2:
                inspect("CEL2", data, width, height, unpack_from(f"<{count + 1}I", data, index))
        for _, data in iter_resources(audit.home, ".SAF"):
            width, height = unpack_from("<HH", data, 7)
            count, index, size = unpack_from("<HII", data, 32)
            offsets = unpack_from(f"<{count}I", data, index)
            inspect("SAF", data, width, height, (*offsets, index + size))
        expected = {"CEL2": 28275, "SAF": 229238}
    check({key: row["images"] for key, row in result.items()} == expected, "unexpected tile count")
    return result


def fd2_terrain_runs(home):
    """按 sub_4E8D3 的四种控制字节走完每行，只记录含交替写入段的图号及段数。"""
    from analyze_fd2_audio import archive_entries
    from struct import unpack_from

    identity = read(ROOT / "docs/formats/original-reference.json")["files"]
    alternating, last = {}, {}
    for file in ("BG.DAT", "TAI.DAT"):
        data = (home / file).read_bytes()
        check(report.checksum(data) == identity[file]["sha256"], f"different {file}")
        entries = archive_entries(data)
        check(len(entries) == 56, f"different {file} image count")
        alternating[file] = {}
        last[file] = 0
        for index, entry in enumerate(entries):
            width, height = unpack_from("<HH", entry)
            runs, ends = alternating_runs(entry[4:], width, height)
            last[file] += ends
            if runs:
                alternating[file][index] = runs
    return dict(runs=alternating, at_row_end=last)


def fd2_call_conditions(audit, database):
    """对照序列事件、图形运算和 AI 施法的直接来源，不据此删除任何静态地址。"""
    from testing import sequence_beat_vectors as beat

    parents = {pc: set(sources) for pc, sources, _ in database["incoming"]}
    image = audit.image
    # boot_intro_title_menu 先读档校验，只有至少两项才可选 LOAD。进入后再以相同路径只读打开。
    check(parents[0x1f894] == {0x25ec8} and
          image[0x501b9:0x501c4] == image[0x50220:0x5022b] == b"rb\0FD2.SAV\0" and
          image[0x1f8a5:0x1f8ad] == bytes.fromhex("c744245001000000") and
          image[0x1fd81:0x1fd9d] == bytes.fromhex("68b901050068bc010500e89475010089c383c40885c00f847e000000") and
          image[0x1fdec:0x1fe0f] == bytes.fromhex(
              "3b86c7590000751bc7442450020000000fb647023dff0000007408c744245003000000") and
          image[0x1fe6a:0x1fe6f] == bytes.fromhex("8b5c24504b") and
          image[0x1fea4:0x1feb2] == bytes.fromhex("39dd750431ddeb8045e97affffff") and
          image[0x25f3f:0x25f48] == bytes.fromhex("83f8010f85dc010000") and
          image[0x25fb7:0x25fcf] == bytes.fromhex("68200205006823020500e85e13010089c683c40885c0742a"),
          "different FD2 title save checks")
    # ail_mdi_sequences_timer_service @0x43270 调用 0x42980。只统计控制器编号，不导出音符。
    music = (ROOT / "original_game/FDMUS.DAT").read_bytes()
    check(report.checksum(music) == beat.RESOURCE_SHA, "different music resource")
    offsets = [int.from_bytes(music[i:i+4], "little") for i in range(6, 90, 4)]
    controllers = {}
    tracks = 0
    for start, stop in zip(offsets, offsets[1:]):
        if music[start:stop] == b" \r\n":
            continue
        stream = beat.evnt_chunk(music[start:stop])
        tracks += 1
        for pos in beat.events(stream):
            if stream[pos] >> 4 == 11:
                number = stream[pos + 1]
                controllers[number] = controllers.get(number, 0) + 1
    check(tracks == 15 and max(controllers) < 108 and
          image[0x429ee:0x429f6] == bytes.fromhex("817c2408b0000000") and
          image[0x42a49:0x42a4e] == bytes.fromhex("83fd6f7238") and
          image[0x42a86:0x42a8b] == bytes.fromhex("83fd6c7210"), "different controller range")
    # sub_427C0 在序列偏移 0xd0 加上通道号的四倍后记录控制器。
    # 110、111、112 对应的三组状态在 sub_447D0 停止序列时读取。
    check(parents[0x427c0] == {0x429e6} and
          image[0x429df:0x429ee] == bytes.fromhex("8d86d000000050e8d5fdffff83c410") and
          image[0x42825:0x4283b] == bytes.fromhex("83f85b72490f861b01000083f87072290f8697000000") and
          image[0x4285e:0x42867] == bytes.fromhex("83f86e72047653eb5e") and
          image[0x428b8:0x428df] == bytes.fromhex(
              "31c088d08983c00000005f5ec331c088d08983000100005f5ec331c088d08983400100005f5ec3") and
          all(image[p:p+7] == b"\x83\xbe" + offset.to_bytes(4, "little") + b"\x40"
              for p, offset in ((0x4485f, 0x190), (0x44833, 0x1d0), (0x44844, 0x210))),
          "different sequence stop conditions")
    # sub_219AD 只在 cy - r < y < cy + r 时向 sqrt 传入 r² - (cy - y)²。
    check(parents[0x3ca4c] == {0x21a5e} and parents[0x21a37] == {0x21a35} and
          image[0x21a23:0x21a63] == bytes.fromhex(
              "8b44242c29e839c67eeb8b44242c01e839c67de18b44242c29f050e8ef5e0100"
              "83c40489ea0fafd50fafc029c28954240cdb44240c83ec08dd1c24e8e9af0100") and
          image[0x3ca4c:0x3ca53] == bytes.fromhex("f644240b807423"), "different circle sqrt guards")
    # 0x31029 只走阵营 0 且法术编号 >= 10 的绘制。AI 进入完整战斗前已排除这一段编号。
    check(parents[0x2ff01] == {0x15400, 0x1d43c} and
          image[0x153de:0x153e7] == bytes.fromhex("833d2f3c05000a7d23") and
          image[0x153f6:0x15405] == bytes.fromhex("ff352f3c0500ff74244ce8fcaa0100") and
          image[0x31193:0x311a3] == bytes.fromhex("8b4424080fb6400685c00f8481feffff") and
          image[0x31024:0x3102e] == bytes.fromhex("83fe0a7c0583fe1c7517"), "different AI spell guards")
    # field_cell_selection_execute @0x115b6 把第一个栈参数保存在 EDI。
    # sub_14742 @0x14742 只在这里调用，第四参输出指针始终为零。
    check(parents[0x14742] == {0x1175f} and
          image[0x115c0:0x115cb] == bytes.fromhex("5356575583ec148b7c2428") and
          image[0x1174c:0x11764] == bytes.fromhex("576a00ff742410ff35b53a0500ff35b13a0500e8de2f0000") and
          image[0x1474c:0x14757] == bytes.fromhex("5356575583ec088b74242c") and
          image[0x147d5:0x147da] == bytes.fromhex("83fe027509") and
          image[0x147f9:0x14800] == bytes.fromhex("837c242800740b"), "different FD2 selection arguments")
    constants = {0x18981: 4, 0x18f76: 0, 0x1bdf2: 6, 0x1bedb: 3, 0x1d238: 6}
    fields = {0x1bd54: "0fb6461550", 0x1d1da: "0fb6460650", 0x1d2e3: "0fb6450650"}
    items = set(image[0x602ad + 21:0x602ad + 215 * 23:23])
    spells = set(image[0x619fd + 6:0x619fd + 36 * 7:7])
    check(parents[0x115b6] == constants.keys() | fields.keys() | {0x1d3ac} and
          all(image[pc-2:pc] == bytes((0x6a, arg)) for pc, arg in constants.items()) and
          all(image[pc-5:pc] == bytes.fromhex(code) for pc, code in fields.items()) and
          image[0x1d398:0x1d3ac] == bytes.fromhex("bf0400000085c07505bf0500000089e0506a0057") and
          items == {0, 1, 5} and spells == {0, 1, 3}, "different FD2 selection types")
    # sub_1B14B 的第二参是战况面板帧号。展开循环从 0 到 11，收起循环从 11 到 0。
    check(parents[0x1b14b] == {0x1b2c8, 0x1b3c9} and
          image[0x1b15d:0x1b161] == bytes.fromhex("8b5c2418") and
          image[0x1b16f:0x1b174] == bytes.fromhex("83fb0c7e07") and
          image[0x1b290:0x1b292] == bytes.fromhex("31db") and
          image[0x1b2c6:0x1b2cd] == bytes.fromhex("5356e87efeffff") and
          image[0x1b2e8:0x1b2ee] == bytes.fromhex("4383fb0c7ca6") and
          image[0x1b38e:0x1b393] == bytes.fromhex("bb0b000000") and
          image[0x1b3c7:0x1b3ce] == bytes.fromhex("5356e87dfdffff") and
          image[0x1b3e9:0x1b3ee] == bytes.fromhex("4b85db7da7"), "different FD2 overview loops")
    # field_town_selection_execute @0x26907 选项 0 进入旅馆，只有其他选项能进入商店。
    # sub_279BC 在返回前又检查一次选项 0。核对期间所有直接引用，保留间接写入的可能。
    shop_refs = {pc for pc, (_, obj, off) in audit.fix.items()
                 if obj == 2 and off == 0x3f4a and 0x26924 <= pc < 0x27d22}
    check(parents[0x279bc] == {0x26966} and
          image[0x26907:0x26924] == bytes.fromhex("833d4a3f05000075146a006a0de85ef0ffff83c40857e8de290000eb47") and
          image[0x27d19:0x27d22] == bytes.fromhex("833d4a3f0500007508") and
          len(shop_refs) == 13 and all(image[pc-2:pc] in (b"\x83\x3d", b"\x8b\x0d") or image[pc-1] == 0xa1
                                       for pc in shop_refs), "different FD2 shop option path")
    # 超过 26 关时 0x267d3 改查 20 人上限。先核实实际 30 关中哪些关允许进入城镇。
    town = [i for i, flag in enumerate(image[0x523e7:0x52405]) if not flag]
    external = {(source, pc) for pc, sources in parents.items() if 0x2637f <= pc < 0x265e5
                for source in sources if not 0x2637f <= source < 0x265e5}
    check(parents[0x2670e] == {0x265af} and external == {(0x26279, 0x2637f)} and max(town) == 26 and
          image[0x2626d:0x2627f] == bytes.fromhex("a1033c050080b8e7230500000f8400010000") and
          image[0x2637a:0x2637f] == bytes.fromhex("e966020000") and
          image[0x267ca:0x267da] == bytes.fromhex("833d033c05001a7e2a833dfb3b050014"), "different FD2 town gate")
    return dict(tracks=tracks, controllers=controllers, sqrt_site=0x21a5e, ai_full_spell_limit=10,
                town_flag_zero=town,
                shop_option_refs=sorted(shop_refs), absent_stop_controllers=sorted({110, 111, 112} - controllers.keys()),
                alternating_runs=fd2_terrain_runs(audit.home), afm=fd2_animation_commands(audit.home),
                title_save_reads=[0x1fd8b, 0x25fc1],
                selection_calls=sorted(parents[0x115b6]), item_targets=sorted(items), spell_targets=sorted(spells),
                selection_output=0, overview_frame_range=[0, 11])


def fdps_sequence_calls(audit, hits):
    """由 AIL 日志格式串定位三个入口。含 IDA 未建函数的区域，用整个对象的 rel32 和 LE 指针交叉核对。"""
    wrappers = (
        (0x407cf, 0x40825, b"AIL_init_sequence(",   0x40847, 0x4a0f0),
        (0x408c8, 0x40913, b"AIL_start_sequence(",  0x4092b, 0x4a4a0),
        (0x409a2, 0x409ed, b"AIL_resume_sequence(", 0x40a05, 0x4a5b0),
    )
    image = audit.image
    transfers = {target: set() for entry, _, _, _, body in wrappers for target in (entry, body)}
    for site in range(report.BASE, report.BASE + audit.size - 4):
        if image[site] in (0xe8, 0xe9):
            dest = site + 5 + int.from_bytes(image[site + 1:site + 5], "little", signed=True)
            if dest in transfers:
                transfers[dest].add(site)
    pointers = {report.BASE + off for _, obj, off in audit.fix.values() if obj == 1}
    check(pointers.isdisjoint(transfers), "unexpected sequence entry pointer")
    for entry, arg, label, site, body in wrappers:
        offset = int.from_bytes(audit.raw[arg:arg+4], "little")
        check(audit.fix.get(arg) == (4, 2, offset) and image[arg-1] == 0x68 and
              image.startswith(label, 0x60000 + offset) and image[site] == 0xe8 and
              not transfers[entry] and transfers[body] == {site}, "different sequence API references")
    check(audit.raw[0x48fdf:0x48fe9] == bytes.fromhex("837804040f8551060000") and
          audit.raw[0x4a4f2:0x4a4fc] == bytes.fromhex("837f04040f859e000000"), "different AIL state checks")
    return dict(rel32={hex(k): sorted(v) for k, v in transfers.items()}, reached=sorted(hits.intersection(transfers)))


def fdps_blit_calls(raw, direct_calls, pushed_argument):
    """sub_568DB 的第七参是绘制模式。按原始字节区分常量、图层及两处转发。"""
    def modes(entry, index, variable):
        by_mode = {}
        forwarded = set()
        for site in direct_calls(entry):
            pc = pushed_argument(site, index)
            if raw[pc] == 0x6a:
                mode = raw[pc + 1]
                by_mode[mode] = by_mode.get(mode, 0) + 1
            else:
                forwarded.add(site)
        check(forwarded == variable, f"unexpected blit caller at {entry:#x}")
        return by_mode

    direct = modes(0x568db, 7, {0x13fbb, 0x1ef2c, 0x2c61d, 0x2dc06})
    icons = modes(0x2dba0, 8, set())
    actors = modes(0x1ee10, 4, {0x1f9aa})
    check(sum(direct.values()) == 42 and direct.keys() == {0, 8, 9, 11} and
          icons == {0: 50, 4: 4} and actors == {3: 2}, "different blit modes")
    check(raw[0x2dbea:0x2dbee] == bytes.fromhex("8b453050") and
          raw[0x1ef09:0x1ef0d] == bytes.fromhex("8b452050") and
          raw[0x1f963:0x1f977] == bytes.fromhex("a8017409c745fc03000000eb07c745fc00000000") and
          raw[0x1f990:0x1f994] == bytes.fromhex("8b45fc50") and
          raw[0x2c5ee:0x2c604] == bytes.fromhex("837d30017506c645f40aeb04c645f40931c08a45f450"),
          "different icon or actor mode forwarding")
    check(raw[0x13f99:0x13f9f] == bytes.fromhex("8b4514ff7020") and
          direct_calls(0x13ed0) == {0x140b3} and direct_calls(0x13fd0) == {0x14298} and
          raw[0x14221:0x14227] == bytes.fromhex("83782000753e") and
          raw[0x14238:0x1423f] == bytes.fromhex("c745d400000000") and
          raw[0x14258:0x1425f] == bytes.fromhex("c745d409000000"), "different SAF mode forwarding")
    return dict(direct=direct, icons=icons, actors=actors, saf_override=0x14225)


def fdps_saf_modes(raw, database, instructions, direct_calls, pushed_argument):
    """追到 SAF 调用者的局部记录。这里只统计直接赋值，不能排除别名或间接调用。"""
    from capstone import Cs, CS_ARCH_X86, CS_MODE_32, CS_AC_WRITE
    from capstone.x86_const import X86_REG_EBP, X86_OP_MEM, X86_OP_IMM

    check(raw[0x141d5:0x141e4] == bytes.fromhex("6a248b4514508d45b450e830930200") and
          raw[0x14059:0x14068] == bytes.fromhex("6a248b4514508d45b850e8ac940200") and
          raw[0x14294:0x14298] == bytes.fromhex("8d45b450") and
          raw[0x140af:0x140b3] == bytes.fromhex("8d45b850"), "different SAF record copies")
    engine = Cs(CS_ARCH_X86, CS_MODE_32)
    engine.detail = True
    pcs = sorted(instructions)
    spans = {entry: chunks for entry, _, chunks in database["functions"]}
    local = {}
    wrappers = {0x1a370: (4, {0x19a02, 0x19db6}), 0x1ea80: (1, {0x1e934, 0x1ea1a})}
    calls = direct_calls(0x14140)
    sites = [(pc, 1) for pc in calls]
    for entry, (arg, expected) in wrappers.items():
        check(direct_calls(entry) == expected, "different SAF wrapper callers")
        sites.extend((pc, arg) for pc in expected)
    forwarded = set()
    for pc, arg in sites:
        push = pushed_argument(pc, arg)
        load = pcs[bisect_left(pcs, push) - 1]
        ins = next(engine.disasm(raw[load:push], load))
        check(raw[push] == 0x50 and load + ins.size == push and ins.op_str.startswith("eax, ") and
              ins.operands[1].type == X86_OP_MEM and ins.operands[1].mem.base == X86_REG_EBP and
              not ins.operands[1].mem.index, f"different SAF record argument at {pc:#x}")
        offset = ins.operands[1].mem.disp
        entry, = [f for f, chunks in spans.items() if any(a <= pc < b for a, b in chunks)]
        if entry in wrappers:
            check(ins.mnemonic == "mov" and offset == 0x10 + 4 * wrappers[entry][0], "different SAF forwarding")
            forwarded.add(pc)
        else:
            check(ins.mnemonic == "lea" and offset < 0 and local.setdefault(entry, offset) == offset,
                  f"different SAF local at {pc:#x}")
    check(len(calls) == 75 and len(local) == 16 and forwarded == {0x1a3e1, 0x1a411, 0x1a437, 0x1eadf},
          "different SAF caller set")
    modes = {}
    for entry in local.keys() | wrappers.keys():
        for a, b in spans[entry]:
            for pc in pcs[bisect_left(pcs, a):bisect_left(pcs, b)]:
                ins = next(engine.disasm(raw[pc:pc + instructions[pc]], pc))
                check(ins.size == instructions[pc], f"wrong SAF instruction length at {pc:#x}")
                if not ins.operands or ins.operands[0].type != X86_OP_MEM:
                    continue
                dest = ins.operands[0]
                if entry in wrappers:
                    if dest.access & CS_AC_WRITE and dest.mem.base != X86_REG_EBP:
                        check(dest.mem.disp in (12, 16, 20, 24), "different SAF wrapper write")
                elif dest.mem.base == X86_REG_EBP and dest.mem.disp == local[entry] + 0x20:
                    check(ins.mnemonic == "mov" and dest.size == 4 and not dest.mem.index and
                          ins.operands[1].type == X86_OP_IMM, f"unknown SAF mode at {pc:#x}")
                    mode = ins.operands[1].imm
                    modes[mode] = modes.get(mode, 0) + 1
    check(modes == {0: 23, 3: 2, 9: 6}, "different SAF mode writes")
    return dict(calls=len(calls), stack_records=len(local), forwarded=sorted(forwarded), mode_writes=modes)


def fdps_field_conditions(audit, direct_calls, pushed_argument):
    """核对未执行的物品菜单、简短战斗、轮换图标和音效分支的直接来源。"""
    raw = audit.raw
    # sub_252B0 复制四个零。没有相邻友军时也只改第二项，首项仍可选。
    check(direct_calls(0x160e0) == {0x2534b} and
          raw[0x252c8:0x252d4] == bytes.fromhex("8d7dacbe604d0100a5a5a5a5") and
          audit.fix.get(0x252cc) == (4, 1, 0x14d60) and raw[0x24d60:0x24d70] == bytes(16) and
          raw[0x2533a:0x2534b] == bytes.fromhex("837de8007507c745b0010000008d45ac50"),
          "different FDPS item menu defaults")
    # sub_1D5D0 的下边缘分支需要 y + 22 >= 195。聚焦后的目标通常距顶端至多 144 像素。
    # 第二条血条的调用要先通过 sub_137E0 的距离 1 检查。
    check(direct_calls(0x1d5d0) == {0x1cdd6, 0x1cdfd, 0x1ef54, 0x1ef79} and
          direct_calls(0x1cdc0) == {0x12f25} and direct_calls(0x1ef40) == {0x1c483} and
          {0x12efc, 0x1cde6, 0x1ef64} <= direct_calls(0x137e0) and
          raw[0x13861:0x13875] == bytes.fromhex("8b45f00345f483f8017409c745fcffffffffeb62") and
          raw[0x1cdee:0x1cdf3] == bytes.fromhex("83f8017514") and
          raw[0x1ef6c:0x1ef71] == bytes.fromhex("83f8017512") and
          raw[0x1d67a:0x1d68a] == bytes.fromhex("3dc30000007c098b451483400405eb07") and
          audit.fix.get(0x2d94c) == (4, 2, 0x9ccc) and audit.fix.get(0x2d956) == (4, 2, 0x9ce0) and
          raw[0x2d944:0x2d95a] == bytes.fromhex("3d900000007e32a1cc9c00002d90000000a3e09c0000"),
          "different FDPS short battle limits")
    # sub_2CCD0 先计数，按活动数取余再加一。非负计数器不可能在第二次扫描时越过最后一项。
    refs = {pc for pc, (_, obj, off) in audit.fix.items() if obj == 2 and off == 0x168}
    check(direct_calls(0x2ccd0) == {0x2d1aa} and refs == {0x2ce22, 0x2d1a2} and
          raw[0x2ce20:0x2ce26] == bytes.fromhex("ff0568010000") and
          raw[0x2d1a0:0x2d1aa] == bytes.fromhex("ff35680100008b451450") and
          audit.fix.get(0x2cce7) == (4, 1, 0x1b28e) and raw[0x2b28e:0x2b293] == bytes([35, 34, 36, 37, 39]) and
          raw[0x2cd2f:0x2cd4e] == bytes.fromhex("837df8007509c745fcffffffffeb568b45188b5518c1fa1ff77df842895518") and
          raw[0x2cd74:0x2cd8b] == bytes.fromhex("8038007412834518ff837d180075088b45f48945fceb09"),
          "different FDPS status rotation")
    stop, play = direct_calls(0x305c0), direct_calls(0x30a00)
    check(stop == {0x19122, 0x1b8c6} and play == {0x1dfe4, 0x21a4a, 0x26488, 0x28a1e, 0x2a225, 0x36941} and
          raw[0x305cc:0x305d2] == bytes.fromhex("837d14ff741a") and
          raw[0x30b96:0x30b9c] == bytes.fromhex("837d20ff741e") and
          all(raw[pc:pc+2] == b"\x6a\xff" for sites, index in ((stop, 1), (play, 4))
              for pc in (pushed_argument(site, index) for site in sites)), "different FDPS sound arguments")
    # sub_15D00 的第四项初值为零。前三项会因武器、背包、法术和状态禁用。
    image = audit.image
    check(direct_calls(0x15d00) == {0x1569d, 0x15793} and
          image[0x15488:0x15494] == bytes.fromhex("8d7dc8be30470100a5a5a5a5") and
          image[0x14730:0x14740] == bytes(16) and
          all(image[pc-12:pc] == bytes.fromhex("8d45c8508d45b8508b451450") for pc in (0x1569d, 0x15793)) and
          image[0x15dd5:0x15def] == bytes.fromhex("8b451450e862f4000083c40485c0750a8b451cc7400801000000") and
          image[0x15e01:0x15e0b] == image[0x15e23:0x15e2d] == bytes.fromhex("8b451cc7400401000000") and
          image[0x15e40:0x15e46] == bytes.fromhex("837d9c047c07") and
          image[0x15e5a:0x15e69] == bytes.fromhex("83380075088b459c8945a0eb09ebdf") and
          direct_calls(0x252b0) == {0x16066} and
          image[0x252db:0x252eb] == bytes.fromhex("8b451450e85cffffff83c40485c0750b"),
          "different FDPS action menu")
    # 主循环收到 0、1、2 以外的战果时才会走 0x29385。逐条复核所有直接引用。
    results = {pc for pc, (_, obj, off) in audit.fix.items() if obj == 2 and off == 0x9da0}
    stores = [int.from_bytes(image[p+4:p+8], "little") for p in results if image[p-2:p] == b"\xc7\x05"]
    check(len(results) == 59 and [stores.count(i) for i in range(3)] == [6, 25, 15] and
          sum(image[p-2:p] == b"\x83\x3d" for p in results) == 12 and 0x2936c in results and
          image[0x2936b:0x29387] == bytes.fromhex("a1a09d06008945c4837dc401720e837dc401760a837dc4027410eb25"),
          "different FDPS battle results")
    return dict(item_menu_default=0, short_bar_threshold=173, status_counter_refs=sorted(refs),
                action_defaults=list(image[0x14730:0x14740:4]), result_writes=[stores.count(i) for i in range(3)],
                sound_stop_default=sorted(stop), sound_play_default=sorted(play))


def speaker_ids(data):
    """按小端片段表读取 0xffef 后的有符号编号。0xffee 后的参数是槽号。"""
    check(len(data) >= 4 and len(data) % 2 == 0, "bad text size")
    first = int.from_bytes(data[:2], "little")
    check(2 <= first < len(data) and first % 2 == 0, "bad text index")
    offsets = [n for n, in iter_unpack("<H", data[:first])] + [len(data)]
    ids = []
    for start, end in zip(offsets, offsets[1:]):
        check(start < end <= len(data) and end % 2 == 0, "bad text fragment")
        words = (n for n, in iter_unpack("<H", data[start:end]))
        for word in words:
            if word == 0xffff:
                break
            if word in (0xffef, 0xffee):
                arg = next(words, None)
                check(arg is not None, "missing speaker argument")
                if word == 0xffef:
                    ids.append(arg if arg < 0x8000 else arg - 0x10000)
        else:
            raise ValueError("unterminated text fragment")
    return len(offsets) - 1, ids


def fdps_text_conditions(audit, direct_calls, pushed_argument):
    from guest_coverage.templates import iter_resources

    # sub_205B0 在 0x207d7 检查负头像。sub_20A70 转发第三参，场外角色沿用原文本编号。
    raw = audit.raw
    calls = direct_calls(0x205b0)
    masked = 0
    for pc in calls - {0x20c35}:
        pos = pushed_argument(pc, 1)
        if raw[pos:pc] == b"\x50":
            check(raw[pos-5:pos] == bytes.fromhex("25ff000000"), "unmasked portrait")
            masked += 1
        else:
            check(raw[pos] in (0x6a, 0x68) and int.from_bytes(raw[pos+1:pc], "little", signed=True) >= 0,
                  "unexpected portrait constant")
    check(len(calls) == 41 and 0x20c35 in calls and masked == 15 and
          direct_calls(0x20a70) == {0x202a9, 0x202bb, 0x20347} and
          raw[0x207d1:0x207d7] == bytes.fromhex("837d14007d23") and
          raw[0x20a9f:0x20aa9] == bytes.fromhex("837d14ff0f8488010000") and
          raw[0x20c31:0x20c35] == bytes.fromhex("8b451c50") and
          raw[0x2025a:0x20292] == bytes.fromhex(
              "8b45140fbf40028945d88d45f0508b45d850e8afd9000083c4088945e4837df000740b31c08b55f08a42078945d8837de4ff74258b45d850")
          and raw[0x202b3:0x202bb] == bytes.fromhex("8b45d8506a006aff") and
          raw[0x20321:0x20330] == bytes.fromhex("31c08b55f08a42078945d88b45d850"), "different portrait path")
    text = [speaker_ids(data) for _, data in iter_resources(audit.home / "FIELD.VFS", ".TXT")]
    ids = [n for _, values in text for n in values]
    fragments = sum(n for n, _ in text)
    check((len(text), fragments, len(ids), min(ids), max(ids)) == (66, 1746, 1467, 0, 146),
          "different dialogue speakers")
    # sub_17530 在原格式 %.3d 的精度位置写入一位数字。零宽度直接走 %d。
    widths = []
    for pc in direct_calls(0x17530):
        if pc in (0x17e2d, 0x17e53, 0x17e79):
            # 这三处先压入宽度，再调用 sub_18350 算数值，随即弹出内层调用的唯一参数。
            pos = pc - 27
            check(pc - 23 in direct_calls(0x18350) and raw[pos:pos+3] == b"\x6a\x02\x6a" and
                  raw[pc-18:pc-15] == b"\x83\xc4\x04" and pushed_argument(pc, 3) == pc - 15,
                  "different nested number argument")
        else:
            pos = pushed_argument(pc, 4)
        check(raw[pos] == 0x6a and raw[pos + 1] <= 9, "unexpected number width")
        widths.append(raw[pos + 1])
    image = audit.image
    check(len(widths) == 48 and image[0x14854:0x14859] == b"%.3d\0" and
          image[0x1753c:0x17546] == bytes.fromhex("8d7de8be54480100a5a4") and
          image[0x175ae:0x175b6] == bytes.fromhex("8a452004308845ea") and
          image[0x1759a:0x175a2] == bytes.fromhex("8b45f8c64428d43f") and
          image[0x615a8:0x615ab] == b"%d\0" and image[0x615ac:0x615ae] == b"+\0",
          "different number format")
    return dict(files=len(text), fragments=fragments, speakers=len(ids), speaker_range=[min(ids), max(ids)],
                portrait_calls=len(calls), masked=masked, width_calls=len(widths), widths=sorted(set(widths)))


def fdps_call_conditions(audit, database, instructions, hits):
    """用 IDA 的直接调用关系定位，按 FDPS.EXE 的原始指令和 LE 修正项独立核对。"""
    parents = {pc: set(sources) for pc, sources, _ in database["incoming"]}
    raw = audit.raw

    def direct_calls(dest):
        sites = parents[dest]
        for site in sites:
            check(raw[site] == 0xe8 and site + 5 + int.from_bytes(raw[site + 1:site + 5], "little", signed=True)
                  == dest, f"unexpected FDPS call at {site:#x}")
        return sites

    def pushed_argument(site, index):
        # 只接受单一前驱的连续压栈序列，遇到分支、调用或栈调整就不能推断常量。
        count = 0
        while count < index:
            check(len(parents[site]) == 1, f"ambiguous FDPS caller at {site:#x}")
            pc, = parents[site]
            check(pc + instructions[pc] == site, f"nonlinear FDPS caller at {site:#x}")
            ins = next(audit.engine.disasm(raw[pc:site], pc))
            check(ins.size == site - pc and ins.mnemonic in ("mov", "movsx", "add", "lea", "imul", "inc", "dec", "and",
                                                             "xor", "sub", "sar", "idiv", "push") and "esp" not in ins.op_str,
                  f"unknown FDPS argument source at {pc:#x}")
            count += ins.mnemonic == "push"
            site = pc
        return site

    # sub_11460 的 0x114f2 要求第六参低字节为 2、第四参非零。唯一传 2 的调用把第四参置零。
    route_modes = {0x11a95: 0, 0x11adf: 1, 0x11d2f: 0, 0x1272d: 2, 0x15609: 0}
    check(direct_calls(0x11460) == route_modes.keys() and
          raw[0x1149a:0x114a8] == bytes.fromhex("31c08a452883f8020f8530010000") and
          raw[0x114ec:0x114f2] == bytes.fromhex("837d20007409"), "wrong route mode tests")
    for site, mode in route_modes.items():
        pc = pushed_argument(site, 6)
        load = bytes.fromhex("31c0") if mode == 0 else b"\xb8" + mode.to_bytes(4, "little")
        check(parents[pc] == {pc - len(load)} and raw[pc-len(load):pc+1] == load + b"\x50",
              f"wrong route mode at {site:#x}")
    check(pushed_argument(0x1272d, 4) == 0x1271f and raw[0x1271f:0x12721] == b"\x6a\x00",
          "wrong route mode 2 argument")
    # main @0x29220 三次读取 Disk.No。格式串与输入文件分开，改文件内容不能选择另一种转换。
    scans = direct_calls(0x43243)
    check(direct_calls(0x4d2da) == {0x43235} and direct_calls(0x43207) == {0x4325b} and
          scans == {0x2928b, 0x292a1, 0x292b9} and raw[0x61c38:0x61c3b] == b"%s\x00" and
          all(raw[pc-10:pc] == bytes.fromhex("b8381c0000508b45fc50") and
              audit.fix.get(pc-9) == (4, 2, 0x1c38) for pc in scans), "different scanf conversion")
    # sub_1FF60 把第六个参数原样传给 sub_1FD80。后者在 0x1fd99 决定是否填字模背景。
    callers = direct_calls(0x1ff60)
    check(len(callers) == 207 and all(raw[pc:pc + 2] == b"\x6a\x00"
                                      for pc in (pushed_argument(site, 6) for site in callers)),
          "unexpected text fill argument")
    check(direct_calls(0x1fd80) == {0x20222, 0x2038e} and
          all(raw[pc - 3:pc + 1] == bytes.fromhex("8b452850")
              for pc in (pushed_argument(site, 6) for site in parents[0x1fd80])) and
          raw[0x1fd99:0x1fd9f] == bytes.fromhex("837d28007455"), "wrong glyph fill path")
    # byte_6404A 的两处直接引用分别是清零和比较。仍需考虑间接写入。
    refs = {at for at, (_, target, off) in audit.fix.items() if target == 2 and off == 0x404a}
    check(refs == {0x2969a, 0x1fdf6} and raw[0x29698:0x2969f] == bytes.fromhex("c6054a40000000") and
          raw[0x1fdf4:0x1fdfd] == bytes.fromhex("803d4a40000000746a"), "wrong glyph outline flag")
    # sub_2DC20 先写 *out，遍历完战场才检查 out 自身是否为零。三个调用点都传栈地址。
    outputs = direct_calls(0x2dc20)
    check(outputs == {0x1018b, 0x104dd, 0x2026c} and
          all(raw[p - 8:p] == bytes.fromhex("8d45f0508b45d850" if p == 0x2026c else "8d45e4508b45e850")
              for p in outputs) and raw[0x2dc34:0x2dc3d] == bytes.fromhex("8b4518c70000000000") and
          raw[0x2dc8f:0x2dc95] == bytes.fromhex("837d18007542"), "wrong roster lookup condition")
    # sub_15470 的两条取消路径都要读 0x60004。核实初值及其直接引用，不能排除间接写入。
    cancel = {at for at, (_, target, off) in audit.fix.items() if target == 2 and 4 <= off < 8}
    check(raw[0x60004:0x60008] == bytes(4) and cancel == {0x156b4, 0x157b0} and
          raw[0x156b2:0x156bb] == bytes.fromhex("833d0400000000753d") and
          raw[0x157ae:0x157b7] == bytes.fromhex("833d04000000007431"), "wrong move cancellation conditions")
    # sub_2F2F0 @0x2f308 的第二个参数为零时另走一段复制。直接用正立即数的
    # 调用和经 sub_2FB80 转发的调用分开核对。其余寄存器传参不推断常量。
    copies = direct_calls(0x2f2f0)
    check(len(copies) == 130 and raw[0x2f308:0x2f30e] == bytes.fromhex("837d1800753d"),
          "wrong copy stride branch")
    variable = set()
    for site in copies:
        pc = pushed_argument(site, 2)
        if raw[pc] == 0x50:
            variable.add(site)
        else:
            check(raw[pc] in (0x68, 0x6a) and int.from_bytes(raw[pc+1:pc+instructions[pc]], "little", signed=True) > 0,
                  f"unexpected copy stride at {site:#x}")
    forward = direct_calls(0x2fb80)
    check(0x2fdfb in variable and pushed_argument(0x2fdfb, 2) == 0x2fdea and
          parents[0x2fdea] == {0x2fde7} and raw[0x2fde7:0x2fdeb] == bytes.fromhex("8b451850") and
          forward == {0x2423c, 0x2447a, 0x244e5, 0x24635} and
          all(raw[pc:pc+5] == bytes.fromhex("6840010000") for pc in
              (pushed_argument(site, 2) for site in forward)), "wrong forwarded copy stride")
    unknown = variable - {0x2fdfb}
    # 四个槽位过渡调用均按 320 / 4 / 16 计算横向块数，第二参行宽为 320。
    check(all(raw[p-39:p-4] == bytes.fromhex(
              "6a016a036a046a106a1068c8000000684001000068400100006800000a006840010000") for p in forward) and
          raw[0x2fc95:0x2fca4] == bytes.fromhex("8b45248b5524c1fa1ff77d348945f4") and
          raw[0x2fcd1:0x2fce1] == bytes.fromhex("8b45f48b55f4c1fa1ff77d2c85d27406") and
          raw[0x2fdac:0x2fdb2] == bytes.fromhex("837d18007509"), "different transition block geometry")
    # 余下 25 处在两个未找到直接调用或 LE 代码指针的函数中。
    owners = {entry for entry, _, spans in database["functions"]
              if any(a <= p < b for a, b in spans for p in unknown)}
    check(len(unknown) == 25 and owners == {0x2f410, 0x2f6d0} and not any(parents[p] for p in owners) and
          not any(target == 1 and off + report.BASE in owners for _, target, off in audit.fix.values()),
          "unexpected references to variable copy callers")
    image = audit.image
    # 物品和法术列表的动作帧来自上一次绘制时的 25 Hz 计数。检查有符号余数的来源。
    frame_refs = {p for p, (_, obj, off) in audit.fix.items() if obj == 2 and off in (0x3fc0, 0x4390)}
    check(direct_calls(0x304e0) == {0x2930e, 0x31028} and direct_calls(0x307b0) == {0x30588} and
          image[0x2930c:0x2930e] == image[0x31026:0x31028] == b"\x6a\x19" and
          image[0x30584:0x30588] == bytes.fromhex("8b451450") and
          image[0x3079b:0x307a1] == bytes.fromhex("ff05649d0600") and
          frame_refs == {0x17128, 0x171ed, 0x171f3, 0x1750c, 0x27918, 0x27928, 0x2792e, 0x27aaa, 0x27ab0, 0x27bf9}
          and not any(image[0x63fc0:0x63fc4] + image[0x64390:0x64394] + image[0x69d64:0x69d68]) and
          image[0x17506:0x17510] == bytes.fromhex("a1649d0600a3c03f0600") and
          image[0x27bf3:0x27bfd] == bytes.fromhex("a1649d0600a390430600") and
          image[0x171e7:0x1720c] == bytes.fromhex(
              "bb10000000a1c03f06008b15c03f0600c1fa1ff7fb89d0c1fa1fc1e2021bc2c1f8028945ec") and
          image[0x27aa4:0x27ac9] == bytes.fromhex(
              "bb10000000a1904306008b1590430600c1fa1ff7fb89d0c1fa1fc1e2021bc2c1f8028945e8") and
          image[0x17247:0x1724d] == bytes.fromhex("837dec007d07") and
          image[0x27b04:0x27b0a] == bytes.fromhex("837de8007d07"), "different FDPS animation clock")
    # 加载场上单位时临时占用 0x60140，两个加载入口均在释放后清零。
    scratch = {p for p, (_, obj, off) in audit.fix.items() if obj == 2 and off == 0x140}
    check(not any(image[0x60140:0x60144]) and
          scratch == {0x22c41, 0x22c4a, 0x22c69, 0x22d0c, 0x22dea, 0x22df8, 0x23311, 0x2389a, 0x2391c, 0x2392a} and
          image[0x22c3f:0x22c48] == bytes.fromhex("833d4001060000740e") and
          all(image[p:p+10] == bytes.fromhex("c7054001060000000000") for p in (0x22df6, 0x23928)) and
          all(p in parents[0x3d478] and raw[p:p+5] == b"\xe8" + (0x3d478 - p - 5).to_bytes(4, "little")
              for p in (0x22dee, 0x23920)), "different actor loading scratch buffer")
    # sub_30F40 只为片头和结尾构造带 .exe 后缀的路径。spawnve 另有无后缀和 .bat 两支。
    check(direct_calls(0x30f40) == {0x1c263, 0x2a563} and direct_calls(0x435a2) == {0x30fea} and
          image[0x61ed4:0x61ede] == b"%s\\fd.exe\0" and image[0x636c7:0x636cc] == b".bat\0" and
          image[0x30f86:0x30f96] == bytes.fromhex("b8e843060050b8d41e0600508d45c450") and
          image[0x30fd6:0x30fef] == bytes.fromhex("6a008d45ec508d45d8508d45c4508d45c4506a00e8b3250100"),
          "different video executable path")
    # CD 开关的连续两次读取之间没有调用或写回。关闭时 0x30efe 只会发布 -1。
    check(image[0x30e7a:0x30ea5] == bytes.fromhex(
              "803d0800060000745b8b451401c08b551801c231c08a442aa089459c8b459c894598803d08000600007507") and
          image[0x30ede:0x30f13] == bytes.fromhex(
              "c74594ffffffff8b4594894590803d08000600007507c74590ffffffff8b4590a3549d0600833d549d0600ff7507e896b50000eb18"),
          "different CD track selection")
    return dict(sequence=fdps_sequence_calls(audit, hits), blit=fdps_blit_calls(raw, direct_calls, pushed_argument),
                text=fdps_text_conditions(audit, direct_calls, pushed_argument),
                saf=fdps_saf_modes(raw, database, instructions, direct_calls, pushed_argument),
                field=fdps_field_conditions(audit, direct_calls, pushed_argument),
                string_scan_calls=sorted(scans), movie_calls=sorted(parents[0x30f40]), cd_disabled_track=-1,
                transition_columns=320 // 4 // 16, variable_copy_owners=sorted(owners), scratch_refs=sorted(scratch),
                list_frame_refs=sorted(frame_refs), first_signed_tick_seconds=(1 << 31) / 25,
                route_modes={hex(pc): mode for pc, mode in route_modes.items()},
                zero_text_fill_calls=len(callers), outline_flag_fixups=sorted(refs), stack_outputs=sorted(outputs),
                cancel_flag_fixups=sorted(cancel), positive_copy_strides=len(copies - variable),
                forwarded_copy_callers=len(forward), unresolved_copy_sites=sorted(unknown),
                reached_unresolved_copy_sites=sorted(unknown & hits))


def measure(game, home, args, output):
    audit = report.Audit(game, home, args.binary)
    guest, merged = baseline(audit, args, output)
    database = read(args.ida / f"{game}-code.json") if args.ida else None
    static = dict(database["ins"]) if database else {}
    summary = dict(extra={})
    groups, cases = {}, {}
    plans = recover.extensions(game)
    for name, plan in plans.items():
        found = [(file.parent, read(file)) for file in MEDIA.glob(f"{game}-{name}-????????????????/report.json")]
        valid = [(folder, rec) for folder, rec in found if rec.get("complete")]
        check(len(valid) == 1, f"expected one complete record: {game} {name}")
        folder, rec = valid[0]
        pcs, row = audit.guest(folder)
        check(not report.waiting_for_disc(folder, rec), f"{name} stopped at disc prompt")
        groups[name] = pcs
        cases[name] = (folder, rec)
        summary["extra"][name] = dict(**row, reference=folder.name, selected=False)
        switches = [k for k in RUNTIME_SWITCHES if plan.get(k)]
        if switches:
            summary["extra"][name]["runtime_switches"] = switches
    ordinary = without_diagnostics(groups, plans)
    summary["without_diagnostics"] = dict(guest=audit.summary(guest | ordinary, static),
                                          merged=audit.summary(merged | ordinary, static))
    if args.since:
        previous = read(args.since / "summary.json")[game]["extra"]
        known = verified_prior(previous, summary["extra"], groups)
        guest |= known
        merged |= known
        # 比较地址和指令长度，避免不同来源、漏掉局部探针或人工删去用例造成虚增。
        for kind, pcs in (("guest", guest), ("merged", merged)):
            expected = "va\tsize\n" + "".join(f"0x{pc:x}\t{audit.lengths[pc]}\n" for pc in sorted(pcs))
            check((args.since / f"{game}-{kind}.tsv").read_text("ascii") == expected,
                  f"cannot reproduce {game} previous {kind} coverage")
        for key in previous:
            summary["extra"][key]["previous"] = True
        print(game, len(previous), "previous routes independently verified", flush=True)
    summary.update(guest_before=audit.summary(guest, static), before=audit.summary(merged, static))
    gains = selection(merged, groups, audit.size)
    for name, added in gains.items():
        before = audit.summary(merged, {})["code_bytes"]
        merged |= added
        delta = audit.summary(merged, {})["code_bytes"] - before
        summary["extra"][name].update(selected=True, new_pcs=len(added), new_bytes=delta)
        print(game, name, "+", len(added), "PC", delta, "bytes", flush=True)
    for pcs in groups.values():
        guest |= pcs
    summary.update(merged=audit.summary(merged, static), guest=audit.summary(guest, static))
    for kind, pcs in (("guest", guest), ("merged", merged)):
        (output / f"{game}-{kind}.tsv").write_text(
            "va\tsize\n" + "".join(f"0x{pc:x}\t{audit.lengths[pc]}\n" for pc in sorted(pcs)), encoding="ascii")
    if database:
        gaps = function_gaps(database["functions"], static, guest, merged)
        if "incoming" in database:
            summary["before_runtime_paths"], summary["no_static_path"] = write_entries(
                database, game, output, static, merged, audit.fix)
            if game == "fdps":
                summary["call_conditions"] = fdps_call_conditions(audit, database, static, merged)
            else:
                summary["call_conditions"] = fd2_call_conditions(audit, database)
            summary["call_conditions"]["ai_scores"] = ai_magic_scores(audit, database)
            summary["call_conditions"]["attack_markers"] = attack_markers(audit)
            summary["call_conditions"]["tile_runs"] = tile_runs(audit)
        (output / f"{game}-functions.tsv").write_text(
            "entry\tname\tinstructions\tguest_missing\tmerged_missing\n"
            + "".join(f"0x{pc:x}\t{name}\t{n}\t{missing}\t{net}\n" for pc, name, n, missing, net in gaps),
            encoding="utf8")
    for kind in ("guest", "merged"):
        ordinary_row = summary["without_diagnostics"][kind]
        print(game, kind, "without diagnostics", ordinary_row["instructions"], "PC",
              ordinary_row["code_bytes"], "/", audit.size, "bytes", ordinary_row["object_percent"], "%", flush=True)
        row = summary[kind]
        print(game, kind, row["instructions"], "PC", row["code_bytes"], "/", audit.size,
              "bytes", row["object_percent"], "%", flush=True)
    return summary, {name: cases[name] for name in gains}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--legacy", type=Path, action="append", required=True, help="media local coverage runs")
    parser.add_argument("--archive", type=Path, action="append", help="additional archived local coverage runs")
    parser.add_argument("--fdps", type=Path, default=Path(os.getenv("FDPS_INSTALL", "/mnt/d/DOS/FDPS")))
    parser.add_argument("--ida", type=Path)
    parser.add_argument("--binary", type=Path, default=WORK / "sources/dosbox-0.74-3/src/dosbox")
    parser.add_argument("--bin", type=Path, help="compare selected cases with the SDL tests in this directory")
    parser.add_argument("--since", type=Path, help="recheck and include a previous gains run in the baseline")
    parser.add_argument("--case", action="append", help="limit SDL comparisons to these selected additions")
    args = parser.parse_args()
    homes = {"fd2": (ROOT / "original_game").resolve(strict=True), "fdps": args.fdps.resolve(strict=True)}
    check(WORK.resolve() == WORK and not any(WORK.is_relative_to(p) for p in homes.values()), "unsafe work path")
    output = Path(tempfile.mkdtemp(dir=WORK, prefix="gains-"))
    print(output, flush=True)
    summary, selected = {}, {}
    receipt = output / "summary.json"
    for game, home in homes.items():
        summary[game], selected[game] = measure(game, home, args, output)
        receipt.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf8")
    if args.case:
        check(args.bin and set(args.case) <= set().union(*selected.values()), "unknown or redundant SDL case")
    if args.bin:
        from guest_coverage.compare_extra import compare
        for game, cases in selected.items():
            for name, (folder, rec) in cases.items():
                if args.case and name not in args.case:
                    continue
                counts = {pc: n for pc, _, n in iter_unpack("<IBI", zlib.decompress((folder / "pc.z").read_bytes()))}
                result = compare(args.bin.resolve(strict=True), homes[game], output, folder, rec, counts)
                summary[game]["extra"][name]["comparison"] = result
                print(game, name, "PASS", result, flush=True)
                receipt.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf8")


if __name__ == "__main__":
    main()
