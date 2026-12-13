"""旧版 B5 宝箱、掉落与魔法的只读复核。用现版活动读档逐槽对照 0x10010。"""
import argparse
import hashlib
from io import BytesIO
import json
from pathlib import Path
import subprocess
from zipfile import ZipFile

import fd2_loot_oracle as loot
from fd2_g2_battle_oracle import crypt
from fd2_g3_prepare_oracle import valid_container
from fd2_item_list_oracle import item_table
from fd2_opening_evidence import sha
from fd2_save_checks import decode_save
from original_reference import load_json
from run_original_load import active_load_cache_classes
from verify_fd2_archived_events import inputs, checkpoints, compare_frame
from verify_fd2_services import ROOT, check_archive, historical_media

ORIGINAL = ROOT / "original_game"
MAGIC = {"magic-list": "single", "magic-damage": "damage", "magic-heal": "heal"}
# 此处只约束已录制的第 2 回合保存位置。镜头和焦点不能照抄被比较的存档。
FOCUS = {"chest": (5, 11, 7, 14, 2, 3), "treasure-money": (0, 9, 3, 10, 3, 1),
         "loot-callback": (2, 8, 5, 14, 3, 6), "loot": (5, 11, 6, 13, 1, 2)}


def active_cache(probe, path, plain):
    digest = sha(path)
    proc = subprocess.run([str(probe), str(path), "--active-cache"], cwd=ROOT,
                          timeout=30, capture_output=True, check=True)
    result = json.loads(proc.stdout)
    expected = list(active_load_cache_classes(plain))
    state = result["state"]
    if (sha(path) != digest or result["classes"] != expected or
            state["turn"] != plain[loot.META] or state["stage"] != 0 or len(state["units"]) != len(expected)):
        raise ValueError("当前程序活动读档与原版槽序不同")
    for index, row in enumerate(state["units"]):
        offset = loot.UNITS + index * loot.STRIDE
        if (row[:3] != [plain[offset + i] for i in (6, 7, 5)] or
                state["inventory"][index] != plain[offset+10:offset+26].hex()):
            raise ValueError("活动读档的单位身份、标记或物品不同")
    return expected


def restored_state(final, scenario, classes):
    if scenario not in loot.SCENARIOS:
        raise ValueError("未知的掉落或宝箱场景")
    expected = bytearray(final)
    group = "chest" if scenario.startswith("chest-") else "loot"
    expected[loot.META+3:loot.META+9] = bytes(FOCUS.get(scenario, FOCUS[group]))
    if len(classes) != expected[loot.META+1]:
        raise ValueError("活动槽总数不同")
    for i, c in enumerate(classes):
        expected[loot.UNITS + loot.STRIDE*i + 2] = c
    return loot.checksum(expected)


def check_loot(folder, p, pair, probe, table):
    scenario = pair["scenario"]
    fixture = folder / "fixture.sav"
    encoded, plain, _ = loot.derive_fixture(ORIGINAL, scenario)
    if fixture.read_bytes() != encoded:
        raise ValueError("宝箱或掉落触发档与原表不同")
    classes = active_cache(probe, fixture, plain)
    state = loot.expected_state(plain, scenario, table)
    expected = restored_state(state["final"], scenario, classes)
    paths = [folder / f"loot-save-{k}-measured.SAV" for k in ("a", "b")]
    if ({path.name: sha(path) for path in paths} != p["saves"] or
            paths[0].read_bytes() != paths[1].read_bytes() or
            any(valid_container(decode_save(path)) != expected for path in paths)):
        raise ValueError("原版两次保存与独立复算的完整容器不同")
    for case in pair["cases"]:
        step = case["save_end_load"]
        if (not all(step[k] for k in ("business_then_end_turn2_save_a_raw1_wait_load_a_save_b",
                "real_acted_change_before_load", "save_disabled_resource_checked_after_wait",
                "load_did_not_write_bytes_or_mtime", "complete_remeasured_container")) or
                not step["a_and_b"]["raw_equal"] or any(case["loot_measurement_" + k]["snapshot_sha256"]
                != pair["paired"]["save_sha256"][case["kind"]] for k in ("a", "b"))):
            raise ValueError("待机、读回和第二次保存证据不同")
    paired = pair["paired"]
    if paired["save_sha256"]["original"] != sha(paths[0]):
        raise ValueError("配对原版摘要不符")
    # 历史 SDL 仅留摘要和逐字节差异。用报告中的非校验字段重建后必须命中完整摘要。
    other = bytearray(expected)
    diff = paired["save_comparison"]["cache_class_changes"]
    for delta in diff:
        raw = delta["raw_actor"]
        index = loot.UNITS + loot.STRIDE * raw + 2
        if (not 0 <= raw < len(classes) or index != delta["offset"] or other[index] != delta["original"]
                or delta["sdl"] != plain[index] or delta["original"] == delta["sdl"]):
            raise ValueError("旧版差异不在已证的缓存编号处")
        other[index] = delta["sdl"]
    if paired["whole_save_bytes_equal"] != (not diff) or not paired["save_comparison"]["mask_equal"]:
        raise ValueError("旧版整档差异记录矛盾")
    reconstructed = loot.checksum(other)
    if hashlib.sha256(crypt(reconstructed)).hexdigest() != paired["save_sha256"]["sdl"]:
        raise ValueError("旧版存档无法从已知差异还原")
    return dict(current_load_classes=classes, compared_bytes=len(expected), saves=paired["save_sha256"],
                historical_cache_difference=diff, resource=state["resource"], inventory=state["inventory_hex"])


def check_graphics(folder, points, original):
    failed = []
    with ZipFile(folder / "wgc-original.zip") as archive:
        for name, _, _ in points:
            raw = archive.read(name + ".bmp")
            png = archive.read(name + ".png")
            if any(hashlib.sha256(content).hexdigest() != original["capture_hashes"][name + ext]
                   for ext, content in ((".bmp", raw), (".png", png))):
                raise ValueError("检查点 WGC 摘要不符")
            image = BytesIO(raw)
            image.name = name + ".bmp"
            try:
                compare_frame(image, BytesIO(png))
            except AssertionError as exc:
                failed.append(dict(name=name, issue=str(exc)))
    return failed


def verify(folder, scenario, dosbox, probe, table):
    check_archive(folder)
    p = load_json(folder / "provenance.json")
    pair = load_json(folder / "paired-report.json")
    a, b = pair["cases"]
    historical_media(p["old_media"], p["exe_delta_file_offsets"])
    if (p["scenario"] != folder.name or pair["scenario"] != scenario or not pair["ok"] or pair["probe_only"] or
            p["fixture_sha256"] != sha(folder / "fixture.sav") or
            p["config_sha256"] != sha(folder / "dosbox.conf") or p["dosbox"]["sha256"] != dosbox or
            sha(folder / "comparison.json") != p["original_report_sha256"] or
            load_json(folder / "comparison.json") != a or a["kind"] != "original" or b["kind"] != "sdl" or
            set(p["old_media"]) != set(p["current_media"]) or
            any(sha(ORIGINAL / k) != h for k, h in p["current_media"].items())):
        raise ValueError("原版档案来源不完整")
    cleanup = a.get("cleanup_passed", a.get("endpoint_final_guards_passed"))
    native = inputs(folder, dict(a, app_sha256=dosbox, cleanup_passed=cleanup), probe=True)
    points = checkpoints(a)
    other = [r["key"] for r in b["inputs"] if "key" in r]
    start = other.index("UP")
    job, = b["processes"]
    if (other[start:] != native["keys"] or any(k != "ESC" for k in other[:start]) or
            points != checkpoints(b) or len(points) != p["wgc_checks"] or
            not b["probe_cases_passed"] or not b["original_unchanged"] or not b["fixture_unchanged"] or
            not job["cleaned"] or job["forced_cleanup"] or job["exit_code"] != 0 or
            pair["binaries"]["sdl"]["path"] != job["command"][0]):
        raise ValueError("历史配对按键、页面或清理状态不同")
    if folder.name in MAGIC:
        values = pair["paired_terminal_values"]
        if (p["saves"] or not a["copy_save_unchanged_after_cleanup"] or not b["copy_save_unchanged_after_cleanup"]
                or values["original"] != values["sdl"]):
            raise ValueError("魔法终值或只读结果不同")
        result = dict(terminal=values["original"])
    else:
        result = check_loot(folder, p, pair, probe, table)
    return dict(name=folder.name, original=native, fixture=p["fixture_sha256"], checkpoints=len(points),
                historical_sdl=pair["binaries"]["sdl"]["sha256"], result=result,
                nonuniform=check_graphics(folder, points, a))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("reference", "dosbox", "probe", "output"):
        parser.add_argument("--" + key, type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if (output.exists() or (ROOT / "build/test-artifacts/runs").resolve() not in output.parents or
            ORIGINAL.resolve() in output.parents or args.reference.resolve() in output.parents):
        parser.error("use a new report in runs")
    probe = args.probe.resolve(strict=True)
    before = sha(probe)
    table, _ = item_table(ORIGINAL / "FD2.EXE")
    dosbox = sha(args.dosbox)
    names = {n if n.startswith("loot-") else "loot-" + n: n for n in loot.SCENARIOS}
    cases = [verify(args.reference.resolve() / "battle-magic-and-loot" / n, scenario, dosbox, probe, table)
             for n, scenario in {**names, **MAGIC}.items()]
    if sha(probe) != before:
        raise ValueError("活动读档探针在运行中改变")
    stats = dict(cases=len(cases), checkpoints=sum(c["checkpoints"] for c in cases),
                 nonuniform=sum(len(c["nonuniform"]) for c in cases),
                 original_saves=2*len(names), current_load=len(names),
                 old_sdl_different=sum(bool(c["result"].get("historical_cache_difference")) for c in cases))
    result = dict(probe=before, summary=stats, cases=cases, unavailable_original_media=["FDFIELD.DAT"],
                  sdl_images_available=False, current_gameplay=False)
    output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(stats))


if __name__ == "__main__":
    main()
