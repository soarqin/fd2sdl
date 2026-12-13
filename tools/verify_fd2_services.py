"""复核 2026-12-08 商店归档与现采教会证据。WGC 原图和仅有归一化 PNG 的范围分列。"""
import argparse
import hashlib
import io
import json
from pathlib import Path
from zipfile import ZipFile

from PIL import Image, ImageChops

import fd2_g3_prepare_oracle as oracle
import original_reference
import run_g3_prepare_check as service
from fd2_church_evidence import CANCEL_CASES, CASES, bind_growth, growth_choices, observed_gains, prepare_service
from fd2_g2_battle_oracle import FIELD_SHA256
from fd2_opening_evidence import sha
from fd2_save_checks import decode_save
from original_reference import load_json
from run_original_battle_animation import wav_info
from run_original_comparison import normalize
from verify_fd2_archived_events import checkpoints, compare_frame, inputs, pixel_diff

ROOT = Path(__file__).resolve().parents[1]
COMBINATIONS = {"SHIFT_F1": ("chord", 2, 16, 112, 84), "CTRL_F2": ("chord", 2, 17, 113, 95),
                "ALT_F3": ("chord", 2, 18, 114, 106), "HOST_W": ("wave", 2, 0, 0, 0)}
# 同一用例有多次修复时只取已完成的末次回执，保留实际程序摘要。
SHOPS = {
    "eqt-empty": "fd2-shop-edge-native-20261208/eqt-empty-sdl",
    "eqt-reselect": "fd2-shop-inventory-native-20261208/eqt-reselect",
    "give-different-cancel": "fd2-shop-inventory-native-20261208/give-different-cancel",
    "give-full-cancel": "fd2-shop-edge-native-20261208/give-full-cancel-sdl",
    "hidden-alt-f3": "fd2-credits-playback-20261208/hidden-alt-f3-sdl",
    "hidden-consumable-buy": "fd2-shop-20261208/hidden-consumable-buy-sdl",
    "hidden-ctrl-f2": "fd2-credits-playback-20261208/hidden-ctrl-f2-sdl",
    "item-and-hidden-cancellation": "fd2-shop-20261208/catalog-sdl-recheck",
    "item-consumable-buy": "fd2-item-shop-current-20261208",
    "p1-buy-equip-yes": "fd2-shop-20261208/buy-sdl-series",
    **{n: f"fd2-shop-20261208/{n}-sdl" for n in ("p1-buy-equip-no", "p1-buy-full",
         "p1-buy-insufficient", "p2-self-give", "p2-sell-equipped")}}
LEGACY = {"eqt-reselect", "give-different-cancel"}


def check_archive(folder):
    recorded = {}
    for line in (folder / "SHA256SUMS").read_text(encoding="utf-8-sig").splitlines():
        digest, name = line.split("  ", 1)
        if name in recorded:
            raise ValueError("重复的归档摘要")
        recorded[name] = digest
    files = {p.relative_to(folder).as_posix(): sha(p) for p in folder.rglob("*")
             if p.is_file() and p != folder / "SHA256SUMS"}
    if files != recorded:
        raise ValueError(f"{folder.name} 文件清单或摘要不同")


def historical_media(files, offsets, *, count=10):
    changes = [[0x4455c, 0xeb, 0x74], [0x4a84b, 18, 13]]
    if (offsets != changes or len(files) != count or
            files["FD2.EXE"] != oracle.EXE_SHA256 or files["FDFIELD.DAT"] != FIELD_SHA256):
        raise ValueError("旧程序差异超出已核实范围")
    for name, digest in files.items():
        if Path(name).name != name:
            raise ValueError("资源路径异常")
        if name == "FDFIELD.DAT":
            continue
        raw = bytearray((ROOT / "original_game" / name).read_bytes())
        if name == "FD2.EXE":
            original_reference.stage0_executable_sha256(bytes(raw))
            for offset, old, current in changes:
                if raw[offset] != current:
                    raise ValueError("当前程序字节与旧记录不同")
                raw[offset] = old
        if hashlib.sha256(raw).hexdigest() != digest:
            raise ValueError("资源或旧程序摘要不同")


def original_info(folder, report, args, church):
    command = report["processes"][0]["command"]
    config = sha(folder / "dosbox.conf")
    exe = sha(args.dosbox)
    if command[1:] != ["-conf", command[2], "-noconsole", "-set", "mixer nosound=true"]:
        raise ValueError("原版 DOSBox-X 参数不同")
    if not church:
        check_archive(folder)
    if folder.name in LEGACY:
        # 两个旧包仅有十项输入摘要。可重建旧程序，旧地图只核历史摘要，不作当前介质证据。
        history = load_json(folder / "provenance.json")
        if (history["scenario"] != folder.name or history["dosbox_sha256"] != exe or
                history["configuration_sha256"] != config or
                history["fixture_sha256"] != sha(folder / "fixture.sav") or
                history["original_report_sha256"] != sha(folder / "report.json") or
                history["formal_save_sha256"] != sha(folder / "measured.SAV")):
            raise ValueError("旧商店包的身份不同")
        files = history["original_media"]
        historical_media(files, history["original_exe_delta_file_offsets"])
        return dict(dosbox=exe, config=config, resources=files, historical=True,
                    unavailable_media=["FDFIELD.DAT"])
    # 商店包归档后配置文件已移动，只比较其内容及实际声明的参数。
    path = folder / ("profile.json" if church else "original-reference.json")
    p = load_json(path)
    actual = original_reference.build(ROOT / "original_game", args.dosbox, [folder / "dosbox.conf"],
                                      ["mixer nosound=true"], args.bootstrap)
    if (Path(command[2]) != Path(p["configs"][0]["path"]) or Path(command[0]) != Path(p["dosbox"]["path"]) or
            len(p["resources"]) != 20 or len(p["configs"]) != 1 or p["configs"][0]["sha256"] != config or
            any(p[k] != actual[k] for k in ("dosbox", "reference", "resources", "set_overrides",
                                           "bootstrap_config", "declared_settings", "autoexec_commands"))):
        raise ValueError("商店或教会参照身份不符")
    if "dosbox_keyboard_mapper" in report:
        if report["dosbox_keyboard_mapper"]["sha256"] != sha(folder / "keyboard.map"):
            raise ValueError("组合键映射不同")
    return dict(dosbox=exe, config=config, resources={n: v["sha256"] for n, v in p["resources"].items()},
                bootstrap=p["bootstrap_config"]["sha256"], historical=False)


def receipt(folder, report, kind, app=None):
    if report["kind"] != kind or not report["business_sequence_completed"]:
        raise ValueError("缺少完整服务操作")
    if "guards" in report:
        if report["guards"] != dict(sources_unchanged=True, save_matches_measured=True, normal_owned_cleanup=True):
            raise ValueError("早期教会或商店记录没有完整保护")
        report = dict(report, sources_unchanged=True)
    elif "original_unchanged" in report:
        report = dict(report, sources_unchanged=report["original_unchanged"])
    if "binary_sha256" in report:
        actual = report["binary_sha256"][report["processes"][0]["command"][0]]
    else:
        actual = report.get("exe_sha256", app)
    if not actual or app and app != actual:
        raise ValueError("程序身份不符")
    result = inputs(folder, dict(report, app_sha256=actual), title_key="DOWN", combinations=COMBINATIONS)
    state = report["state_comparison"]
    saved = report["completed_save"]
    if (not state["ok"] or state["checked_container_bytes"] != oracle.FILE_SIZE or state["mismatch_count"] or
            state["mismatch_offsets"] or not state["unknown_tails_protected"] or state["slot"] != 0 or
            saved["slot"] != 0 or sha(folder / "measured.SAV") != saved["sha256"]):
        raise ValueError("酒店写回结果不同")
    fixture = folder / "fixture.sav"
    manifest = report["fixture"] if "fixture" in report else load_json(folder / "fixture-manifest.json")
    if manifest["fixture_sha256"] != sha(fixture):
        raise ValueError("测试档不同")
    before = oracle.valid_container(decode_save(fixture))
    after = oracle.valid_container(decode_save(folder / "measured.SAV"))
    end = oracle.SLOT_BASE + oracle.ROSTER_SIZE + 10
    if (before[:oracle.SLOT_BASE] != after[:oracle.SLOT_BASE] or before[end:-4] != after[end:-4] or
            oracle.digest(before) != manifest["fixture_plain_sha256"]):
        raise ValueError("槽外数据或原夹具明文改变")
    result.update(directory=str(folder), fixture=sha(fixture), save=saved["sha256"],
                  stage=before[end-10], verified_bytes=len(after))
    return result


def read_frame(folder, point, owner, archive):
    name = point["name"]
    if Path(name).name != name:
        raise ValueError("检查点文件名异常")
    png = folder / (name + ".png")
    raw = folder / (name + ".bmp")
    source = point.get("series_frame")
    if archive:
        raw = io.BytesIO(archive.read(raw.name))
        raw.name = name + ".bmp"
        png = io.BytesIO(archive.read(png.name))
    elif source:
        series = "animation-series" if "raw_sha256" in point else "detail-series"
        if (source["pid"] != owner["pid"] or source["hwnd"] != owner["hwnd"] or
                source["file"] != f"frame{source['index']:05d}.png"):
            raise ValueError("连续帧身份不同")
        raw = folder / series / source["file"]
        if sha(raw) != source["sha256"]:
            raise ValueError("连续帧摘要不同")
    elif not raw.exists():
        if "raw_sha256" in point or folder.name not in ("hidden-ctrl-f2", "hidden-alt-f3"):
            raise ValueError(f"缺少 WGC 原图 {raw}")
        with Image.open(png) as image:
            frame = image.convert("RGB")
        if frame.size != (320, 200) or all(lo == hi for lo, hi in frame.getextrema()):
            raise ValueError("历史 PNG 无效")
        return frame, None, "png-only"
    try:
        frame, size = compare_frame(raw, png)
    except AssertionError:
        # 旧归档两帧各有一条扫描线不满足整数放大。只报告 PNG 差异，保留整帧失败。
        if folder.name != "eqt-empty" or name not in ("equipment-empty-member4-again", "hotel-after-save"):
            raise
        with Image.open(raw) as image, Image.open(png) as stored:
            frame = normalize(image)
            if stored.size != frame.size or stored.convert("RGB").tobytes() != frame.tobytes():
                raise ValueError("扫描线异常且逻辑帧不同")
            diff = ImageChops.difference(image.convert("RGB"), frame.resize(image.size, Image.Resampling.NEAREST))
            if not diff.getbbox():
                raise
            return frame, None, dict(nonuniform=diff.getbbox(), size=image.size)
    if "raw_sha256" in point and (sha(raw) != point["raw_sha256"] or size != point["raw_size"] or
            hashlib.sha256(frame.tobytes()).hexdigest() != point["rgb_sha256"]):
        raise ValueError("原图与逻辑帧摘要不同")
    return frame, size, None


def check_focus(name, points, keys):
    selected = {p["name"]: p.get("selected") for p in points}
    if name in ("hidden-alt-f3", "hidden-ctrl-f2"):
        focus, key = (2, "ALT_F3") if name == "hidden-alt-f3" else (1, "CTRL_F2")
        if ([k for k in keys if k in COMBINATIONS] != [key, "SHIFT_F1", key] or
                selected["hidden-chord-at-wrong-focus"] != 0 or
                selected["wrong-chord-at-hidden-focus"] != focus or
                selected["town-back-to-hidden-focus"] != focus or
                selected["hidden-chord-at-correct-focus"] != 5):
            raise ValueError("隐藏店错焦点或错键结果不同")
    elif name == "hidden-consumable-buy":
        if [k for k in keys if k in COMBINATIONS] != ["SHIFT_F1"] or selected["town-hidden-shop"] != 5:
            raise ValueError("第一种隐藏店未打开")


def church_record(name, folder, report, owner, points, frames):
    p = prepare_service(ROOT, name)
    choices = growth_choices(p)
    expected = {}
    bind_growth(p, expected)
    steps = load_json(folder / "steps.json")
    if (service.public(p["steps"]) != steps or p["encoded"] != (folder / "fixture.sav").read_bytes() or
            service.public(p["manifest"]) != load_json(folder / "fixture-manifest.json") or
            report["pre_start_save"] != owner["fixture"] or report["measured_save_sha256"] != owner["save"]):
        raise ValueError("教会原表、步骤或夹具改变")
    native = report["kind"] == "original"
    commands = ["HOST_W" if native and "collector" in s else s.get("key") for s in steps]
    if (owner["keys"] != [k for k in commands if k] or
            [v["name"] for v in points] != [s["name"] for s in steps if "name" in s]):
        raise ValueError("教会按键或提示顺序错误")
    for point, frame in zip(points, frames):
        key = point["name"]
        hit = p["checks"][key][0](frame)
        if not hit or any(hit.get(k) != point.get(k) for k in ("kind", "fragment", "value", "selected")):
            raise ValueError(f"{key} 无法从原资源复现")
    if choices:
        gains = observed_gains(choices, points)
        if (expected["gains"] != gains or any(service.public(value) != report[k] for k, value in expected.items())):
            raise ValueError("成长值与提示不符")
        owner["gains"] = gains
    measured = decode_save(folder / "measured.SAV")
    state = oracle.check_save(p["plain"], measured, p["after"], 0)
    if not state["ok"] or state != report["state_comparison"]:
        raise ValueError("按提示独立计算的存档不同")
    owner.update(money_before=p["before"]["resource"], money_after=p["after"]["resource"])
    if not any("collector" in s for s in steps):
        return
    series = report["animation_capture"]
    summary = series["summary"]
    job = report["series_helper"]["job"]
    root = folder / "animation-series"
    if (not report["collection_completed"] or not report["ready_wait_closed_series_bound"] or
            not series["ready"]["ready"] or not summary["ok"] or summary["stop_reason"] != "stop" or
            summary["frames"] != len(series["frames"]) or not summary["frames"] or
            sha(root / "summary.json") != series["summary_sha256"] or
            load_json(root / "summary.json") != summary or load_json(root / "ready.json") != series["ready"] or
            job["cleaned"] != 1 or any(job[k] for k in ("timed_out", "forced", "residual", "worker_exit", "result"))):
        raise ValueError("连续 WGC 或清理回执不完整")
    for item in [series["ready"], summary, *series["frames"]]:
        if item["pid"] != owner["pid"] or item["hwnd"] != owner["hwnd"]:
            raise ValueError("WGC 序列跨窗口")
    for index, item in enumerate(series["frames"]):
        if (item["index"] != index or item["file"] != f"frame{index:05d}.png" or
                sha(root / item["file"]) != item["sha256"]):
            raise ValueError("连续 WGC 帧序或摘要不符")
    audio = report["audio_capture"]["wav"]
    path = Path(audio["path"])
    if not path.resolve().is_relative_to(folder.resolve()) or wav_info(path, expected_rate=48000) != audio:
        raise ValueError("教会录音身份不同")
    owner.update(wav=audio, series_frames=summary["frames"])


def verify(name, original, sdl, args):
    church = name in CASES or name in CANCEL_CASES
    a, b = (load_json(d / "report.json") for d in (original, sdl))
    info = original_info(original, a, args, church)
    left = receipt(original, a, "original", info["dosbox"])
    right = receipt(sdl, b, "sdl", sha(args.game) if church else None)
    if (a.get("scenario", name) != name or b["scenario"] != name or
            left["fixture"] != right["fixture"] or checkpoints(a) != checkpoints(b) or
            [k for k in left["keys"] if k != "HOST_W"] != right["keys"] or
            (not name.startswith("p4-") or name in CANCEL_CASES) and left["save"] != right["save"]):
        raise ValueError(f"{name} 两端的输入、页面、夹具或保存不同")
    paired = []
    for directory, report, owner in ((original, a, left), (sdl, b, right)):
        points = [p for p in report["checkpoints"] if "-wgc-retry-" not in p["name"]]
        if not points or len({p["name"] for p in points}) != len(points):
            raise ValueError("检查点重复或缺失")
        check_focus(name, points, owner["keys"])
        archive = ZipFile(directory / "wgc-original.zip") if directory == original and name in LEGACY else None
        try:
            frames = [read_frame(directory, p, owner, archive) for p in points]
        finally:
            if archive:
                archive.close()
        paired.append(frames)
        if church:
            church_record(name, directory, report, owner, points, [f for f, _, _ in frames])
    comparisons = [dict(name=p["name"], original=asize, sdl=bsize, original_issue=ae, sdl_issue=be,
                        **pixel_diff(f, g))
                   for p, (f, asize, ae), (g, bsize, be) in zip(points, *paired)]
    return dict(name=name, profile=info, original=left, sdl=right, frames=comparisons,
                raw=sum(bool(p["original"] and p["sdl"]) for p in comparisons),
                different=sum(bool(p["pixels"]) for p in comparisons),
                equal_save=left["save"] == right["save"])


def church_folders(reference, sdl, name, retries, valid_cases=None):
    # 不按时间或 ok 标记挑选结果。失败记录和用于重采的目录必须明确区分。
    original = reference / "church" / (name + "-01")
    selected = sdl / (name + "-01")
    allowed = valid_cases if valid_cases is not None else (*CASES, *CANCEL_CASES)
    used = set()
    for folder in retries:
        case, sep, number = folder.rpartition("-")
        if (not sep or case not in allowed or len(number) != 2 or not number.isdecimal()
                or int(number) < 2 or case in used):
            raise ValueError("重采目录需要唯一的教会场景名和两位轮次")
        used.add(case)
        if case == name:
            selected = sdl / folder
    return original, selected


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--reference", type=Path, required=True, help="dosbox-reference/fd2")
    parser.add_argument("--runs", type=Path, required=True)
    parser.add_argument("--dosbox", type=Path, required=True)
    parser.add_argument("--bootstrap", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--game", type=Path)
    parser.add_argument("--church", type=Path, help="SDL 教会回执目录。省略时复核商店归档")
    parser.add_argument("--cancel-only", action="store_true", help="只查复活和特殊转职的拒绝、取消及重新进店")
    parser.add_argument("--sdl-retry", action="append", default=[], help="指定重采的子目录，例如 p4-promote-normal-02")
    args = parser.parse_args()
    if args.church and not args.game:
        parser.error("--church requires --game")
    if args.sdl_retry and not args.church:
        parser.error("--sdl-retry requires --church")
    if args.cancel_only and not args.church:
        parser.error("--cancel-only requires --church")
    target = args.output.resolve()
    if (args.runs.resolve() not in target.parents or args.reference.resolve() in target.parents or
            (ROOT / "original_game").resolve() in target.parents or target.exists()):
        parser.error("use a new output file under --runs")
    cases = []
    active_names = CANCEL_CASES if args.cancel_only else CASES if args.church else SHOPS
    for name in active_names:
        if args.church:
            original, sdl = church_folders(args.reference, args.church, name, args.sdl_retry, active_names)
        else:
            original = args.reference / "shops" / name
            sdl = args.runs / SHOPS[name]
        case = verify(name, original.resolve(), sdl.resolve(), args)
        print(name, "checkpoints", len(case["frames"]), "raw pairs", case["raw"],
              "different", case["different"], "same save", case["equal_save"], flush=True)
        cases.append(case)
    target.write_text(json.dumps(dict(cases=cases), indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    different = sum(c["different"] for c in cases)
    equal_saves = sum(c["equal_save"] for c in cases)
    print(f"cases={len(cases)} checkpoints={sum(len(c['frames']) for c in cases)} "
          f"raw={sum(c['raw'] for c in cases)} different={different} "
          f"equal_saves={equal_saves}")
    return int(different > 0 or equal_saves != len(cases))


if __name__ == "__main__":
    raise SystemExit(main())
