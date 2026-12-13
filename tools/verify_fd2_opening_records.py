"""用当前 FD2 原版的 112a5、10c50 指令验证首战开场、第 1 关入场及增援写入。

仅复用 F1 的有界 Unicorn 调用器。Watcom 栈检查、内存函数、地图标记和
图形缓存为替身。输入镜像按本次原版重新验证，不沿用 F1 的历史资源身份。
"""
import argparse
import json
from pathlib import Path
import struct

from fd2_opening_evidence import (ORIGINAL, ROSTER_UNWRITTEN, TEMPLATE_UNWRITTEN,
                                  sha, verify_run)
from fd2_opening_oracle import build_pages, geometry
from ida.verify_f1_boundaries import machine
from run_original_comparison import archive_entry
from run_original_end_turn import round_assets, UNITS, STRIDE
from fd2_original_cpu import checked_image


def run_template(cpu, put, run, meta, places, metadata, placement, index, seed):
    # 每次把当前模板和落点放在索引 0，只测该条记录的构造。
    template = metadata[0x83 + 26*index:0x83 + 26*(index+1)]
    cpu.mem_write(meta, bytes(0x83) + template)
    cpu.mem_write(places, struct.pack("<H", 1) + placement[2+6*index:8+6*index])
    put(0x53beb, 0)
    cpu.mem_write(0x53afa, b"\x01")
    trial = run(0x10c50, [0, 0], preload=seed)
    if tuple(trial["record"][:2]) != struct.unpack_from("<HH", placement, 2+6*index):
        raise AssertionError(f"template {index} spawned at wrong position")
    return trial


def verify_records(image_path, reference, candidate, game):
    image, _ = checked_image(ORIGINAL / "FD2.EXE", image_path)
    pages = build_pages(ORIGINAL, round_assets(ORIGINAL))
    expected = geometry(ORIGINAL)
    native = verify_run(reference, pages, expected, "original", None)[2]
    sdl = verify_run(candidate, pages, expected, "sdl", game)[2]
    field = (ORIGINAL / "FDFIELD.DAT").read_bytes()
    metadata, placement = archive_entry(field, 1), archive_entry(field, 2)
    if native[:937] != metadata or sdl[:937] != metadata:
        raise AssertionError("stage 0 metadata differs from the original resource")
    cpu, put, run, (_, roster, meta, places) = machine(image)
    records, sprite_ids = [], []
    for raw, actor in enumerate(expected["actors"]):
        if actor["unit_id"] not in sprite_ids:
            sprite_ids.append(actor["unit_id"])
        player = raw < 4
        omitted = ROSTER_UNWRITTEN if player else TEMPLATE_UNWRITTEN
        results = []
        for seed in (0xa5, 0x5a):
            if player:
                put(0x53bfb, 0)
                trial = run(0x112a5, [actor["unit_id"]], target=roster, preload=seed)
            else:
                index = raw - 4
                template = metadata[0x83 + 26*index:0x83 + 26*(index+1)]
                if template[5] == 0xff:
                    raise AssertionError("unexpected unarmed stage 0 template")
                trial = run_template(cpu, put, run, meta, places, metadata, placement, index, seed)
            if (trial["u_target"] is not None or set(range(80)) - set(trial["writes"]) != omitted or
                    any(trial["record"][i] != seed for i in omitted)):
                raise AssertionError(f"unexpected constructor write set for actor {raw}")
            results.append(trial["record"])
        written = set(range(80)) - omitted
        if any(results[0][i] != results[1][i] for i in written):
            raise AssertionError(f"constructor output depends on preload for actor {raw}")
        # 首战四名玩家由名册复制。8 个敌人按开场脚本移动，9 号隐藏。
        # 11019 的图像缓存由调用器替代，实际 cache class 另按首见 ID 核对。
        for label, plain in (("original", native), ("sdl", sdl)):
            start = (0x8a3 if player else 0x12a3) + raw*80
            if any(plain[start+i] != results[0][i] for i in written if player or i >= 6):
                raise AssertionError(f"{label} differs from original constructor at actor {raw}")
            if label == "sdl" and any(plain[start+i] for i in omitted):
                raise AssertionError(f"nonzero unused fresh field at actor {raw}")
            active = 0x12a3 + raw*80
            header = bytes([*actor["position"], sprite_ids.index(actor["unit_id"]), 0, 0, int(actor["hidden"])])
            if plain[active:active+6] != header:
                raise AssertionError(f"{label} first-turn header mismatch at actor {raw}")
        records.append(dict(actor=raw, unit_id=actor["unit_id"], address="0x112a5" if player else "0x10c50",
                            written=len(written), untouched=sorted(omitted), stubs=trial["stubs"]))
    return dict(cases=len(records)*2, seeds=[0xa5, 0x5a], records=records, image_sha256=sha(image_path),
                original_sha256=sha(ORIGINAL / "FD2.EXE"), field_sha256=sha(ORIGINAL / "FDFIELD.DAT"),
                candidate_sha256=sha(game), original_save_sha256=sha(reference / "natural-stage0-measured.SAV"),
                candidate_save_sha256=sha(candidate / "natural-stage0-measured.SAV"))


def checked_templates(image, metadata, placement, indices):
    """原指令对每个模板各执行两次，独立确定写集和稳定输出。"""
    cpu, put, run, (_, _, meta, places) = machine(image)
    results = []
    for index in indices:
        omitted = TEMPLATE_UNWRITTEN | ({13} if metadata[0x83+26*index+5] == 255 else set())
        trials = [run_template(cpu, put, run, meta, places, metadata, placement, index, seed)
                  for seed in (0xa5, 0x5a)]
        for trial, seed in zip(trials, (0xa5, 0x5a)):
            if (trial["u_target"] is not None or set(range(STRIDE))-set(trial["writes"]) != omitted or
                    any(trial["record"][i] != seed for i in omitted)):
                raise AssertionError(f"wrong constructor coverage at template {index}")
        if any(trials[0]["record"][i] != trials[1]["record"][i] for i in set(range(STRIDE))-omitted):
            raise AssertionError(f"unstable constructor at template {index}")
        results.append((trials[0], omitted))
    return results


def stage1_templates(image, native, sdl, arrivals):
    """独立重放构造。落点与缓存不使用模拟调用器返回的副本。"""
    field = (ORIGINAL/"FDFIELD.DAT").read_bytes()
    metadata, placement = archive_entry(field, 4), archive_entry(field, 5)
    numbers, first, count = ((3,), 21, 6) if arrivals else ((1, 2), 5, 16)
    groups = [index for group in numbers for index in range(40) if metadata[0x83+26*index+21] == group]
    if len(groups) != count:
        raise AssertionError("unexpected stage 1 actors")
    records, untouched = [], set()
    trials = checked_templates(image, metadata, placement, groups)
    for raw, index in enumerate(groups, first):
        start = UNITS+STRIDE*raw
        trial, omitted = trials[raw-first]
        untouched.update(start+i for i in omitted)
        if any(sdl[start+i] for i in omitted):
            raise AssertionError(f"nonzero unused fresh field at actor {raw}")
        for i in set(range(5, STRIDE))-omitted:
            if not trial["record"][i] == native[start+i] == sdl[start+i]:
                raise AssertionError(f"unexpected template output at actor {raw}+{i:#x}")
        records.append(dict(raw=raw, index=index, unit=native[start+7], untouched=sorted(omitted),
                            stubs=trial["stubs"]))
    return records, untouched


def stage0_arrivals(metadata, turn):
    """按剧情实际追加顺序核模板。第 3 回合结束先组 3 后组 7。"""
    if turn == 4:
        first, groups, expected = 12, (3, 7), [9, 8]
    elif turn == 5:
        first, groups, expected = 14, (4,), [10, 11, 12, 13]
    elif turn == 6:
        first, groups, expected = 18, (5,), [14, 15, 16, 17, 18]
    elif turn == 7:
        first, groups, expected = 23, (6,), [19, 20, 21, 22]
    else:
        raise ValueError("no verified stage 0 arrivals for this turn")
    indices = [i for group in groups for i in range(metadata[2]) if metadata[131+26*i+21] == group]
    if indices != expected:
        raise AssertionError("unexpected stage 0 reinforcement templates")
    return first, indices


def arrival_changes(turn, raw, constructed, saved, omitted):
    """坐标和缓存另核。仅登记实跑中已观察到的退场组合，保留双端原始差异。"""
    changed = [i for i in range(3, STRIDE) if i not in omitted and constructed[i] != saved[i]]
    if not changed:
        return None
    if (turn == 7 and raw == 23 and changed == [5, 64] and
            constructed[5:9] == bytes((0, 1, 68, 68)) and constructed[64:66] == bytes((36, 0)) and
            saved[5] == 1 and saved[64:66] == bytes(2)):
        return dict(raw=raw, flags=[0, 1], hp=[36, 0])
    raise AssertionError(f"unexpected constructor changes at actor {raw}: {changed}")


def verify_stage0_records(args):
    """沿原版存档链核对每回合的新增单位。剧情移动后的坐标另由实跑检查。"""
    from fd2_reinforcement_evidence import resources
    from fd2_save_checks import decode_save
    from fd2_settlement_evidence import differences
    from run_original_load import active_load_cache_classes
    from verify_fd2_reinforcements import verify, walk_source

    image, fixups = checked_image(ORIGINAL/"FD2.EXE", args.image)
    assets = round_assets(ORIGINAL)
    data = resources(ORIGINAL, assets)
    chain = args.resume_from or [args.after_walk]
    turn = 3+len(chain)
    field = (ORIGINAL/"FDFIELD.DAT").read_bytes()
    metadata, placement = archive_entry(field, 1), archive_entry(field, 2)
    first, indices = stage0_arrivals(metadata, turn)
    count = first+len(indices)
    source, receipt = walk_source(chain[0], args.first_end/"measured.SAV", data, assets)
    for step, folder in enumerate(chain[1:], 4):
        previous, _ = verify(folder, "original", None, source, data, assets)
        if (previous["result"] != f"saved_turn_{step}" or ("walk_frames" in previous) != (step == 4)
                or len(previous["turns"]) != 1):
            raise AssertionError(f"missing single-turn original recording before turn {step}")
        source, receipt = folder/f"turn-{step:03d}.SAV", previous["turns"][0]
    saves, digests = [], []
    for kind, folder, game in (("original", args.reference, None), ("sdl", args.candidate, args.game)):
        report, _ = verify(folder, kind, game, source, data, assets)
        if (report["result"] != f"saved_turn_{turn}" or ("walk_frames" in report) != (turn == 4)
                or len(report["turns"]) != 1 or report["turns"][0]["source_sha256"] != receipt["save_sha256"]):
            raise AssertionError(f"expected a single verified turn ending in turn {turn} Save")
        path = folder/f"turn-{turn:03d}.SAV"
        plain = decode_save(path)
        if tuple(plain[UNITS+2:UNITS+count*STRIDE:STRIDE]) != active_load_cache_classes(plain):
            raise AssertionError("wrong sprite order after arrival")
        saves.append(plain)
        digests.append(sha(path))
    untouched, changes = set(), []
    for raw, (trial, omitted) in enumerate(checked_templates(image, metadata, placement, indices), first):
        at = UNITS+raw*STRIDE
        untouched.update(at+i for i in omitted)
        for side, plain in enumerate(saves):
            if side and any(plain[at+i] for i in omitted):
                raise AssertionError(f"nonzero unused fresh field at actor {raw}")
            change = arrival_changes(turn, raw, trial["record"], plain[at:at+STRIDE], omitted)
            if change:
                changes.append(dict(kind=("original", "sdl")[side], **change))
    delta = differences(*saves)
    offsets = {int(row[0], 16) for row in delta}
    checksum = set(range(len(saves[0])-4, len(saves[0])))
    return dict(stage=0, turn=turn, cases=2*len(indices), indices=indices, seeds=[0xa5, 0x5a], fixups=fixups,
                saves=digests, after_construction=changes,
                field_sha256=sha(ORIGINAL/"FDFIELD.DAT"),
                image_sha256=sha(args.image), original_sha256=sha(ORIGINAL/"FD2.EXE"),
                source_sha256=receipt["save_sha256"], candidate_sha256=sha(args.game),
                differences=delta, changed_unwritten=len(offsets & untouched), changed_checksum=len(offsets & checksum),
                unresolved=[r for r in delta if int(r[0], 16) not in untouched | checksum])


def verify_entry_records(args):
    """第 1 关只重放新建单位。第 4 回合另列首次行动后存档的其他差异。"""
    from fd2_settlement_evidence import Settlement, differences, prepare_reload, verify_entry
    from fd2_save_checks import decode_save
    from fd2_reinforcement_evidence import village_resources
    from run_original_load import active_load_cache_classes
    from verify_fd2_reinforcements import verify as verify_turns

    image, fixups = checked_image(ORIGINAL/"FD2.EXE", args.image)
    oracle = Settlement(args.source.resolve(strict=True), opening=args.opening,
                        first_end=args.first_end, segments=args.resume_from)
    _, receipt, prepared = prepare_reload(args.hotel, oracle)
    if args.stage1_entry:
        verify_entry(args.stage1_entry, "original", None, receipt, prepared)
        source = args.stage1_entry/"stage1-entry-measured.SAV"
        data = village_resources(ORIGINAL, oracle.assets, decode_save(source))
    saves, reports, digests = [], [], []
    for kind, folder, game in (("original", args.reference, None), ("sdl", args.candidate, args.game)):
        if args.stage1_entry:
            report, _ = verify_turns(folder, kind, game, source, data, oracle.assets)
            if report["result"] != "saved_turn_4":
                raise AssertionError("missing first save after reinforcements")
            saved, count = folder/"turn-004.SAV", 27
        else:
            report, _ = verify_entry(folder, kind, game, receipt, prepared)
            saved, count = folder/"stage1-entry-measured.SAV", 21
        reports.append(report)
        plain = decode_save(saved)
        if tuple(plain[UNITS+2:UNITS+count*STRIDE:STRIDE]) != active_load_cache_classes(plain):
            raise AssertionError("wrong sprite cache order")
        saves.append(plain)
        digests.append(sha(saved))
    native, sdl = saves
    records, untouched = stage1_templates(image, native, sdl, bool(args.stage1_entry))
    delta = differences(native, sdl)
    offsets = {int(row[0], 16) for row in delta}
    checksum = set(range(len(native)-4, len(native)))
    result = dict(stage=1, cases=len(records)*2, seeds=[0xa5, 0x5a], records=records, fixups=fixups,
                  image_sha256=sha(args.image), original_sha256=sha(ORIGINAL/"FD2.EXE"),
                  field_sha256=sha(ORIGINAL/"FDFIELD.DAT"), candidate_sha256=sha(args.game), saves=digests,
                  differences=delta, changed_unwritten=len(offsets & untouched), changed_checksum=len(offsets & checksum))
    if args.stage1_entry:
        if reports[0]["turns"][-1]["source_sha256"] != reports[1]["turns"][-1]["source_sha256"]:
            raise AssertionError("different turn 3 sources")
        result.update(group=3, source_sha256=reports[0]["turns"][-1]["source_sha256"],
                      unresolved=[r for r in delta if int(r[0], 16) not in untouched | checksum])
    else:
        if reports[0]["manual_sha256"] != reports[1]["manual_sha256"]:
            raise AssertionError("different deployment sources")
        before = decode_save(args.reference/"manual-slot-3.SAV")
        tail = set(range(1171, 0x8a3))
        if sdl[1171:0x8a3] != before[1171:0x8a3] or offsets-untouched-tail-checksum:
            raise AssertionError("changed metadata tail or other save differences")
        result.update(original_metadata_tail_unresolved=[r for r in delta if int(r[0], 16) in tail],
                      sdl_preserved_metadata_tail=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "reference", "candidate", "game"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--source", type=Path, help="第 1 关入场检查所用的首胜前原版档")
    parser.add_argument("--opening", type=Path, help="第 1 关入场来自本次空档开局时的原版实跑目录")
    parser.add_argument("--hotel", type=Path, help="本轮原版酒店档目录")
    parser.add_argument("--stage1-entry", type=Path, help="从已核验的原版入场档对照第 4 回合援军")
    parser.add_argument("--first-end", type=Path)
    chain = parser.add_mutually_exclusive_group()
    chain.add_argument("--after-walk", type=Path)
    chain.add_argument("--resume-from", action="append", type=Path, help="按实跑顺序列出原版前段目录，每段一个回合")
    args = parser.parse_args()
    if bool(args.hotel) != bool(args.source) or args.stage1_entry and not args.hotel:
        parser.error("supply both --source and --hotel to check stage 1")
    if bool(args.first_end) != bool(args.after_walk or args.resume_from):
        parser.error("supply --first-end with --after-walk or --resume-from")
    if args.opening and not (args.hotel and args.resume_from) or args.hotel and args.first_end and not args.opening:
        parser.error("natural settlement requires --opening, --resume-from and --hotel")
    if args.hotel:
        result = verify_entry_records(args)
    elif args.first_end:
        result = verify_stage0_records(args)
    else:
        result = verify_records(args.image, args.reference, args.candidate, args.game)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
