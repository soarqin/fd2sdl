"""从第 27 关战场打开设置或信息页，核对原版窗口、存档和播放源。"""
import argparse
import json
from pathlib import Path
import re
from struct import unpack_from
import tempfile

from PIL import Image
from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_reference_stage1_window import played_tracks, resumed_battle
from fdps_reference_field_item_window import wait_for_terrain_color
from fdps_reference_inventory_window import terrain_sample
from fdps_window_support import capture_series, match_recorded_frame, reference_entries
from original_resources import verify


def information_motion(work, recording, native, report, install, opening_step=None):
    # 只取实窗内面板的 RGB。按原程序绘制顺序覆盖相交部分，另由整窗检查核对地图。
    source_path = next(iter(native["states"]["information"].values()))
    with Image.open(recording / source_path) as opened:
        source = opened.convert("RGB")
    exe = (install / "FDPS.EXE").read_bytes()
    pieces = [(125, 156, 71, 16), (56, 139, 209, 16), (56, 56, 209, 82), (111, 39, 99, 16)]

    def observed(files, templates):
        result = {}
        for path in files:
            with Image.open(path) as image:
                assert image.size == source.size == (640, 400)
                rgb = image.convert("RGB")
            for i in range(max(result, default=-1) + 1, len(templates)):
                box, content, mask, pixels = templates[i]
                if Image.composite(rgb.crop(box), content, mask).tobytes() == pixels:
                    result[i] = path.name
                    break
        return result

    for labels, va, count in ((("information", "reopened"), 0x1485c, 19), (("escape", "space"), 0x149cc, 13)):
        if opening_step is not None and labels[0] != "information":
            break
        ys = [unpack_from(f"<{count}i", exe, va - 0xe00 + i * 4 * count) for i in range(4)]
        templates = []
        for step in range(count):
            content, mask = Image.new("RGB", source.size), Image.new("L", source.size)
            for (x, src, width, height), offsets in zip(pieces, ys):
                y = offsets[step]
                first, end = max(y, 4), min(y + height, 196)
                if first >= end:
                    continue
                dst = (2*x, 2*first, 2*(x+width), 2*end)
                area = (dst[0], 2*(src+first-y), dst[2], 2*(src+end-y))
                content.paste(source.crop(area), dst)
                mask.paste(255, dst)
            box = mask.getbbox()
            content = content.crop(box)
            templates.append((box, content, mask.crop(box), content.tobytes()))
        common = set()
        for name in labels:
            folder = work / (name + "-series")
            dos = observed(sorted(recording / p for p in native["motion_frames"][name].values()), templates)
            sdl = observed(sorted(folder.glob("frame*.png")), templates)
            common.update(dos.keys() & sdl.keys())
            report.setdefault("motion", {})[name] = {"dosbox": dos, "sdl": sdl}
        if opening_step is not None:
            point = f"information-opening-step-{opening_step}"
            if opening_step not in common:
                report["missing"].append(point)
                return
            name = next(name for name in labels if all(opening_step in steps for steps in report["motion"][name].values()))
            report["checkpoint_matches"][point] = {"series": name + "-series", "candidate": report["motion"][name]["sdl"][opening_step],
                                                    "original": report["motion"][name]["dosbox"][opening_step]}
            return
        assert common == set(range(count)), (labels, "missing original motion steps", set(range(count)) - common)
        for name in labels:
            folder = work / (name + "-series")
            keep = {*report["motion"][name]["sdl"].values(), report["matches"][name]["candidate"]}
            for path in folder.glob("frame*.png"):
                if path.name not in keep and path.resolve(strict=True).parent == folder:
                    path.unlink()
        print(f"{count} ordered {labels[0]} steps match the original window captures", flush=True)


def run(panel, app, driver, artifacts, install, cd1, cd2, fixture, recording, opening_step=None):
    assert opening_step is None or panel == "information"
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts/runs").resolve(strict=True))
    assert all(not artifacts.is_relative_to(p) for p in (install, cd1, cd2, fixture.parent, recording))
    native = json.loads((recording / "report.json").read_bytes())
    assert panel in ("settings", "information") and native["case"] == "field-" + panel
    assert native["passed"] and native["fixture"]["sha256"] == fact(fixture)["sha256"]
    assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in native["captures"].values())
    files = ["dosbox.log", "report.json"]
    if panel == "settings":
        files.append("settings.SAV")
    else:
        files.extend(p for group in native["motion_frames"].values() for p in group.values())
    inputs = reference_entries(recording, [recording / n for n in files] +
                               [recording / p for group in native["states"].values() for p in group.values()])
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs += [(install / n, row) for n, row in identity["installation"].items() if n.upper() != "FDE.SAV"]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1, cd2), 1)]
    verify(inputs)
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=panel + "-", dir=artifacts)).resolve(strict=True)
    report = {"passed": False, "captures": {}, "keys": [], "processes": [], "matches": {}, "app": fact(app), "driver": fact(driver)}
    if opening_step is not None:
        report.update(requested_checkpoints=[f"information-opening-step-{opening_step}"], missing=[], checkpoint_matches={}, focused_passed=False)
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report, trace=panel == "information") as (controls, press, wait_for, log, save):
            def checkpoint(name, key, marker):
                if opening_step is not None and name not in ("information", "reopened"):
                    return press(key, "FDPS field " + marker)
                cap = report["captures"][name] = {}
                with capture_series(controls, name, cap, size=(640, 400), interval_ms=8 if opening_step is not None else 20,
                                    max_ms=16000, frame_limit=850) as folder:
                    if name in ("information", "reopened"):
                        # sub_17CA0 保留收菜单时的地形色，在真实菜单等到原版录制的色带后送键。
                        colors = {terrain_sample(recording / p) for p in native["states"][name].values()}
                        assert len(colors) == 1
                        with controls.pulse_session():
                            wait_for_terrain_color(folder, terrain_sample, colors.pop())
                            press(key, "FDPS field " + marker)
                    else:
                        press(key, "FDPS field " + marker)
                    delivery = controls.trace[-1]["delivery"]
                    assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                    if opening_step is None:
                        match = match_recorded_frame(folder, delivery["up_tick_ms"], native["states"][name], recording)
                assert cap["summary"]["backend"] == "WGC-HWND-session"
                if opening_step is not None:
                    return
                report["matches"][name] = match
                if name not in native.get("motion_frames", {}):
                    for path in folder.glob("frame*.png"):
                        if path.name != match["candidate"] and path.resolve(strict=True).parent == folder:
                            path.unlink()
                print(name, match["rgb_sha256"], flush=True)

            checkpoint("battle-menu", "ENTER", "system menu ready choice=0")
            if panel == "information":
                before = fact(save)
                checkpoint("system-menu", "ENTER", "save menu ready choice=0")
                checkpoint("information", "ENTER", "information ready")
                if opening_step is not None:
                    information_motion(work, recording, native, report, install, opening_step)
                if opening_step is None or report["missing"]:
                    checkpoint("escape", "ESC", "information closed")
                    checkpoint("battle-again", "ENTER", "system menu ready choice=0")
                    checkpoint("system-again", "ENTER", "save menu ready choice=0")
                    checkpoint("reopened", "ENTER", "information ready")
                    checkpoint("space", "SPACE", "information closed")
                    if opening_step is not None:
                        report["missing"].clear()
                else:
                    checkpoint("escape", "ESC", "information closed")
                assert fact(save) == before and save.read_bytes() == fixture.read_bytes()
                if opening_step is None or "reopened" in report["captures"]:
                    information_motion(work, recording, native, report, install, opening_step)
                expected_tracks = [2, 5]
            else:
                press("RIGHT", "FDPS field menu choice=2")
                checkpoint("settings-open", "ENTER", "settings menu ready choice=0")
                for name, key, slot, value in (("music-off", None, 0, 0), ("sound-off", "LEFT", 1, 0),
                                               ("animations-off", "RIGHT", 2, 0), ("terrain-off", "DOWN", 3, 0),
                                               ("music-on", "UP", 0, 1)):
                    if key:
                        press(key, f"FDPS field menu choice={slot}")
                    checkpoint(name, "ENTER", f"settings menu ready choice={slot}")
                    assert f"FDPS field setting choice={slot} value={value}" in log.read_text(encoding="utf-8")
                checkpoint("settings-back", "ESC", "system menu ready choice=2")
                press("UP", "FDPS field menu choice=0")
                checkpoint("save-menu", "ENTER", "save menu ready choice=0 disabled=0")
                press("LEFT", "FDPS field menu choice=1")
                press("ENTER", "FDPS field question fragment=499")
                press("ENTER", "FDPS field active save written")
                expected, actual = decode_save(recording / "settings.SAV"), decode_save(save)
                assert actual == expected
                report["options"] = list(actual[0x30d1:0x30d5])
                expected_tracks = [2, 5, 5]
            content = log.read_text(encoding="utf-8")
            tracks = played_tracks(content, cd1, cd2, 2)
            dos_tracks = [int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", (recording / "dosbox.log").read_text(errors="replace"))]
            assert tracks == expected_tracks and dos_tracks[:len(tracks)] == tracks and all(t == 5 for t in dos_tracks[len(tracks):])
            report.update(saved=fact(save), tracks=tracks, dosbox_tracks=dos_tracks)
        verify(inputs)
        if opening_step is not None:
            report["focused_passed"] = not report["missing"]
            assert report["focused_passed"], report["missing"]
            frame = report["checkpoint_matches"][f"information-opening-step-{opening_step}"]
            for name in report["captures"]:
                folder = (work / (name + "-series")).resolve(strict=True)
                assert folder.parent == work
                for path in folder.glob("frame*.png"):
                    if (folder.name, path.name) != (frame["series"], frame["candidate"]) and path.resolve(strict=True).parent == folder:
                        path.unlink()
            print(f"Original information opening step {opening_step} matches the Windows panel", flush=True)
            return
        report["passed"] = True
        print(f"{len(report['matches'])} complete window frames, all {report['saved']['size']} saved bytes and music sources match")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("panel", choices=("settings", "information"))
    parser.add_argument("paths", nargs=8, type=Path)
    parser.add_argument("--opening-step", type=int, choices=range(19))
    options = parser.parse_args()
    run(options.panel, *(path.resolve() for path in options.paths), opening_step=options.opening_step)
