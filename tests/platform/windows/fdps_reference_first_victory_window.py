"""Compare the first victory, item shop and second opening with local DOSBox-X evidence."""
import json
import os
from pathlib import Path
import re
import struct
import sys
import tempfile
import time

from PIL import Image, ImageChops

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_window_support import (capture_series, match_recorded_frame, recorded_dialogue_phases,
                                 skip_opening, wait_for_wgc_frame)
from fdps_reference_art_phases import map_tiles
from fdps_reference_cel import cel_frame, icon_panel_frames
from fdps_reference_cd2_field_window import SIZE
from original_resources import ASSET_SUFFIXES, verify
from index_inputs import iter_resources
from run_original_comparison import Capture, running


def reference_frames(recording, receipt):
    paths = {}
    for checkpoint in receipt["checkpoints"]:
        name = checkpoint.get("name")
        if not name:
            continue
        assert checkpoint["capture_size"] == list(SIZE) and checkpoint["wgc"]["ok"], name
        suffix = "" if name == "title" else f"-{checkpoint['capture_sample']}"
        paths[name] = recording / f"{name}{suffix}-wgc.png"
    return paths


def reference_rgb(reference):
    with Image.open(reference) as source:
        assert source.size == (320, 200), reference
        return source.convert("RGB").resize(SIZE, Image.Resampling.NEAREST)


def compare_checkpoint(name, reference, expected, target, candidates, report, *, variants=(), phase_key="variant"):
    closest = None
    for path in candidates:
        with Image.open(path) as shot:
            assert shot.size == SIZE, path
            actual = shot.convert("RGB")
        for phase, image in enumerate(variants or (expected,)):
            red, green, blue = ImageChops.difference(image, actual).split()
            delta = ImageChops.lighter(ImageChops.lighter(red, green), blue)
            changed = SIZE[0] * SIZE[1] - delta.histogram()[0]
            if closest is None or changed < closest[0]:
                closest = (changed, delta.getbbox(), actual, path.name, phase)
            if not changed:
                break
        if closest[0] == 0:
            break
    assert closest is not None, name
    changed, bounds, actual, frame, phase = closest
    actual.save(target)
    report["checkpoints"].append({"name": name, "reference": reference.name, "candidate": target.name,
                                  "wgc_frame": frame, "different_pixels": changed, "bounds": bounds})
    if variants:
        report["checkpoints"][-1][phase_key] = phase
    if changed:
        (variants[phase] if variants else expected).save(target.with_name(f"{name}-expected.png"))
        print(f"{name}: {changed} differing pixels, bounds={bounds}", flush=True)
    return changed == 0


def verify_victory_wait(log, victory):
    frames = list(re.finditer(r"FDPS field victory frame presented clock=(\d+) palette=\d+ wait=([01])", log))
    completions = list(re.finditer(r"FDPS field victory wait completed clock=(\d+)", log))
    assert len(frames) == len(completions) == 1
    frame, completed = frames[0], completions[0]
    assert frame.end() < completed.start() < log.index(victory)
    presented, resumed = int(frame[1]), int(completed[1])
    waits = frame[2] == "1"
    assert resumed > presented if waits else resumed == presented, (presented, resumed, waits)
    return {"presented_tick": presented, "completed_tick": resumed, "waited_for_tick": waits}


def unit_hud_frames(install, stage, unit, original, *, projected_hp=None):
    # sub_2DCF0 @0x2deaf reads the terrain HUD icon clock after the field has been drawn.
    misc = install / "MISC.VFS"
    palette = next(data for name, data in iter_resources(misc, ".PAL") if name.upper() == "MISC.VFS/FDE.PAL")
    palette_rgb = bytes((index << 2) | (index >> 4) for index in palette)
    number = next(data for name, data in iter_resources(misc, ".CEL") if name.upper() == "MISC.VFS/NUMBER.CEL")
    icons = (install / "ICON.CEL").read_bytes()
    terrain, tile_at = map_tiles(install, stage)
    hp, max_hp = struct.unpack_from("<2H", unit, 64)
    assert hp < 10000
    base = cel_frame(terrain, tile_at(*unit[:2]))

    def compose(panel):
        colors = Image.frombytes("P", panel.size, panel.convert("L").tobytes())
        colors.putpalette(palette_rgb)
        expected = original.copy()
        expected.paste(colors.convert("RGB").resize((48, 48), Image.Resampling.NEAREST), (28, 310))
        return expected

    panels = icon_panel_frames(base, icons, unit[7], number=number, hp=hp, color=0 if hp == max_hp else 3)
    variants = [compose(panel) for panel in panels]
    original_pixels = original.tobytes()
    poses = [pose for pose, image in enumerate(variants) if image.tobytes() == original_pixels]
    assert poses
    if projected_hp is None:
        return variants
    # sub_23980 restores current HP to the grown maximum. Keep the pose recorded with this frame.
    assert original.size == SIZE and hp == max_hp and 0 <= projected_hp < 10000
    panels = icon_panel_frames(base, icons, unit[7], number=number, hp=projected_hp)
    return [compose(panel) for pose, panel in enumerate(panels) if pose in poses]


def recorded_target_frame(recording, fixture_digest, program_digest, sources):
    # 同一存档在 sub_2CDA0 / sub_2DCF0 取时的第二份原版目标画面，保留完整 WGC 像素。
    directory = recording / "field-raster-hud"
    if not (directory / "SHA256SUMS").is_file():
        return None
    sums = dict(line.split("  ", 1)[::-1] for line in (directory / "SHA256SUMS").read_text("utf-8").splitlines())
    receipt, frame = directory / "report.json", directory / "first-strike-target-wgc.png"
    evidence = [(p, {"size": p.stat().st_size, "sha256": sums[p.name]}) for p in (receipt, frame)]
    verify(evidence)
    report = json.loads(receipt.read_bytes())
    assert report["passed"] and report["case"] == "first-strike-hud" and report["fixture_sha256"] == fixture_digest
    assert any(s["unchanged"] and s["sha256"] == program_digest for s in report["sources"])
    check = next(c for c in report["checkpoints"] if c.get("name") == "first-strike-target")
    assert check["capture_size"] == list(SIZE) and check["wgc"]["ok"] and check["wgc"]["bad_pixels"] == 0
    start = report["frames"]["first-strike-target"]["points"]["start"]
    assert start["camera"] == [192, 240] and start["cursor"] == [384, 360]
    sources.extend(evidence)
    return frame


def run(app, driver, artifacts, install, cd1, cd2, recording, page_recording):
    protected = (install, cd1, cd2, recording, page_recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    original = json.loads((recording / "report.json").read_bytes())
    assert original["passed"] and original["case"] == "first-victory"
    assert original["first_victory"] == {"script": "WIN00.DAT", "dialogue_pages": 61, "stage": [0, 1]}
    assert original["second_stage"] == {"script": "ICON01.DAT", "stage": 1, "opening_dialogue_pages": 1}
    assert original["shop"]["service"] == "item shop" and original["shop"]["greeting_pages"] == 0
    strike = original["last_strike"]
    assert strike["attacker"] == 0 and strike["target"] == 3 and strike["hp"] == [1, 0] and strike["flags"] & 1
    frames = reference_frames(recording, original)
    fixture = recording / "fixture.sav"
    initial = fixture.read_bytes()
    plain = decode_save(fixture)
    assert len(initial) == 22987 and tuple(plain[0x30c3:0x30c6]) == (1, 23, 0)
    assert tuple(plain[0x30c8:0x30ca]) == tuple(original["restored_cursor"]["observed"]) == (16, 16)

    sums = {name: digest for digest, name in
            (line.split("  ", 1) for line in (recording / "SHA256SUMS").read_text(encoding="utf-8").splitlines())}
    sources = []
    for path in (recording / "report.json", fixture, *frames.values()):
        assert path.resolve(strict=True).is_relative_to(recording), path
        sources.append((path, {"size": path.stat().st_size, "sha256": sums[path.name]}))
    assert any(item["unchanged"] and item["sha256"] == sums[fixture.name] for item in original["sources"])
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    program = identity["installation"]["FDPS.EXE"]
    assert any(item["unchanged"] and item["sha256"] == program["sha256"] for item in original["sources"])
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    sources.extend((disc / "PACK.VFS", identity["disc"][str(number)]["pack"])
                   for number, disc in enumerate((cd1, cd2), 1))
    tracks = (2, 14, 4, 8, 3, 5)
    music = {track: cd1 / "audio" / f"track{track:02d}.ogg" for track in tracks}
    sources.extend((path, fact(path)) for path in (app, driver, *music.values(), cd1 / "FD1.VID", cd1 / "FD1.AUD"))
    frame_options = {}
    for name, slot in (("last-strike-field", 0), ("last-strike-target", 3)):
        offset = 0x12a3 + 80 * slot
        frame_options[name] = unit_hud_frames(install, 0, plain[offset:offset + 80], reference_rgb(frames[name]))
    target_frame = recorded_target_frame(recording, sums[fixture.name], program["sha256"], sources)
    if target_frame:
        frame_options["last-strike-target"].append(reference_rgb(target_frame))
    case = json.loads((page_recording / "report.json").read_bytes())["case"]
    if case == "first-victory-dialogue-all-pages":
        pages = range(1, 62)
        names = [f"first-win-{page}" for page in pages]
    else:
        assert case == "first-victory-dialogue-phases"
        pages = range(1, 58)
        names = ("first-win-48", "first-win-51", "first-win-56")
    phases, entries = recorded_dialogue_phases(page_recording, case, program_sha=program["sha256"],
                                              fixture_sha=sums[fixture.name], pages=pages, names=names)
    sources.extend(entries)
    dialogue_samples = {}
    command = next(data for name, data in iter_resources(install / "MISC.VFS", ".CEL") if name == "MISC.VFS/COMMAND.CEL")
    arrow_width, arrow_height = cel_frame(command, 72).size
    for row in original["checkpoints"]:
        name = row.get("name") or ""
        if not name.startswith("first-win-") or name in phases or row["capture_sample"] not in (0, 1):
            continue
        other = recording / f"{name}-{1 - row['capture_sample']}-wgc.png"
        if other.name not in sums:
            continue
        sources.append((other, {"size": other.stat().st_size, "sha256": sums[other.name]}))
        selected, alternate = (reference_rgb(path) for path in (frames[name], other))
        bounds = ImageChops.difference(selected, alternate).getbbox()
        # sub_203D0 在 (280,166) 画等待图标。只有同页两张原版取样仅此处变化时，才采用第二张完整帧。
        if (bounds and bounds[0] >= 2 * 280 and bounds[1] >= 2 * 166 and
                bounds[2] <= 2 * (280 + arrow_width) and bounds[3] <= 2 * (166 + arrow_height)):
            dialogue_samples[name] = (frames[name], other)
            frame_options[name] = (selected, alternate)
    verify(sources)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="first-victory-", dir=artifacts)).resolve(strict=True)
    assert work.is_relative_to(artifacts) and not any(work.is_relative_to(path) for path in protected)
    log, config, save = (work / name for name in ("run.log", "reference.cfg", "FDE.SAV"))
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=debug", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"reference": str(recording),
              "sources": [dict(path=str(path), size=entry["size"], sha256=entry["sha256"]) for path, entry in sources],
              "processes": [], "keys": [], "checkpoints": [], "passed": False}
    captures = []

    def seen(pattern, count=1, timeout=25):
        deadline = time.monotonic() + timeout
        while process.poll() is None and time.monotonic() < deadline:
            output = log.read_text(encoding="utf-8")
            if output.count(pattern) >= count:
                return output
            time.sleep(.03)
        raise AssertionError(f"Missing game response {pattern!r} ({count}): {log}")

    def see_page(page):
        output = seen("FDPS opening dialogue ", page, timeout=45)
        assert output.count("FDPS opening dialogue ") == page, page

    def stable(name, seconds=1.35, *, page=0, response=None):
        expected = reference_rgb(frames[name])
        record = {}
        after_ms = 0
        transition_ms = 14000 if page else 3000
        frame_limit = 600
        if page:
            # sub_203D0 等待最多 100 帧。相邻动态图块跨拍时，完整画面可能在首秒以后才再次出现。
            seconds = max(seconds, 3.8)
        if page == 41:
            # 原版第 40 页确认后还要播放三段 SAF，下一页约 32 秒后出现。
            transition_ms, frame_limit = 40000, 3600
        with capture_series(controls, name, record, size=SIZE, interval_ms=12,
                            max_ms=transition_ms + int(1000 * seconds), frame_limit=frame_limit) as folder:
            if page or response:
                controls.key("ENTER", fast=True)
                delivery = controls.trace[-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                after_ms = delivery["down_tick_ms"]
                if page:
                    see_page(page)
                else:
                    seen(response)
            options = frame_options.get(name, ())
            if name in phases:
                matched = match_recorded_frame(folder, after_ms, phases[name], page_recording)
                match = {"file": matched["candidate"], "native": matched["native"]}
            else:
                match = wait_for_wgc_frame(folder, expected, seconds, after_ms=after_ms, additional=options)
        captures.append((name, folder, record, after_ms, match))

    try:
        with running([str(app), "--config", str(config)], work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            intro_keys = len(report["keys"])
            seen("FDPS CD source CD1/02 ")
            stable("title")
            for key in ("DOWN", "DOWN", "ENTER"):
                controls.key(key, fast=True)
            seen("FDPS first field ready")
            stable("last-strike-field")
            for response in ("FDPS field movement ready at (16,16)", "FDPS field unit menu ready choice=0"):
                controls.key("ENTER", fast=True)
                seen(response)
            # 先确认采集就绪，再送出攻击命令，纳入选敌的第一帧。
            stable("last-strike-target", 4.65, response="FDPS field target ready at (16,15)")
            fight = report["fight"] = {}
            first_page = reference_rgb(frames["first-win-1"])
            with capture_series(controls, "last-strike-animation", fight, size=SIZE, interval_ms=8,
                                max_ms=30000) as folder:
                controls.key("ENTER", fast=True)
                delivery = controls.trace[-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(fight["ready"]["hwnd"], 16)
                seen("FDPS field units removed: 1", timeout=15)
                victory = "FDPS field victory ICONANI.VFS/WIN00.DAT roster=1 spell=1 experience=75"
                report["victory_wait"] = verify_victory_wait(seen(victory), victory)
                see_page(1)
                first_match = wait_for_wgc_frame(folder, first_page, 2.05, after_ms=delivery["down_tick_ms"])
            captures.extend((("last-strike-animation", folder, fight, delivery["down_tick_ms"], None),
                             ("first-win-1", folder, fight, delivery["down_tick_ms"], first_match)))
            for page in range(2, 62):
                # 采集就绪后再翻页，纳入文字提交与翻页箭头的前几帧。
                stable(f"first-win-{page}", 2.05, page=page)
            controls.key("ENTER", fast=True)
            seen("FDPS village VILLAGE.CEL selection=0")
            # 村庄小像和水池调色分别为 20、15 步，联合循环为 60 步。
            stable("between-stage-village", 2.55)
            for selection in (1, 2, 3):
                controls.key("RIGHT", fast=True)
                seen(f"FDPS village selection={selection}")
            controls.key("ENTER", fast=True)
            seen("FDPS item shop ITEM.CEL selection=0")
            stable("shop-menu")
            controls.key("ESC", fast=True)
            seen("FDPS village VILLAGE.CEL selection=3")
            for selection in (2, 1, 0):
                controls.key("LEFT", fast=True)
                seen(f"FDPS village selection={selection}", count=2 if selection else 1)
            stable("depart-second", 2.55)
            # 第二关首句的首张翻页箭头也要从出发按键前开始采集。
            stable("second-entry-page-one", page=62)
            seen("FDPS chapter entry ICONANI.VFS/ICON01.DAT")
            output = log.read_text(encoding="utf-8")
            played = [(int(number), Path(path).resolve(strict=True)) for number, path in
                      re.findall(r"FDPS CD source CD1/(\d{2}) (.+)", output)]
            assert played == [(track, music[track].resolve(strict=True)) for track in tracks], played
            report["music"] = [dict(disc=1, track=track, path=str(path)) for track, path in played]
            effects = ("FDPS field attack source FIGACT.VFS/ACT000.SAF sample 0",
                       "FDPS field SFX MISC.VFS/BASEANI.VFS/EXPLO.SAF frame=2")
            assert all(output.count(effect) == 1 for effect in effects), effects
            report["effects"] = list(effects)
            # 原版在取证后额外确认第二关首句，窗口对照在相同检查点结束。
            assert [row["key"] for row in report["keys"][intro_keys:]] == [row["key"] for row in original["inputs"][:-1]]
            assert "HP=56/1->56/0 exp=75" in output and save.read_bytes() == initial
        verify(sources)
        assert {name for name, *_ in captures} == set(frames)
        # 对照失败帧并清理成功帧的磁盘操作放到退出后，避免等待时游戏自动翻页。
        passed_series, failed_series = {}, set()
        for name, folder, record, after_ms, match in captures:
            paths = [folder / match["file"]] if match else [
                folder / row["file"] for row in record["frames"] if row["arrival_tick_ms"] >= after_ms]
            reference = frames[name]
            if match and "native" in match:
                reference = page_recording / match["native"]
                with Image.open(reference) as shot:
                    expected = shot.convert("RGB")
            else:
                expected = reference_rgb(reference)
            if compare_checkpoint(name, reference, expected, work / f"{name}.png", paths, report,
                                  variants=frame_options.get(name, ()), phase_key="hud_phase"):
                passed_series[folder] = record["frames"]
                checkpoint = report["checkpoints"][-1]
                if name in dialogue_samples:
                    checkpoint["reference"] = dialogue_samples[name][checkpoint.pop("hud_phase")].name
                elif (target_frame and name == "last-strike-target" and
                        checkpoint["hud_phase"] == len(frame_options[name]) - 1):
                    del checkpoint["hud_phase"]
                    checkpoint["reference"] = target_frame.relative_to(recording).as_posix()
                elif match and "native" in match:
                    checkpoint["reference"] = str(reference)
            else:
                failed_series.add(folder)
        for folder, rows in passed_series.items():
            if folder not in failed_series:
                for row in rows:
                    (folder / row["file"]).unlink()
        failed = [row["name"] for row in report["checkpoints"] if row["different_pixels"]]
        print(f"First victory and second opening: {len(frames) - len(failed)}/{len(frames)} exact 640x400 WGC "
              f"checkpoints, {len(tracks)} CD sources, {len(effects)} effect sources and {len(initial)} unchanged save bytes.",
              flush=True)
        assert not failed, failed
        report["passed"] = True
    finally:
        if save.is_file() and save.read_bytes() == initial:
            save.unlink()
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
