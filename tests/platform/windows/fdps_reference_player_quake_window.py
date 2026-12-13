"""用原版第 27 关队员 5 的存档核对地震选格、取消和范围确认。"""
import json
from collections import deque
from hashlib import sha256
from pathlib import Path
import re
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps_record_dialogue_pages import captured_frames
from fdps_reference_field_item_window import wait_for_terrain_color
from fdps_reference_stage1_window import played_tracks, resumed_battle
from fdps_reference_stage17_window import saf_sample_frames
from fdps_window_support import capture_series, match_recorded_frame, reference_entries
from original_resources import verify


def match_film(recording, native, folder, after):
    # 原版片尾清屏后第一档白光为 50/63；此前的画面包括地图混色和黑底片段。
    refs = native["states"]["frames"]["cast"]
    clip = {}
    # 镜头中央的空地不含小像。第一轮陨石在这里叠入地图，直到全屏灰白。
    ground = (200, 140, 352, 240)
    blend = {}
    first_cycle = False
    in_film = False
    for digest, name in sorted(refs.items(), key=lambda item: item[1]):
        with Image.open(recording / name) as shot:
            view = shot.convert("RGB")
            if view.getpixel((0, 0)) == (231,170,101):
                clip.clear()
                blend.clear()
                first_cycle = True
                in_film = True
                continue
            if not in_film:
                continue
            r, g, b = view.getpixel((0, 0))
            if r == g == b and r >= 100:
                first_cycle = False
            if first_cycle:
                blend[sha256(view.crop(ground).tobytes()).hexdigest()] = name
            if view.getextrema() == ((203,203),) * 3:
                fade = digest
                break
            clip[digest] = name
    else:
        raise AssertionError("Original full-screen film did not return through its white palette")
    matches, blended = [], []
    with (folder / "frames.jsonl").open("rb") as index:
        for line in index:
            row = json.loads(line)
            if row["arrival_tick_ms"] < after:
                continue
            with Image.open(folder / row["file"]) as shot:
                assert shot.size == (640,400)
                view = shot.convert("RGB")
                pixels = view.tobytes()
                area = view.crop(ground).tobytes()
            crop = sha256(area).hexdigest()
            if crop in blend and (not blended or blend[crop] > blended[-1]["native"]):
                with Image.open(recording / blend[crop]) as original:
                    assert original.convert("RGB").crop(ground).tobytes() == area
                blended.append({"candidate": row["file"], "native": blend[crop], "crop_rgb_sha256": crop})
            digest = sha256(pixels).hexdigest()
            if digest == fade or (digest in clip and (not matches or clip[digest] > matches[-1]["native"])):
                with Image.open(recording / refs[digest]) as original:
                    assert original.convert("RGB").tobytes() == pixels
                matches.append({"candidate": row["file"], "native": refs[digest], "rgb_sha256": digest})
                if digest == fade:
                    break
    assert len(matches) >= 9 and matches[-1]["rgb_sha256"] == fade, ("Original film and white palette", matches)
    assert len(blended) >= 6, ("Original blend over the frozen field", blended)
    return {"windows": matches, "blended_ground": blended, "ground_rect": ground}


def run(app, driver, artifacts, install, cd1, cd2, recording):
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts/runs").resolve(strict=True))
    timing = recording.with_name(recording.name + "-timing")
    if (timing / "SHA256SUMS").is_file():
        for name in ("fixture.sav", "AFTER-ACTORS.BIN"):
            assert (timing / name).read_bytes() == (recording / name).read_bytes()
        recording = timing
    native = json.loads((recording / "report.json").read_bytes())
    spell = native["states"]["spell"]
    assert native["passed"] and native["case"] == {10: "field-player-quake", 11: "field-player-quake11"}[spell]
    assert all(c["summary"]["backend"] == "WGC-HWND-session" for c in native["captures"].values())
    fixture = recording / "fixture.sav"
    frames = native["states"]["frames"]
    names = ["report.json", "fixture.sav", "AFTER-ACTORS.BIN", "dosbox.log",
             *(p for group in frames.values() for p in group.values())]
    inputs = reference_entries(recording, [recording / n for n in names])
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs += [(install / n, row) for n, row in identity["installation"].items() if n.upper() != "FDE.SAV"]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1, cd2), 1)]
    verify(inputs)
    # 闪光将零号 DAC 设为 (57,42,25)，不可能与施法前的选格画面相同。
    flash = {}
    for digest, path in frames["cast"].items():
        with Image.open(recording / path) as image:
            if image.convert("RGB").getpixel((0, 0)) == (231,170,101):
                flash[digest] = path
    assert flash
    down = native["keys"][-1]["delivery"]["down_tick_ms"]
    stored = set(frames["cast"].values())
    before = [row for row in native["captures"]["cast"]["frames"] if row["arrival_tick_ms"] <= down
              and "cast/" + row["file"] in stored]
    assert before
    def cast_phase(view):
        # 取水色、范围外敌人的待机动作、定身单位每刻左右摆动的护甲像素。
        return view.getpixel((24,370)), view.crop((64,196,88,216)).tobytes(), view.getpixel((460,250))

    # 从按键前最后一次水色切换对齐，保留中间的每个刷新和实际定身摆动方向。
    phases = []
    last = before[-1]["index"] + 1
    for row in reversed(before):
        if row["index"] + 1 != last:
            break
        with Image.open(recording / "cast" / row["file"]) as shot:
            phases.append(cast_phase(shot.convert("RGB")))
        if phases[-1][0] != phases[0][0]:
            break
        last = row["index"]
    phases.reverse()

    def wait_for_cast(folder):
        seen = deque(maxlen=len(phases))
        visits = best = 0
        previous_water = None
        with (folder / "frames.jsonl").open("rb") as index:
            for row, view, _ in captured_frames(folder, index, 0, time.monotonic() + 24):
                current = cast_phase(view)
                seen.append(current)
                if current[0] == phases[-1][0] and current[0] != previous_water:
                    visits += 1
                previous_water = current[0]
                if current[0] != phases[-1][0]:
                    continue
                matched = 0
                for actual, expected in zip(reversed(seen), reversed(phases)):
                    if actual != expected:
                        break
                    matched += 1
                best = max(best, matched)
                # 多次回到相同水色后，按实际可到达的姿态送键，仍须整窗匹配原版闪光。
                near = spell == 11 and matched >= max(1, len(phases) - 1)
                if matched == len(phases) or near or (visits >= 3 and matched == best):
                    return {"candidate": row["file"], "reference": "cast/" + before[-1]["file"],
                            "matched_input_frames": matched, "reference_input_frames": len(phases)}
        raise AssertionError("The field did not return to the recorded water color")

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="player-quake-", dir=artifacts)).resolve(strict=True)
    report = {"passed": False, "reference": str(recording), "captures": {}, "matches": {}, "keys": [], "processes": [],
              "app": fact(app), "driver": fact(driver)}
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report) as (controls, press, wait_for, log, save):
            def water(path, x):
                with Image.open(path) as shot:
                    return shot.convert("RGB").getpixel((x,370))

            def checkpoint(name, key, marker, refs, trigger=None, water_x=72):
                cap = report["captures"][name] = {}
                with capture_series(controls, name, cap, size=(640,400), interval_ms=16, max_ms=32000, frame_limit=1600) as folder:
                    if trigger is not None:
                        wait_for_terrain_color(folder, lambda path: water(path, water_x), trigger)
                    elif name == "flash":
                        report["cast_input"] = wait_for_cast(folder)
                    after = press(key, marker)
                    assert int(controls.trace[-1]["delivery"]["hwnd"],16) == int(cap["ready"]["hwnd"],16)
                    if trigger is not None:
                        time.sleep(1.3)
                    elif name != "flash" or spell != 11:
                        match = match_recorded_frame(folder, after, refs, recording)
                film_kept = set()
                if name == "flash" and spell == 11:
                    film = report["matches"]["film"] = match_film(recording, native, folder, after)
                    film_kept = {m["candidate"] for m in film["windows"] + film["blended_ground"]}
                    match = match_recorded_frame(folder, after, refs, recording, finished=True)
                    assert match, (name, folder)
                color = None
                keep = None
                if trigger is not None:
                    last = cap["frames"][-1]["file"]
                    observed = water(folder / last, 24)
                    match = match_recorded_frame(folder, after, refs, recording, finished=True) if observed == desired else None
                    if match is None:
                        # 菜单冻结水色和动画地砖的时刻彼此独立，同一水色仍须实窗完全一致。
                        color, keep = observed, last
                if keep is None:
                    report["matches"][name] = match
                    keep = match["candidate"]
                for file in folder.glob("frame*.png"):
                    if file.name not in film_kept and file.name != keep and file.name != report.get("cast_input", {}).get("candidate") and file.resolve(strict=True).parent == folder:
                        file.unlink()
                return color

            for x in range(11,14):
                press("RIGHT", f"FDPS field cursor ({x},18)")
            for key, marker in (("ENTER","movement ready at"), ("ENTER","unit menu ready"), ("LEFT","menu choice=1"),
                                ("ENTER","spells ready count=5 selected=8"), ("DOWN","spell selected id=9"), ("DOWN","spell selected id=10")):
                press(key, "FDPS field " + marker)
            if spell == 11:
                press("DOWN", "FDPS field spell selected id=11")
            aim = "FDPS field spell target ready at (13,18)"
            checkpoint("aim", "ENTER", aim, frames["aim"])
            colors = list(dict.fromkeys(water(recording / f, 72) for f in sorted(frames["aim"].values())))
            desired, = {water(recording / f, 24) for f in frames["cancel"].values()}
            target = trigger = colors.index(desired)
            for attempt in range(len(colors)):
                for x in range(12,native["states"]["rejected"]["cursor"][0]-1,-1):
                    press("LEFT", f"FDPS field target cursor ({x},18)")
                controls.key("ENTER")
                observed = checkpoint(f"cancel-{attempt}", "ESC", f"FDPS field spells ready count=5 selected={spell}",
                                      frames["cancel"], colors[trigger], 24 if attempt and spell == 10 else 72)
                if observed is None:
                    break
                trigger = (trigger + target - colors.index(observed)) % len(colors)
                press("ENTER", aim)
            else:
                raise AssertionError("The spell list did not freeze at the recorded terrain phase")
            assert f"FDPS original map spell id={spell}" not in log.read_text(encoding="utf-8")
            press("ENTER", aim)
            for x in range(12,8,-1):
                press("LEFT", f"FDPS field target cursor ({x},18)")
            checkpoint("flash", "ENTER", "FDPS field spell committed", flash)
            content = log.read_text(encoding="utf-8")
            assert content.count("FDPS field earthquake source MISC.VFS/EARQU.WAV") == 1
            slots = [16,17,18,44] if spell == 11 else [18,44]
            assert re.findall(rf"FDPS map spell result id={spell} target=(\d+) hp=(\d+) mp=0", content) == [(str(slot),"625") for slot in slots]
            if spell == 11:
                assert "FDPS field earthquake film MISC.VFS/MAG11.SAF frames=22 blend=31" in content
                assert "FDPS field earthquake film finished draws=44" in content
            assert re.findall(r"FDPS field earthquake frame=(\d+) dx=", content) == [str(n) for n in range(1,26)]
            source = "MISC.VFS/EMG10.SAF"
            saf = dict(iter_resources(install / "MISC.VFS", ".SAF"))[source]
            assert re.findall(r"FDPS field SFX (\S+) frame=(\d+)", content) == [(source, str(i)) for i, _ in saf_sample_frames(saf)]
            original = [int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", (recording / "dosbox.log").read_text(errors="replace"))]
            assert played_tracks(content, cd1, cd2, 2) == original and save.read_bytes() == fixture.read_bytes()
            report["tracks"] = original
        verify(inputs)
        report["passed"] = True
        print("Player earthquake aim, cancellation and casting flash match complete original windows.")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(value).resolve() for value in sys.argv[1:]))
