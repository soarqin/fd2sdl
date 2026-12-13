"""离线复核 35 组战场道具归档。单端探针、静态区域和全帧结果分别计数。"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path

import run_original_item_list as item
from fd2_g3_prepare_oracle import valid_container
from original_reference import load_json
from verify_fd2_archived_events import checkpoints, frame_checks, inputs, sha
from verify_fd2_services import ROOT, check_archive, historical_media

READ_ONLY = ("controls", "herb-full", "herb-injured")
ORIGINAL = ROOT / "original_game"


def item_state(name, source, original, left, right, target_a, target_b):
    active = []
    for report, path in ((left, target_a), (right, target_b)):
        saved = dict(report["completed_save"], snapshot=str(path))
        active.append(dict(report, completed_save=saved))
    key = item.measurement_name(name)
    if name in item.USE_SCENARIOS:
        outcomes, contract = item.use_outcomes(original, source, name)
        steps = [("LEFT", item.screen(source, (6, 14)))]
        comparison = item.compare_use_saves(active, {"use": dict(
            expected_sources=[final for _, final in outcomes], steps=steps)})
        for r in active:
            if r["use_outcome"]["use_code"] != contract["use_code"]:
                raise ValueError("使用效果编号不同")
        return comparison, {k: contract[k] for k in ("item_id", "use_code", "target_raw", "outcome_count")}
    if name in item.GIVE_SCENARIOS:
        expected, contract = item.give_expected_source(original, source, name)
        steps = [("DOWN", item.screen(expected, (7, 16)))] if name == "give-moved" else [
            ("LEFT", item.screen(expected, (6, 14)))]
    else:
        world = tuple(source[item.UNITS:item.UNITS + 2])
        _, steps = item.inventory_save_navigation(source, dict(world=world))
        if name in item.EQUIPMENT_SCENARIOS:
            expected, contract = item.equipment_expected_source(original, source, name)
        else:
            table, _ = item.item_table(original / "FD2.EXE")
            expected, contract = item.drop_expected_source(source, table, name)
    for path in (target_a, target_b):
        item.check_load_measurement(expected, item.decode_save(path), steps)
    return item.compare_inventory_saves(active, key), contract


def check_saves(name, folder, sdl, a, b, pair, row):
    source = valid_container(item.decode_save(folder / "fixture.sav"))
    comparison = pair["compare_saves"]
    if name in READ_ONLY:
        if (not row["save_unchanged"] or not comparison["unchanged"] or
                any(not r["copy_save_unchanged_after_cleanup"] or r.get("completed_save") for r in (a, b)) or
                (folder / "final.SAV").exists()):
            raise ValueError("只读路线发生写入")
        return dict(unchanged=True, terminal=comparison["gameplay_terminal_values"])
    left = folder / "final.SAV"
    right = sdl / Path(b["completed_save"]["snapshot"]).name
    if (not row["whole_save_equal"] or not all(r["copy_save_matches_completed_state_after_cleanup"]
            for r in (a, b)) or not right.is_relative_to(sdl) or left.read_bytes() != right.read_bytes() or
            pair["original_reused"]["save_sha256"] != sha(left)):
        raise ValueError("保存文件或退出后的保持状态不符")
    result, contract = item_state(name, source, ORIGINAL, a, b, left, right)
    if result != comparison:
        raise ValueError("按原始记录复算的结果与归档不同")
    return dict(unchanged=False, save_sha256=sha(left), contract=contract, checked_bytes=len(source))


def verify(folder, base, row, app, dosbox):
    name = folder.name
    check_archive(folder)
    path = (base / row["report"]).resolve(strict=True)
    if (row["name"] != name or (base / "runs") not in path.parents or
            path.name != "comparison.json" or sha(path) != row["report_sha256"]):
        raise ValueError("历史道具配对路径或摘要不同")
    sdl = path.parent / "sdl"
    a, b = (load_json(d / "comparison.json") for d in (folder, sdl))
    pair = load_json(path)
    provenance = load_json(folder / "provenance.json")
    historical_media(provenance["reference_media"], provenance["exe_delta_file_offsets"])
    media = provenance["current_media"]
    if (len(media) != 11 or any(Path(k).name != k or sha(ORIGINAL / k) != v for k, v in media.items()) or
            set(media) != set(provenance["reference_media"]) | {"START.SAV"}):
        raise ValueError("历史回放资源摘要不同")
    fixture = sha(folder / "fixture.sav")
    recorded = pair["original_reused"]
    if (not pair["ok"] or not pair["same_gameplay_inputs"] or not pair["compare_pixels"]["ok"] or
            not a["probe_only"] or not a["endpoint_only"] or a["fixture"]["sha256"] != media["START.SAV"] or
            a["kind"] != "original" or b["kind"] != "sdl" or pair["candidate"] != b["application"] or
            b["application"]["sha256"] != app or a["application"]["sha256"] != dosbox or
            provenance["dosbox"]["sha256"] != dosbox or provenance["config_sha256"] != sha(folder / "dosbox.conf") or
            provenance["report_sha256"] != sha(folder / "comparison.json") or
            any(provenance[k] != recorded[k] for k in ("report_sha256", "fixture_sha256", "save_sha256", "config_sha256")) or
            any(v["scenario"] != name for v in (a, b, provenance, recorded)) or
            provenance["fixture_stage_zero_based"] != 0 or provenance["fixture_sha256"] != fixture or
            any(r["runtime_fixture_sha256"] != fixture or r["save"]["sha256"] != fixture for r in (a, b))):
        raise ValueError("道具探针、回放程序或触发档身份不同")
    left, right = (inputs(d, dict(r, app_sha256=r["application"]["sha256"]), probe=True)
                   for d, r in ((folder, a), (sdl, b)))
    checks = checkpoints(a)
    names = [k for k, _, _ in checks]
    pixels = pair["compare_pixels"]
    if (not checks or left["keys"] != right["keys"] or checkpoints(b) != checks or
            names != provenance["retained_checkpoints"] or len(names) != row["wgc_shared_checks"] or
            names != [p["name"] for p in pixels["checkpoints"]] or
            any(not p["per_endpoint_resource_gates_passed"] for p in pixels["checkpoints"])):
        raise ValueError("实窗输入、顺序或资源判据不同")
    state = check_saves(name, folder, sdl, a, b, pair, row)
    frames, missing = frame_checks(folder, sdl, checks)
    for frame in frames:
        file = frame["name"] + ".bmp"
        if (frame["original_sha256"] != a["capture_hashes"][file] or
                frame["sdl_sha256"] != b["capture_hashes"][file]):
            raise ValueError(f"原图已改变 {name} {file}")
    return dict(name=name, fixture=fixture, pair=sha(path), source=str(folder), replay=str(sdl),
                original=left, sdl=right, state=state, frames=frames, missing=missing,
                historical_static_pixels=pixels["checked_pixels"], different=sum(bool(f["pixels"]) for f in frames))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifacts", required=True, type=Path)
    parser.add_argument("--dosbox", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    base = args.artifacts.resolve(strict=True)
    runs = base / "runs"
    target = args.output.resolve()
    if (runs not in target.parents or ORIGINAL.resolve() in target.parents or target.exists() or
            (base / "dosbox-reference").resolve() in target.parents):
        parser.error("use a new report under runs")
    folder = base / "dosbox-reference/fd2/items"
    index = runs / "fd2-early-and-items-20261208/verification-summary.json"
    summary = load_json(index)
    names = sorted((*READ_ONLY, *item.SAVED_SCENARIOS))
    if names != sorted(summary["item_results"]) or summary["items_pending"]:
        raise ValueError("道具清单缺失或多出场景")
    exe = sha(args.dosbox)
    with ThreadPoolExecutor(max_workers=3) as workers:
        cases = list(workers.map(lambda n: verify(folder / n, base, summary["item_results"][n],
                                                  summary["candidate_sha256"], exe), names))
    stats = Counter(cases=len(cases), raw_pairs=sum(len(c["frames"]) for c in cases),
                    different=sum(c["different"] for c in cases), missing=sum(len(c["missing"]) for c in cases),
                    saved=sum(not c["state"]["unchanged"] for c in cases),
                    read_only=sum(c["state"]["unchanged"] for c in cases))
    if (stats["raw_pairs"] + stats["missing"] != summary["all_item_wgc_checks"] or
            stats["saved"] != summary["exact_formal_saves"] or stats["read_only"] != summary["read_only_saves"]):
        raise ValueError("归档总计不同")
    result = dict(summary=stats, cases=cases, index=sha(index), unavailable_original_media=["FDFIELD.DAT"],
                  current_candidate=False, clock_alignment=False, scope="archived endpoints and saved state")
    target.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(stats))
    return int(bool(stats["missing"] or stats["different"]))


if __name__ == "__main__":
    raise SystemExit(main())
