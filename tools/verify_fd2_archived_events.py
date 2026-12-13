"""只读核对已归档的 FD2 原版事件和历史 SDL 实窗回执，不复跑游戏。

分别报告输入、回调后的实际存档、逐帧画面和覆盖缺口。候选摘要来自当次
实窗回执。缺帧、同名覆盖和整帧像素差异不豁免，旧候选不能替当前版本签核。
"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import hashlib
from io import BytesIO
import json
from pathlib import Path
import re
import sys
from zipfile import BadZipFile, ZipFile

from PIL import Image, ImageChops

from audit_fd2_checkpoints import ROOT, inventory, load_definitions, load_json, sha
from fd2_opening_evidence import logical_frame
from fd2_original_cpu import checked_image
from fd2_save_checks import decode_save
from run_original_comparison import archive_entry
from run_original_end_turn import META, STRIDE, UNITS
from verify_fd2_opening_records import checked_templates


def inputs(directory, report, *, title_key="UP", combinations=None, probe=False):
    if probe:
        # 道具旧包各自只声明单端采集完成。双端结果由外层独立核对。
        if not (report["probe_cases_passed"] and report["status"] == "passed" and report["cleanup_passed"]
                and report["original_unchanged"] and report["fixture_unchanged"]):
            raise ValueError("incomplete endpoint")
    elif not report["sources_unchanged"] or report["ok"] is not True:
        raise ValueError("unverified sources or outcome")
    return input_receipts(directory, report, report["app_sha256"], "comparison.json" if probe else "report.json",
                          title_key=title_key, combinations=combinations)


def input_receipts(directory, report, app, filename, *, title_key="UP", combinations=None):
    """只核实后台消息与所属进程。各归档版本由调用方另核源文件、采集及配对结果。"""
    process, = report["processes"]
    pid = process["pid"]
    if (not process["cleaned"] or process["forced_cleanup"] or process["exit_code"] != 0 or
            process["input_backend"] != "PostMessageW HWND"):
        raise ValueError("unverified process or cleanup")
    if report["kind"] == "sdl" and ("--no-config" not in process["command"] or process["settings_identity"] != "none"):
        raise ValueError("unconfirmed SDL defaults")
    commands = [v for v in report["inputs"] if "key" in v]
    trace, receipts = ([json.loads(line) for line in (directory/name).read_text(encoding="utf-8-sig").splitlines()]
                       for name in ("input-trace.jsonl", "input-delivery.jsonl"))
    if not commands or len(commands) != len(trace) or len(commands) != len(receipts):
        raise ValueError("incomplete input log")
    hwnd = commands[0]["delivery"]["hwnd"]
    for sent, recorded, receipt in zip(commands, trace, receipts):
        d = sent["delivery"]
        chord = (combinations or {}).get(sent["key"])
        if chord and (d["kind"], d["keys"], d["modifier_vk"], d["function_vk"], d["bios_scan_expected"]) != chord:
            raise ValueError("different modifier, key or BIOS scan")
        count = 2 if chord else 1
        if (any(sent[key] != recorded[key] or sent[key] != receipt[key] for key in ("key", "pid", "time")) or
                d != receipt["delivery"] or not receipt["accepted"] or not receipt["transport_ok"] or
                sent["pid"] != pid or d["pid"] != pid or d["hwnd"] != hwnd or
                d["backend"] != "PostMessageW HWND" or not d["foreground_guard_ok"] or
                not d["noactivate_verified"] or not d["key_down_sent"] or not d["key_up_sent"] or
                (d["sent"], d["release"]) != (count, count)):
            raise ValueError("unconfirmed background input")
    if any(v["pid"] != pid for v in report["checkpoints"]):
        raise ValueError("checkpoint from another process")
    keys = [v["key"] for v in commands]
    # 片头快进次数按端记录，标题选择和后续每个操作必须相同。
    start = keys.index(title_key)
    if any(key != "ESC" for key in keys[:start]) or keys[start:start+2] != [title_key, "ENTER"]:
        raise ValueError("unexpected title route")
    return dict(pid=pid, hwnd=hwnd, skip_count=start, keys=keys[start:], app=app,
                report=sha(directory/filename),
                trace=sha(directory/"input-trace.jsonl"),
                receipts=sha(directory/"input-delivery.jsonl"))


def checkpoints(report):
    response = []
    for item in report["checkpoints"]:
        if "-wgc-retry-" in item["name"]:
            continue
        kind = item.get("kind")
        if kind is None:
            if (item["name"] != "end-proven-empty" or item["checked_pixels"] != 576 or
                    item["max_channel_delta"] > 3 or item["cancellation_notice_observed"]):
                raise ValueError("unverified empty cell")
            kind = "end-proven-empty"
        response.append((item["name"], kind, item.get("signature")))
    return response


def compare_frame(raw, normalized):
    frame, size = logical_frame(raw)
    with Image.open(normalized) as saved:
        if saved.size != frame.size or saved.convert("RGB").tobytes() != frame.tobytes():
            raise ValueError("normalized PNG differs from WGC source")
    if frame.getbbox() is None or all(lo == hi for lo, hi in frame.getextrema()):
        raise ValueError("empty WGC frame")
    return frame, size


def pixel_diff(left, right):
    if left.size != right.size:
        raise ValueError("different frame size")
    diff = ImageChops.difference(left, right)
    channels = diff.split()
    worst = ImageChops.lighter(ImageChops.lighter(channels[0], channels[1]), channels[2])
    hist = worst.histogram()
    return dict(pixels=sum(hist[1:]), above_three=sum(hist[4:]), maximum=worst.getextrema()[1], box=worst.getbbox())


def frame_checks(directory, sdl, points):
    # 旧脚本以检查点名称保存文件。同一名称重用时，只能取到末次的图。
    frames, missing = [], []
    remaining = Counter(name for name, _, _ in points)
    with ZipFile(directory/"wgc-original.zip") as archive:
        members = Counter(archive.namelist())
        for index, (name, kind, _) in enumerate(points):
            if not re.fullmatch(r"[0-9A-Za-z._-]+", name):
                raise ValueError("invalid checkpoint filename")
            remaining[name] -= 1
            if remaining[name]:
                missing.append([index, name, "overwritten"])
                continue
            bmp, png = name+".bmp", name+".png"
            if members[bmp] != 1 or members[png] != 1 or not all((sdl/n).is_file() for n in (bmp, png)):
                missing.append([index, name, "missing or ambiguous WGC pair"])
                continue
            try:
                native = archive.read(bmp)
                stream = BytesIO(native)
                stream.name = bmp
                a, original_size = compare_frame(stream, BytesIO(archive.read(png)))
                b, sdl_size = compare_frame(sdl/bmp, sdl/png)
                frames.append(dict(index=index, name=name, kind=kind, original_size=original_size,
                                   sdl_size=sdl_size, original_sha256=hashlib.sha256(native).hexdigest(),
                                   sdl_sha256=sha(sdl/bmp), **pixel_diff(a, b)))
            except (AssertionError, ValueError, OSError) as error:
                missing.append([index, name, str(error)])
    return frames, missing


def group_indices(metadata, groups):
    # 读取当前战场保存的完整模板，按事件的追加组顺序保留同组原索引。
    return [index for group in groups for index in range(metadata[2])
            if metadata[0x83+26*index+21] == group]


def scheduled_groups(name, source, saved, groups):
    # 触发格的直接回调只排队。随后各回合执行的绑定另由 events-03 等回执核实。
    if name == "opcode69":
        if (source[META:META+3] != bytes((3, 46, 27)) or saved[META] != 4 or
                saved[9:12] != bytes((3, 70, 0)) or source[0x30b4:0x30b6] != bytes((0, 1)) or
                saved[0x30b4] != 1):
            raise ValueError("unverified action 69 to 70 schedule")
        return [3, 4, 5]
    if name == "chapter29-cell-75-schedule":
        if (source[META:META+3] != bytes((1, 76, 28)) or saved[META] != 5 or
                saved[3:12] != bytes((4, 74, 0, 5, 76, 2, 5, 79, 0)) or
                source[0x30b3:0x30b5] != bytes(2) or saved[0x30b3:0x30b5] != bytes((8, 4))):
            raise ValueError("unverified action 75 to 74/76 schedule")
        # 74 用事件字节 16 从 4 递增至 7。76 第四次进入再追加组 1。
        return [4, 5, 6, 7, 1]
    return groups


def active_metadata(metadata, source, held):
    # 旧夹具只将指定模板的 AI 从 0 设为 8。逐字节复原清单，拒绝其他修改。
    expected = bytearray(metadata)
    seen = set()
    for item in held:
        i = item["offset"]
        index, column = divmod(i-0x83, 26)
        if (i in seen or not 0 <= index < metadata[2] or column != 17 or
                metadata[i] != 0 or item["original"] != 0 or item["controlled"] != 8 or
                item["id"] != metadata[i-16] or item["group"] != metadata[i+4]):
            raise ValueError("unknown template edit")
        seen.add(i)
        expected[i] = 8
    if source[0x83:len(metadata)] != expected[0x83:]:
        raise ValueError("modified template metadata")
    return bytes(expected)


def explain_new_units(image, field, source, a, b, groups, held=()):
    stage = source[META+2]
    first, end = source[META+1], a[META+1]
    metadata, placement = (archive_entry(field, stage*3+i) for i in (1, 2))
    metadata = active_metadata(metadata, source, held)
    if held and any(v[0x83:len(metadata)] != metadata[0x83:] for v in (a, b)):
        raise ValueError("changed template after activation")
    indices = group_indices(metadata, groups)
    if not indices or len(indices) != end-first or end != b[META+1]:
        raise ValueError("ambiguous group selection")
    trials = checked_templates(image, metadata, placement, indices)
    holes, evidence = set(), []
    for raw, (index, (trial, omitted)) in enumerate(zip(indices, trials), first):
        base = UNITS+raw*STRIDE
        # 移动、AI 与后续行动可以改写位置和属性。要求身份及全部非跳过字段双端另行比较。
        if any(row[base+7] != trial["record"][7] for row in (a, b)):
            raise ValueError(f"wrong template identity for raw {raw}")
        if any(b[base+i] for i in omitted):
            raise ValueError(f"nonzero unwritten SDL field for raw {raw}")
        holes.update(base+i for i in omitted)
        evidence.append(dict(raw=raw, template=index, unit_id=a[base+7], omitted=sorted(omitted),
                             changed_after_construction=[i for i in range(STRIDE) if i not in omitted
                                                         and trial["record"][i] != a[base+i]]))
    return holes, evidence


def differences(a, b, holes):
    if len(a) != len(b):
        raise ValueError("different save size")
    # 不给旧单位、未用容量或元数据尾部套用新建单位的未写范围。
    return [[i, x, y, "checksum" if i >= len(a)-4 else "unwritten" if i in holes else "unresolved"]
            for i, (x, y) in enumerate(zip(a, b)) if x != y]


def resolve_groups(sources, plain):
    # 只从原档已到期的调度槽读取动态组号，不能用落盘单位数反推。
    turn = plain[META]
    due = {plain[i+1] for i in range(3, 51, 3) if plain[i] == turn and plain[i+2] in (0, 1)}
    values = {0: turn, 1: turn, 2: turn//2, 3: ((turn-14)*2) & 255,
              4: ((turn-14)*2+1) & 255, 5: plain[0x30a3+16]}
    groups = []
    for code, op, index in sources:
        if op == "append_group":
            # 动作 30 将后续动作 31 安排在之后两个回合。
            if code != 30 or 31 not in due:
                groups.append(index)
        elif code in due:
            if index not in values:
                raise ValueError(f"unverified dynamic group {index}")
            groups.append(values[index])
    return groups


def inherited_holes(previous, previous_sdl, a, b, holes):
    retained = set()
    for i in holes:
        raw, field = divmod(i-UNITS, STRIDE)
        base = UNITS+raw*STRIDE
        if (0 <= raw < min(v[META+1] for v in (previous, previous_sdl, a, b)) and
                field in range(0x28, 0x31) and
                len({v[base+7] for v in (previous, previous_sdl, a, b)}) == 1 and
                a[i] == previous[i] and b[i] == previous_sdl[i]):
            retained.add(i)
    return retained


def saved_files(directory, sdl, rec, candidate, groups, image, field, prior=None):
    source = decode_save(directory/"fixture.sav")
    previous_sdl, previous_holes = source, set()
    outputs = []
    if len(rec["saves"]) != len(candidate["active_saves"]):
        raise ValueError("missing active save")
    for original, observed in zip(rec["saves"], candidate["active_saves"]):
        name = original["file"]
        path = sdl/name
        if (Path(observed["snapshot"].replace("\\", "/")).name != name or sha(path) != observed["sha256"] or
                sha(directory/name) != original["sha256"]):
            raise ValueError("wrong output save: "+name)
        a, b = decode_save(directory/name), decode_save(path)
        stage = rec["stage"]
        if any(v[META+2] != stage or v[META] != original["turn"] for v in (a, b)):
            raise ValueError("mismatched stage or turn")
        holes, templates, note = set(), [], None
        if prior:
            last, = [v for v in prior["saves"] if v["file"] == name]
            if last["original"] != original["sha256"] or last["sdl"] != observed["sha256"]:
                raise ValueError("different previous result")
            if not last["unverified_template"]:
                previous_holes = {d[0] for d in last["differences"] if d[3] == "unwritten"}
                source, previous_sdl = a, b
                continue
        if a != b and a[META+1] > source[META+1] and image is not None:
            try:
                order = scheduled_groups(directory.name, source, a, resolve_groups(groups, source))
                held = (load_json(directory/"fixture.json")["held_new_waves"]
                        if directory.name in ("chapter29-cell-75-schedule", "chapter29-commander-72") else [])
                holes, templates = explain_new_units(image, field, source, a, b, order, held)
            except (AssertionError, ValueError) as error:
                note = str(error)
        carried = inherited_holes(source, previous_sdl, a, b, previous_holes)
        holes |= carried
        outputs.append(dict(file=name, turn=a[META], count=[a[META+1], b[META+1]],
                            original=original["sha256"], sdl=observed["sha256"], templates=templates,
                            carried=sorted(carried), unverified_template=note, differences=differences(a, b, holes)))
        previous_holes = {i for i in holes if a[i] != b[i]}
        source, previous_sdl = a, b
    return outputs


def legacy_input(directory, report):
    # 旧回执把程序身份和实际启动档分别写在程序表与 fixture.json 中。
    exe = report["processes"][0]["command"][0]
    digest = (report.get("binaries") or report["binary_identities"])[exe]
    meta = load_json(directory/"fixture.json")
    source = meta.get("run_fixture_sha256") or meta.get("fixture_sha256") or meta.get("encoded_sha")
    if not source or source != sha(directory/"fixture.sav"):
        raise ValueError("wrong legacy input")
    return dict(report, app_sha256=digest, fixture_sha256=source)


def legacy_frames(directory, sdl, points):
    # 归档 PNG 单独比。没有原始 BMP 的帧仍列在 missing，不能作为已核实的 WGC 帧。
    frames, missing, normalized = [], [], []
    remaining = Counter(point[0] for point in points)
    path = directory/"wgc-original.zip"
    with ExitStack() as stack:
        archive = stack.enter_context(ZipFile(path)) if path.is_file() else None
        members = Counter(archive.namelist()) if archive else {}
        for index, (name, kind, _) in enumerate(points):
            if not re.fullmatch(r"[0-9A-Za-z._-]+", name):
                raise ValueError("invalid checkpoint filename")
            remaining[name] -= 1
            if remaining[name]:
                missing.append([index, name, "overwritten"])
                continue
            bmp, png = name+".bmp", name+".png"
            try:
                b, sdl_size = compare_frame(sdl/bmp, sdl/png)
                row = dict(index=index, name=name, kind=kind, sdl_size=sdl_size, sdl_sha256=sha(sdl/bmp))
                if members.get("checkpoints/"+bmp) == 1:
                    raw = archive.read("checkpoints/"+bmp)
                    source = BytesIO(raw)
                    source.name = bmp
                    a, size = compare_frame(source, directory/png)
                    frames.append(dict(row, original_size=size, original_sha256=hashlib.sha256(raw).hexdigest(),
                                       **pixel_diff(a, b)))
                else:
                    with Image.open(directory/png) as saved:
                        a = saved.convert("RGB")
                    if a.size != (320, 200) or all(lo == hi for lo, hi in a.getextrema()):
                        raise ValueError("invalid archived PNG")
                    normalized.append(dict(row, png_sha256=sha(directory/png), **pixel_diff(a, b)))
                    missing.append([index, name, "no original checkpoint BMP"])
            except (AssertionError, ValueError, OSError) as exc:
                missing.append([index, name, str(exc)])
    return frames, missing, normalized


def legacy_case(report):
    # 第一轮 81/82 没有显式 wave。完整输入摘要仍为匹配条件。
    return (report.get("case"), report.get("wave"))


def verify(directory, sdl, rec, groups, image, field, legacy=False):
    a, b = (load_json(w/"report.json") for w in (directory, sdl))
    if legacy:
        a, b = legacy_input(directory, a), legacy_input(sdl, b)
        if a["fixture_sha256"] != rec["fixture_sha256"]:
            raise ValueError("wrong original fixture")
    if (a["kind"] != "original" or b["kind"] != "sdl" or legacy_case(a) != legacy_case(b) or
            b["fixture_sha256"] != rec["fixture_sha256"] or rec["issues"] or
            not re.fullmatch("[0-9a-f]{64}", b["app_sha256"]) or
            a["app_sha256"] != load_json(directory/"original-reference.json")["dosbox"]["sha256"]):
        raise ValueError("different media, case, fixture or role")
    left, right = inputs(directory, a), inputs(sdl, b)
    if left["keys"] != right["keys"]:
        raise ValueError("different gameplay inputs")
    if (a.get("resource_acknowledgements") != b.get("resource_acknowledgements") or
            a.get("dialogue_pages") != b.get("dialogue_pages")):
        raise ValueError("different story or reward order")
    points, observed = checkpoints(a), checkpoints(b)
    extra = []
    if legacy and directory.name == "opcode80" and observed[:-1] == points and observed[-1][0:2] == ("after-saved-browse", "browse"):
        extra.append(observed.pop())
    if not points or points != observed:
        raise ValueError("different checkpoint order or content")
    if not rec["saves"]:
        if (legacy and points[-1][0] in ("first-victory-dialogue", "stage-victory") and
                points[-1][1] == "resource_proven_opening_wait" and not a.get("active_saves") and not b.get("active_saves")):
            terminal = "victory_dialogue_only"
        elif a.get("save_disabled") and b.get("save_disabled") and points[-1][0].endswith("secondary-disabled"):
            terminal = "save_disabled"
        elif (a.get("unchanged_save_through_victory") and b.get("unchanged_save_through_victory") and
              points[-1][0] == "victory-fragment8"):
            terminal = "victory"
        else:
            raise ValueError("missing save or terminal receipt")
    else:
        terminal = "saved"
    saves = saved_files(directory, sdl, rec, b, groups, image, field) if rec["saves"] else []
    if not rec["saves"] and b.get("active_saves"):
        raise ValueError("unexpected active save")
    if legacy:
        frames, missing, normalized = legacy_frames(directory, sdl, points)
        story = [name for name, kind, _ in points if kind == "resource_proven_opening_wait"]
        missing.extend([len(points), item[0], "SDL only"] for item in extra)
    else:
        frames, missing = frame_checks(directory, sdl, points)
        normalized, story = [], a["dialogue_pages"]
    return dict(stage=rec["stage"], actions=rec["actions"], fixture_sha256=rec["fixture_sha256"],
                manifest_sha256=rec["manifest_sha256"], sdl_directory=str(sdl.resolve()), original=left, sdl=right,
                story=story, terminal=terminal, saves=saves, frames=frames, missing=missing,
                normalized_only=normalized, resource_acknowledgements=a.get("resource_acknowledgements", []))


def find_candidates(runs, selected, legacy=False):
    wanted = {(v["fixture_sha256"], v["case"]) for v in selected.values()}
    found = {}
    for root in sorted(runs.glob("fd2-*")):
        if not root.is_dir():
            continue
        for path in root.rglob("report.json"):
            if path.stat().st_size > 8000000:
                continue
            try:
                report = load_json(path)
            except (UnicodeError, ValueError):
                continue
            if not isinstance(report, dict) or report.get("kind") != "sdl" or not report.get("ok"):
                continue
            if legacy:
                if not (path.parent/"fixture.json").is_file() or not (path.parent/"fixture.sav").is_file():
                    continue
                key = (sha(path.parent/"fixture.sav"), legacy_case(report))
            elif not isinstance(report.get("case"), str):
                continue
            else:
                key = (report.get("fixture_sha256"), report["case"])
            if key in wanted:
                found.setdefault(key, []).append(path.parent)
    return found


def summarize(pairs):
    frames = [v for pair in pairs.values() for v in pair["frames"]]
    saves = [s for pair in pairs.values() for s in pair["saves"]]
    return dict(pairs=len(pairs), inputs=sum(len(v["sdl"]["keys"]) for v in pairs.values()),
                story_pages=sum(len(v["story"]) for v in pairs.values()),
                saves=len(saves), exact_saves=sum(not s["differences"] for s in saves),
                byte_differences=Counter(d[3] for s in saves for d in s["differences"]),
                constructors=sum(len(s["templates"]) for s in saves),
                frames=len(frames), exact_frames=sum(not v["pixels"] for v in frames),
                within_three=sum(not v["above_three"] for v in frames),
                missing_frames=sum(len(v["missing"]) for v in pairs.values()))


def combine(paths):
    """按报告摘要合并互斥批次。补查只替换同一对档中尚未确认的模板。"""
    pairs, sources = {}, {}
    for path in paths:
        report = load_json(path)
        digest = sha(path)
        if digest in sources or report["failures"] or not report["pairs"]:
            raise ValueError("empty, failed or repeated report")
        if "previous" not in report:
            if pairs.keys() & report["pairs"].keys():
                raise ValueError("duplicate case")
            pairs.update(report["pairs"])
            sources[digest] = dict(file=str(path), cases=list(report["pairs"]))
            continue
        prior = sources.get(report["previous"])
        if not prior:
            raise ValueError("missing previous report")
        for key, part in report["pairs"].items():
            if key not in prior["cases"] or part["stage"] != pairs[key]["stage"]:
                raise ValueError("unexpected save supplement")
            for item in part["saves"]:
                saved, = [v for v in pairs[key]["saves"] if v["file"] == item["file"]]
                if (not saved["unverified_template"] or any(item[k] != saved[k]
                        for k in ("original", "sdl", "count", "turn")) or
                        [d[:3] for d in item["differences"]] != [d[:3] for d in saved["differences"]]):
                    raise ValueError("changed or already classified save")
                saved.update(item)
        sources[digest] = dict(file=str(path), supplement=report["previous"])
    return pairs, sources


def combined_report(paths):
    pairs, sources = combine(paths)
    secondary = [item for pair in pairs.values() for item in pair.get("normalized_only", [])]
    summary = summarize(pairs)
    summary.update(normalized_only=len(secondary), exact_normalized=sum(not row["pixels"] for row in secondary),
                   missing=Counter(row[2] for pair in pairs.values() for row in pair["missing"]))
    issues = [dict(case=key, stage=pair["stage"], file=save["file"], input_sha256=pair["fixture_sha256"],
                   template_error=save["unverified_template"], bytes=unresolved)
              for key, pair in pairs.items() for save in pair["saves"]
              if (unresolved := [d[:3] for d in save["differences"] if d[3] == "unresolved"]) or save["unverified_template"]]
    stages = {i: summarize({k: v for k, v in pairs.items() if v["stage"] == i})
              for i in sorted({v["stage"] for v in pairs.values()})}
    return dict(scope="Historical archive audit only.", sources=sources, summary=summary, issues=issues, stages=stages)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--combine", nargs="+", type=Path, help="依次合并已生成的实窗报告及增援补查，不启动游戏")
    cli.add_argument("--references", type=Path)
    cli.add_argument("--runs", type=Path)
    cli.add_argument("--image", type=Path)
    cli.add_argument("--stage", type=int, choices=range(30), action="append")
    cli.add_argument("--case", action="append")
    cli.add_argument("--legacy", action="store_true", help="读取另存程序表和输入元数据的旧格式实窗回执")
    cli.add_argument("--candidate", action="append", default=[], metavar="CASE=PATH")
    cli.add_argument("--workers", type=int, choices=range(1, 9), default=3)
    cli.add_argument("--save-gaps", type=Path, help="仅复核前次无法确定增援组的后续档")
    args = cli.parse_args()
    if args.combine:
        if any((args.references, args.runs, args.image, args.legacy, args.save_gaps, args.candidate, args.case, args.stage)):
            cli.error("--combine only accepts existing reports")
        result = combined_report(args.combine)
        print(json.dumps(result, indent=2))
        counts = result["summary"]
        return int(bool(result["issues"] or counts["missing_frames"] or counts["frames"] != counts["exact_frames"]))
    if not args.references or not args.runs:
        cli.error("supply --references and --runs for an archive audit")
    if args.save_gaps and not args.image:
        cli.error("--save-gaps requires --image")
    old = load_json(args.save_gaps) if args.save_gaps else None
    original = ROOT/"original_game"
    audit = inventory(original, args.references)
    field = (original/"FDFIELD.DAT").read_bytes()
    flows, _, _ = load_definitions(ROOT/"data/static/fd2")
    image, fixups = checked_image(original/"FD2.EXE", args.image) if args.image else (None, None)
    selected, failures = {}, dict(audit["failures"])
    for name, rec in audit["recordings"].items():
        if (args.stage and rec["stage"] not in args.stage) or (args.case and name not in args.case):
            continue
        report = load_json(args.references/name/"report.json")
        if args.legacy and "dialogue_pages" not in report and not rec["issues"]:
            selected[name] = dict(rec, case=legacy_case(report))
        elif not args.legacy and "dialogue_pages" in report:
            selected[name] = dict(rec, case=report["case"])
    if args.save_gaps:
        selected = {k: v for k, v in selected.items() if k in old["pairs"] and
                    any(s["unverified_template"] for s in old["pairs"][k]["saves"])}
    if not selected or set(args.case or []) - selected.keys():
        failures["selection"] = "missing recording or unsupported archive format"
    overrides = {}
    for arg in args.candidate:
        name, sep, folder = arg.partition("=")
        if not sep or name not in selected or name in overrides:
            cli.error("invalid or repeated --candidate")
        overrides[name] = Path(folder)
    found = {} if args.save_gaps else find_candidates(args.runs, selected, args.legacy)

    def check(name):
        rec = selected[name]
        stage = rec["stage"]
        groups = []
        for code in rec["actions"]:
            key = f"stage.{stage:03d}.action.{code:03d}"
            flow = flows[audit["stages"][stage]["routes"][key]]
            groups.extend((code, n["op"], n["args"][0]) for n in flow["nodes"]
                          if n["op"] in ("append_group", "append_group_source"))
        if args.save_gaps:
            prior = old["pairs"][name]
            sdl = Path(prior["sdl_directory"])
            candidate = load_json(sdl/"report.json")
            if args.legacy:
                candidate = legacy_input(sdl, candidate)
            if (prior["manifest_sha256"] != rec["manifest_sha256"] or rec["issues"] or
                    prior["sdl"]["report"] != sha(sdl/"report.json") or
                    candidate["fixture_sha256"] != rec["fixture_sha256"] or
                    (legacy_case(candidate) if args.legacy else candidate["case"]) != rec["case"]):
                raise ValueError("different archived observation")
            saves = saved_files(args.references/name, sdl, rec, candidate, groups, image, field, prior)
            return dict(stage=stage, saves=saves)
        candidates = found.get((rec["fixture_sha256"], rec["case"]), [])
        if name in overrides:
            sdl = overrides[name]
        elif len(candidates) == 1:
            sdl = candidates[0]
        else:
            raise ValueError(f"need exactly one SDL source, found {len(candidates)}")
        return verify(args.references/name, sdl, rec, groups, image, field, args.legacy)

    pairs = {}
    with ThreadPoolExecutor(max_workers=args.workers) as pool:
        jobs = {key: pool.submit(check, key) for key in sorted(selected)}
        for key, job in jobs.items():
            try:
                pairs[key] = job.result()
            except (ValueError, OSError, KeyError, AssertionError, TypeError, IndexError, BadZipFile) as exc:
                failures[key] = str(exc)
    if args.save_gaps:
        saves = [s for v in pairs.values() for s in v["saves"]]
        counts = dict(pairs=len(pairs), saves=len(saves), constructors=sum(len(s["templates"]) for s in saves),
                      pending=sum(bool(s["unverified_template"]) for s in saves),
                      byte_differences=Counter(d[3] for s in saves for d in s["differences"]))
        print(json.dumps(dict(scope="Unresolved constructor groups only.", previous=sha(args.save_gaps),
                              tool=sha(Path(__file__)), fixups=fixups, summary=counts, failures=failures, pairs=pairs),
                         indent=2))
        return int(bool(failures or counts["pending"] or counts["byte_differences"].get("unresolved")))
    counts = summarize(pairs)
    if args.legacy:
        secondary = [frame for pair in pairs.values() for frame in pair["normalized_only"]]
        counts.update(normalized_only=len(secondary), exact_normalized=sum(not row["pixels"] for row in secondary))
    print(json.dumps(dict(scope="Historical WGC and saves only. No current candidate, audio or level sign-off.",
                          tool=sha(Path(__file__)), fixups=fixups, summary=counts, failures=failures,
                          pairs=pairs), indent=2))
    return int(bool(failures or counts["missing_frames"] or counts["frames"] != counts["exact_frames"] or
                    counts["byte_differences"].get("unresolved")))


if __name__ == "__main__":
    sys.exit(main())
