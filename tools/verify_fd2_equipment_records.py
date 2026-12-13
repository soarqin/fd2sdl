"""按配对回执校正四组旧包的场景归属，保留原目录名、候选和采集范围。"""
import argparse
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from fd2_g3_prepare_oracle import valid_container
from fd2_g2_battle_oracle import checksum, valid_plain, magic_ids
from fd2_opening_evidence import ORIGINAL, sha
from fd2_save_checks import decode_save
from original_reference import load_json
from run_original_end_turn import META, STRIDE, UNITS
import run_original_reward as reward
from verify_fd2_archived_events import input_receipts, compare_frame
from verify_fd2_services import check_archive, historical_media

ROUTES = {"empty-equipment-and-save": "eqt-empty", "flash-spell": "stage26-single-source-flash",
          "full-hit-counter": "composite34", "short-physical-counter": "counter-multi"}


def frames(folder, p, original):
    # 一部分原图来自连续采集，归档中没有同名 BMP。
    single = {q["name"]: q for q in p["original_checkpoints"]}
    continuous = set(p.get("series_derived_checkpoints", []))
    actual = [row for row in original["checkpoints"] if "-wgc-retry-" not in row["name"]]
    if (len(actual) != len(single)+len(continuous) or
            {q["name"] for q in actual} != set(single) | continuous):
        raise ValueError("原图清单和回执不符")
    partial, live = [], {}
    with ZipFile(folder / "wgc-original.zip") as archive:
        for point in actual:
            name = point["name"]
            if name in continuous:
                row = point["series_frame"]
                file = "detail-series/" + row["file"]
                expected = row["sha256"], point["normalized_PNG"]["sha256"]
            else:
                file = name + ".bmp"
                expected = single[name]["raw_wgc_sha256"], single[name]["png_sha256"]
            raw, png = archive.read(file), archive.read(name + ".png")
            if (sha256(raw).hexdigest(), sha256(png).hexdigest()) != expected:
                raise ValueError(f"归档画面变化 {name}")
            image = BytesIO(raw)
            image.name = file
            try:
                frame, _ = compare_frame(image, BytesIO(png))
            except AssertionError as exc:
                if "non-uniform integer scaling" not in str(exc):
                    raise
                partial.append(name)
                continue
            if name in continuous:
                live[name] = frame
    return partial, live


def composite(before, after):
    # 第 0 关这份受控存档的法术 34。核算全部已变字节，六个时长只验范围。
    start = UNITS+STRIDE
    if (magic_ids(before[start:start+STRIDE]) != [34] or before[META:META+9].hex() != "010c00050b070e0203" or
            struct.unpack_from("<H", before, start+68)[0] != 1414):
        raise ValueError("不同的复合法术起点")
    expected = bytearray(before)
    expected[META], expected[META+5], expected[META+7] = 2, 6, 1
    struct.pack_into("<H", expected, start+68, 1414-28)
    durations = []
    for index in (0, 2):
        base = UNITS+index*STRIDE
        status = after[base+34:base+37]
        if any(before[base+34:base+37]) or any(v not in range(2, 6) for v in status):
            raise ValueError("状态起点或持续时间不符")
        durations.append(list(status))
        expected[base+34:base+37] = status
        ap, dp, hit, avoid = struct.unpack_from("<4H", before, base+72)
        struct.pack_into("<4H", expected, base+72, ap+ap*15//100+1, dp+dp*15//100+1, hit+15, avoid+15)
    if checksum(expected) != after:
        raise ValueError("复合法术费用、属性或无关字节不同")
    return dict(mp=[1414, 1386], status=durations, seed_aligned=False)


def outcome(folder, pair, p, live):
    a, b = pair["cases"]
    before = decode_save(folder / "fixture.sav")
    scenario = pair["scenario"]
    if scenario != "eqt-empty":
        valid_plain(before)
    if scenario == "stage26-single-source-flash":
        if (set(live) != {"flash15-last", "flash16-first"} or
                not all(r["sources_unchanged"] and r["save_unchanged_since_measured_write"] and
                        r["flash_relation"]["whole_before_relation_qualified"] for r in (a, b))):
            raise ValueError("闪光前后记录缺失")
        return dict(changed_pixels=[r["flash_relation"]["changed_source_pixels"] for r in (a,b)],
                    same_frame_claimed=False)
    final = folder / "final.SAV"
    digest = sha(final)
    after = decode_save(final)
    if scenario != "eqt-empty":
        valid_plain(after)
    if digest != p["completed_save_sha256"] or any(r["completed_save"]["sha256"] != digest for r in (a,b)):
        raise ValueError("保存与配对摘要不符")
    if scenario == "eqt-empty":
        valid_container(before)
        if after != before or any(not r["state_comparison"]["ok"] or not all(r["guards"].values()) for r in (a,b)):
            raise ValueError("空装备取消改变了存档")
        return dict(save=digest, unchanged_bytes=len(before))
    if scenario == "composite34":
        if any(not r["state_comparison"]["ok"] or not all(r["guards"].values()) for r in (a,b)):
            raise ValueError("复合法术回执不完整")
        return dict(save=digest, **composite(before, after))
    encoded, src, _ = reward.short_counter_fixture(*reward.derive_fixture(ORIGINAL, scenario), scenario)
    if encoded != (folder / "fixture.sav").read_bytes() or before != src:
        raise ValueError("简略反击夹具不符")
    tables, _ = reward.reward_tables(ORIGINAL / "FD2.EXE")
    expected = reward.expected_state(ORIGINAL, src, scenario, tables)["final"]
    proof = reward.check_active_load_measurement(expected, after, [("LEFT", reward.screen(expected, (6,14)))])
    bars = reward.short_counter_feedback_state(live["b4-short-counter-bars"], {
        "short_counter": reward.short_counter_feedback_assets(ORIGINAL, src)})
    if not bars:
        raise ValueError("原版反击的两条 HP 反馈不符")
    expected_bars = [dict(bar, position=list(bar["position"]), size=list(bar["size"])) for bar in bars["bars"]]
    for r in (a, b):
        point, = r["short_counter_feedback"]["checkpoints"]
        if (not r["probe_cases_passed"] or not r["cleanup_passed"] or not r["original_unchanged"] or
                not r["fixture_unchanged"] or r["short_counter_full_save"] != proof or
                point["bars"] != expected_bars):
            raise ValueError("简略反击端点不完整")
    return dict(save=digest, bars=bars["bars"], turn=proof["turn"], bytes=len(after))


def verify(folder, scenario, dosbox):
    check_archive(folder)
    p = load_json(folder / "provenance.json")
    pair = load_json(folder / "paired-report.json")
    a, b = pair["cases"]
    if (pair["scenario"] != scenario or not pair["ok"] or p["scenario"] != folder.name or
            p["paired_report_sha256"] != sha(folder / "paired-report.json") or
            p["original_report_sha256"] != sha(folder / "comparison.json") or
            a != load_json(folder / "comparison.json") or a["kind"] != "original" or b["kind"] != "sdl" or
            p["config_sha256"] != sha(folder / "dosbox.conf") or p["fixture_sha256"] != sha(folder / "fixture.sav")):
        raise ValueError("场景、夹具或配对身份不符")
    files = p["media_files"]
    historical_media(files, p["original_FD2_exe_file_delta"], count=47)
    oj, = a["processes"]
    sj, = b["processes"]
    if scenario == "counter-multi":
        if not pair["paired_result"]:
            raise ValueError("未完成双端比较")
        executables = {x["path"]: x["sha256"] for x in pair["binaries"].values()}
    else:
        if not a["ok"] or not b["ok"]:
            raise ValueError("端点未通过")
        executables = pair.get("inputs", pair.get("input_sha256"))
    if (executables[oj["command"][0]] != dosbox or not sj["cleaned"] or sj["forced_cleanup"] or
            sj["exit_code"] != 0 or sj["input_backend"] != "PostMessageW HWND"):
        raise ValueError("模拟器或清理不符")
    title = "DOWN" if scenario == "eqt-empty" else "UP"
    inputs = input_receipts(folder, a, dosbox, "comparison.json", title_key=title)
    other = [e["key"] for e in b["inputs"] if "key" in e]
    start = other.index(title)
    def names(r):
        return [pt["name"] for pt in r["checkpoints"] if "-wgc-retry-" not in pt["name"]]
    sequence = names(a)
    if scenario == "composite34":
        sequence.remove("g2-original-round002")
    if other[start:] != inputs["keys"] or any(k != "ESC" for k in other[:start]) or sequence != names(b):
        raise ValueError("输入或检查点次序不同")
    partial, live = frames(folder, p, a)
    return dict(archive=folder.name, scenario=scenario, fixture=p["fixture_sha256"], original=inputs,
                checkpoints=len(names(a)), sdl_checkpoints=len(names(b)), nonuniform=partial,
                historical_sdl=executables[sj["command"][0]], outcome=outcome(folder, pair, p, live))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--dosbox", type=Path, required=True)
    args = parser.parse_args()
    digest = sha(args.dosbox)
    results = [verify(args.reference / name, scenario, digest) for name, scenario in ROUTES.items()]
    print(json.dumps(dict(results=results, current_sdl=False, sdl_frames_available=False), indent=2))


if __name__ == "__main__":
    main()
