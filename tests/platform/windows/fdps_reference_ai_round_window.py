"""核对敌军回合、返回玩家战场及系统菜单写出的完整存档。"""
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import unpack_from
import subprocess
import sys
import tempfile

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps_reference_art_phases import map_tiles
from fdps_reference_cel import cel_frame
from fdps_reference_field_item_window import quake_advance, quake_draw
from fdps_reference_party_spell_window import check_backdrop_samples
from fdps_reference_stage1_window import played_tracks, resumed_battle
from fdps_reference_stage17_window import saf_sample_frames
from fdps_window_support import capture_series, match_recorded_frame, reference_entries
from original_resources import verify


def chest_frames(install, recording, native):
    cel, tile_at = map_tiles(install, 19)
    dac = dict(iter_resources(install / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    palette = bytes((v << 2) | (v >> 4) for v in dac)
    # 镜头在 (16,0)。箱子上方的地形不能移位，移动后南邻格露出，箱子处被单位遮住。
    regions = []
    for x, y in ((20,1), (21,3), (21,2)):
        tile = cel_frame(cel, tile_at(x, y)).convert("L")
        tile.putpalette(palette)
        u, v = 4 + 24*(x-16), 4 + 24*y
        regions.append(((u,v,u+24,v+24), tile.convert("RGB").tobytes()))
    selected = {}
    for digest, path in native["states"]["frames"].items():
        with Image.open(recording / path) as image:
            assert image.size == (640, 400)
            frame = image.convert("RGB").resize((320, 200), Image.Resampling.NEAREST)
            matches = [frame.crop(box).tobytes() == pixels for box, pixels in regions]
            if matches == [True, True, False]:
                selected[digest] = path
    assert selected, "Original recording has no full frame with the thief at the chest"
    return selected


def mode11_frames(recording, native, revival):
    # 固定输入档的镜头中，按目标格的特效颜色定位原版帧。实际匹配仍核对整个窗口。
    groups = {}
    revival_frames = [{} for _ in range(4)]
    previous = False
    phase = 0
    for digest, name in sorted(native["states"]["frames"].items(), key=lambda item: item[1]):
        with Image.open(recording / name) as source:
            frame = source.convert("RGB")
            if revival:
                r, g, b = frame.getpixel((0, 0))
                flashing = r == g == b and r > 0
                if flashing and not previous:
                    phase += 1
                previous = flashing
                if not 1 <= phase <= 4 or flashing:
                    continue
                x = 78 if phase <= 2 else 462
                mask = bytes(r > 145 and g > 145 and b > 170 and abs(r-g) < 21
                             for r, g, b in frame.crop((x-28, 288, x+28, 336)).getdata())
                if any(mask):
                    revival_frames[phase-1][digest] = (name, mask)
            else:
                colors = frame.crop((216,104,326,218)).getcolors(16384)
                burning = sum(n for n, (r,g,b) in colors if r >= 176 and g < 160 and b < 85) > 900
                if burning and not previous:
                    phase += 1
                previous = burning
                if burning and phase <= 2:
                    groups.setdefault(("spell", "defeat")[phase-1], {})[digest] = name
    if revival:
        # 目标格下半部避开小像。四次闪白后重复出现的形状属于同一段 SAF 特效。
        common = set.intersection(*({mask for _, mask in frames.values()} for frames in revival_frames))
        assert common, "Original revival recording has no common effect shapes"
        groups = {f"revived-{slot}": {digest: name for digest, (name, mask) in frames.items() if mask in common}
                  for slot, frames in enumerate(revival_frames, 13)}
    assert len(groups) == (4 if revival else 2), ("Original action phases", list(groups))
    return groups


def spell13_frames(recording, native):
    duel = native["states"]["animation"]
    labels = ("caster", "first-target", "second-target") if duel else ("rising", "peak", "fading")
    groups = {name: {} for name in labels}
    for digest, path in sorted(native["states"]["frames"].items(), key=lambda item: item[1]):
        with Image.open(recording / path) as src:
            assert src.size == (640, 400)
            view = src.convert("RGB").resize((320, 200), Image.Resampling.NEAREST)
        if duel:
            # 施法者出场、第一名受术者与换人后的全幅紫色特效，分别在原版画面两侧识别。
            def purple(box):
                return sum(n for n,(r,g,b) in view.crop(box).getcolors(32768)
                           if min(r,b) > 85 and 10*min(r,b) > 13*g)
            left, right = purple((45,0,180,130)), purple((180,25,314,174))
            if not groups["first-target"] and 750 < left < 1250 and right == 0:
                label = "caster"
            elif groups["caster"] and not groups["second-target"] and left < 1500 and right > 1700:
                label = "first-target"
            elif groups["first-target"] and left > 3000 and right > 3000:
                label = "second-target"
            elif groups["second-target"] and right < 2000:
                break
            else:
                continue
        else:
            # 两个格子一起显出骷髅，达到最亮一段后逐渐隐去。
            white = sum(n for n,color in view.crop((148,124,244,192)).getcolors(32768) if min(color) > 150)
            if not groups["peak"] and 1000 < white < 1700:
                label = "rising"
            elif groups["rising"] and not groups["fading"] and white > 1800:
                label = "peak"
            elif groups["peak"] and 500 < white < 1000:
                label = "fading"
            elif groups["fading"] and white < 400:
                break
            else:
                continue
        groups[label][digest] = path
    assert all(groups.values()), {label: len(group) for label,group in groups.items()}
    return groups


def player_frames(recording, native):
    # 原版只保留每种整窗首次出现的 PNG。由最终玩家画面逆查连续带同一地形文字的画面，
    # 避免等键超过一轮动画后丢掉所有较早出现的小像相位。逐像素验收仍使用整窗。
    label = (8, 368, 70, 382)
    with Image.open(recording / "player-field.png") as final:
        hud = final.convert("RGB").crop(label).tobytes()
        selected = {sha256(final.convert("RGB").tobytes()).hexdigest(): "player-field.png"}
    for digest, name in sorted(native["states"]["frames"].items(), key=lambda pair: pair[1], reverse=True):
        with Image.open(recording / name) as frame:
            if frame.convert("RGB").crop(label).tobytes() != hud:
                break
        selected[digest] = name
    return selected


def camera_offsets(paths, atlas, box):
    offsets = []
    for path in paths:
        with Image.open(path) as image:
            position = atlas.get(image.convert("RGB").crop(box).tobytes())
        if position not in (None, (0, 0)) and (not offsets or position != offsets[-1]):
            offsets.append(position)
    assert len(offsets) > 1, ("Earthquake camera movement", offsets)
    return offsets


def contains_offsets(expected, captured):
    sequence = iter(expected)
    return all(any(offset == actual for offset in sequence) for actual in captured)


def quake_frames(recording, native, report):
    # 土黄色的零号 DAC 标记起手。用不含小像的墙砖识别镜头偏移，同时在两个目标格辨认 EMG10。
    groups = {key: {} for key in ("flash", "shake", "rocks")}
    box = (32, 52, 94, 90)
    atlas = {}
    for digest, name in sorted(native["states"]["frames"].items(), key=lambda item: item[1]):
        with Image.open(recording / name) as source:
            frame = source.convert("RGB")
            if frame.getpixel((0, 0)) == (231, 170, 101):
                groups["flash"][digest] = name
                x, y, u, v = box
                atlas = {frame.crop((x+2*a, y+2*b, u+2*a, v+2*b)).tobytes(): (a, b)
                         for a in range(-2, 2) for b in range(-2, 2)}
                assert len(atlas) == 16
            elif atlas and not groups["rocks"] and atlas.get(frame.crop(box).tobytes()) not in (None, (0, 0)):
                groups["shake"][digest] = name
            elif groups["shake"]:
                def bright(region):
                    return sum(n for n, (r, g, b) in frame.crop(region).getcolors(32768) if r > 175 and g > 100 and b < 120)
                if bright((220,90,390,200)) > 900 and bright((288,285,348,385)) > 550:
                    groups["rocks"][digest] = name
    assert all(groups.values()), {key: len(value) for key, value in groups.items()}
    paths = sorted(name for name in native["states"]["frames"].values()
                   if max(groups["flash"].values()) < name < min(groups["rocks"].values()))
    offsets = camera_offsets((recording / name for name in paths), atlas, box)
    # 原版 WGC 只采集到部分绘制，保留与这些镜头偏移相符的全部起点。
    state = native["states"]["before"]["random_state"]
    end = native["states"]["after"]["random_state"]
    seeds = []
    for _ in range(4096):
        if state == end:
            break
        rng = state
        expected = []
        for _ in range(25):
            offset, rng = quake_draw(rng)
            expected.append(offset)
            rng = quake_advance(rng)
        if contains_offsets(expected, offsets):
            seeds.append(state)
        state = quake_advance(state)
    assert state == end and seeds, ("Original WGC positions and random state", offsets)
    report.update(native_camera_offsets=offsets, compatible_native_seeds=seeds)
    return groups, atlas, box


def check_revival_flashes(directory, matches):
    # 左上角的黑边也按原版整屏调色板变亮。以各受术者的 SAF 整帧为终点，查每次降亮的次序。
    first = 0
    sequence = []
    for slot in (13, 14, 15, 16):
        last = int(Path(matches[f"revived-{slot}"]["candidate"]).stem[5:])
        levels = []
        for index in range(first, last):
            with Image.open(directory / f"frame{index:05d}.png") as frame:
                r, g, b = frame.convert("RGB").getpixel((0, 0))
            if r == g == b and r > 0:
                levels.append(r)
        assert len(set(levels)) >= 4 and max(levels) >= 170 and levels == sorted(levels, reverse=True), (slot, levels)
        sequence.append(levels)
        first = last + 1
    return sequence


def run(app, driver, artifacts, install, cd1, cd2, recording):
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts/runs").resolve(strict=True))
    assert all(not artifacts.is_relative_to(p) for p in (install, cd1, cd2, recording))
    native = json.loads((recording / "report.json").read_bytes())
    case = native["case"]
    spell13 = case in ("field-ai-spell13-map", "field-ai-spell13-duel")
    room_spell = case in ("field-ai-mode11", "field-ai-mode11-right")
    combo = case == "field-ai-revival-combo"
    revival = combo or case == "field-ai-revival"
    assert spell13 or room_spell or revival or case in ("field-ai-chest", "field-ai-quake")
    assert native["passed"] and native["captures"]["round"]["summary"]["backend"] == "WGC-HWND-session"
    fixture = recording / "fixture.sav"
    states = native["states"]
    turn = states["settled"]["turn"]
    x, y = states["settled"]["cursor"]
    result = recording / f"round{turn}.SAV"
    saved_x, saved_y = decode_save(result)[0x30c8:0x30ca]
    save_key = {(0,0): None, (0,1): "DOWN", (1,0): "RIGHT", (0,-1): "UP", (-1,0): "LEFT"}[saved_x-x, saved_y-y]
    save_keys = ([save_key] if save_key else []) + ["ENTER","ENTER","LEFT","ENTER","ENTER"]
    assert [entry["key"] for entry in native["keys"][-len(save_keys):]] == save_keys
    quake = case == "field-ai-quake"
    disc = 1 if room_spell or quake else 2
    names = ["report.json", "fixture.sav", result.name, "player-field.png", "AFTER-ACTORS.BIN", "dosbox.log",
             *native["states"]["frames"].values()]
    inputs = reference_entries(recording, [recording / name for name in names])
    if quake:
        other = recording.with_name(recording.name + "-alternate")
        alternate = json.loads((other / "report.json").read_bytes())
        assert alternate["case"] == case and alternate["passed"] and alternate["captures"]["round"]["summary"]["backend"] == "WGC-HWND-session"
        assert alternate["states"]["fallen"] != states["fallen"] and (other / "fixture.sav").read_bytes() == fixture.read_bytes()
        assert alternate["states"]["settled"]["cursor"] == [x,y] and alternate["states"]["save_key"] == save_key
        other_names = ["report.json", "fixture.sav", result.name, "player-field.png", "AFTER-ACTORS.BIN", "dosbox.log",
                       *alternate["states"]["frames"].values()]
        inputs += reference_entries(other, [other / name for name in other_names])
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs += [(install / n, row) for n, row in identity["installation"].items() if n.upper() != "FDE.SAV"]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1, cd2), 1)]
    verify(inputs)
    chest = chest_frames(install, recording, native) if case == "field-ai-chest" else None
    if spell13:
        phases = spell13_frames(recording, native)
    elif case == "field-ai-mode11-right":
        # 右房的法术不同，按演出日志、音效、回场整帧和保存的单位表核对。
        phases = {}
    else:
        phases = {"chest": chest} if chest else {} if quake else mode11_frames(recording, native, revival)
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=case + "-", dir=artifacts)).resolve(strict=True)
    report = {"passed": False, "captures": {}, "matches": {}, "keys": [], "processes": [], "app": fact(app), "driver": fact(driver)}
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report, trace=spell13 or combo) as (controls, press, wait_for, log, save):
            press("ENTER", "FDPS field system menu ready")
            press("DOWN", "FDPS field menu choice=3")
            press("ENTER", "FDPS field question fragment=493")
            cap = report["captures"]["round"] = {}
            with capture_series(controls, "round", cap, size=(640, 400), interval_ms=14,
                                max_ms=90000 if combo else 55000, frame_limit=3500 if combo else 2000) as folder:
                if chest:
                    marker = "FDPS field AI opened chest=3 actor=11 at (21,2)"
                elif spell13:
                    marker = "FDPS field AI attack unit=12 landing=(12,15) target=1"
                elif room_spell or quake:
                    marker = "FDPS field AI continues after spell actor=9"
                else:
                    marker = "FDPS field AI revived actor=16"
                after = press("ENTER", marker, timeout=48)
                assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                wait_for(f"FDPS field round ready turn={turn} cursor=({x},{y})", timeout=55 if combo else 35)
                if quake:
                    content = log.read_text(encoding="utf-8")
                    victim, = re.findall(r"FDPS map spell result id=10 target=1 hp=([01]) mp=1355", content)
                    fallen = victim == "0"
                    if fallen != states["fallen"]:
                        recording, native = other, alternate
                        states = native["states"]
                        result = recording / result.name
                    assert states["fallen"] == fallen and "FDPS map spell result id=10 target=6 hp=526 mp=1355" in content
                    assert content.count("FDPS field earthquake source MISC.VFS/EARQU.WAV") == 1
                    draws = re.findall(r"FDPS field earthquake frame=(\d+) dx=(-?\d+) dy=(-?\d+) seed=(\d+)", content)
                    assert len(draws) == 25
                    for i, (n, dx, dy, seed) in enumerate(draws, 1):
                        assert int(n) == i and (int(dx), int(dy)) == quake_draw(int(seed))[0]
                    report.update(fallen=fallen, earthquake_draws=draws, reference=str(recording))
                    phases, atlas, box = quake_frames(recording, native, report)
                if not spell13 and not combo:
                    phases["player"] = player_frames(recording, native)
                if not combo:
                    for label, references in phases.items():
                        report["matches"][label] = match_recorded_frame(folder, after, references, recording)
                if quake:
                    first = report["matches"]["flash"]["candidate"]
                    last = report["matches"]["rocks"]["candidate"]
                    offsets = camera_offsets((path for path in sorted(folder.glob("frame*.png")) if first < path.name < last),
                                             atlas, box)
                    assert contains_offsets([(int(dx), int(dy)) for _, dx, dy, _ in draws], offsets)
                    report["camera_offsets"] = offsets
            observed = [hit["candidate"] for hit in report["matches"].values()]
            assert len(set(observed)) == len(observed) and observed == sorted(observed), observed
            if revival and not combo:
                report["flashes"] = check_revival_flashes(folder, report["matches"])
            if save_key:
                press(save_key, f"FDPS field cursor ({saved_x},{saved_y})")
            press("ENTER", "FDPS field system menu ready")
            press("ENTER", "FDPS field save menu ready choice=0")
            press("LEFT", "FDPS field menu choice=1")
            press("ENTER", "FDPS field question fragment=499")
            press("ENTER", "FDPS field active save written")
            if spell13:
                from importlib.util import find_spec
                python = [sys.executable] if find_spec("unicorn") else ["uv", "run", "--offline", "--no-project", "--with", "unicorn", "python"]
                checked = subprocess.run([*python, "-B", str(ROOT / "tools/ida/verify_fdps_spell13_round.py"),
                                          str(install), str(recording), str(work)], check=True, stdout=subprocess.PIPE, text=True, timeout=120)
                report["save_replay"] = checked.stdout.strip()
                print(report["save_replay"])
            elif not combo:
                assert save.read_bytes() == result.read_bytes(), (save, result)
            content = log.read_text(encoding="utf-8")
            if combo:
                report["saved"] = fact(save)
                sequence = [*(f"FDPS field AI revived actor={slot}" for slot in states["revived"]),
                            "FDPS original map spell id=13 source=MISC.VFS/EMG13.SAF targets=1",
                            f"FDPS field AI continues after spell actor={states['actor']}",
                            f"FDPS field AI attack unit={states['actor']} landing=(10,3) target={states['target']}"]
                assert all(content.count(line) == 1 for line in sequence), sequence
                assert [content.index(line) for line in sequence] == sorted(content.index(line) for line in sequence)
                original_save, candidate_save = decode_save(result), decode_save(save)
                diffs = [i for i, (a, b) in enumerate(zip(original_save[:-4], candidate_save[:-4], strict=True)) if a != b]
                spell_result, = re.findall(rf"FDPS map spell result id=13 target=4 hp=(\d+) mp={states['mp']} status=(\d+),(\d+),(\d+)", content)
                spell_hp, *status = map(int, spell_result)
                attack_end = content.index(f"FDPS field AI attack returns unit={states['actor']}")
                strikes = [int(damage) for damage in re.findall(r"FDPS field strike side=0 index=\d+ RNG=0x\w+ damage=(\d+)",
                                                               content[content.index(sequence[-1]):attack_end])]
                target = 0x12a3 + 4*80
                hp = int.from_bytes(candidate_save[target+64:target+66], "little")
                boss_hp = int.from_bytes(candidate_save[0x12a3+18*80+64:0x12a3+18*80+66], "little")
                saved_status = list(candidate_save[target+37:target+40])
                slot4 = {name: {"facing": payload[target+3],
                                "mp": int.from_bytes(payload[target+68:target+70], "little")}
                         for name, payload in (("original", original_save), ("candidate", candidate_save))}
                report.update(combo=sequence, save_differences=[hex(i) for i in diffs], spell_hp=spell_hp,
                              strikes=strikes, hp=hp, boss_hp=boss_hp, status=saved_status, slot4=slot4)
                assert strikes and saved_status == [max(0, tick-1) for tick in status]
                assert 0 < hp == spell_hp - sum(strikes) - (160 if status[0] else 0) < 1600
                assert 0 < boss_hp <= 24000
                # 两次实际运行的随机数可以给出 13 或 14。蓝色浮字保留未截断的回复值。
                starting_save = decode_save(fixture)
                previous_mp, maximum_mp = unpack_from("<HH", starting_save, target + 68)
                restored, = re.finditer(r"FDPS field round MP restored unit=4 amount=(\d+) mp=(\d+)", content)
                amount, restored_mp = map(int, restored.groups())
                popups = [tuple(map(int, m.groups())) for m in re.finditer(
                    r"FDPS field round MP popup unit=4 frame=(\d+) palette=(\d+) camera=\((\d+),(\d+)\)", content)]
                report["round_mp"] = {"initial": previous_mp, "amount": amount, "current": restored_mp,
                                      "frames": popups}
                assert amount in (13, 14) and restored_mp == min(maximum_mp, previous_mp + amount)
                assert slot4["candidate"]["mp"] == restored_mp
                camera = tuple(24 * n for n in states["after"]["camera"])
                assert [frame for frame, *_ in popups] == list(range(22)), popups
                assert {(x, y) for _, _, x, y in popups} == {camera}, popups
                assert len({palette for _, palette, _, _ in popups}) == 1, popups
                ready_x, ready_y = (24 * n for n in states["settled"]["camera"])
                ready = f"FDPS field round ready turn={turn} cursor=({x},{y}) camera=({ready_x},{ready_y})"
                assert attack_end < restored.start() < content.index(ready), restored.group()
                original_amount = states["after"]["glyphs"][-1] - 13 + 10
                assert original_amount in (13, 14) and slot4["original"]["mp"] == min(maximum_mp, previous_mp + original_amount)
                # sub_12E50 @0x12f13 只在简短演出前转动可反击的目标。落点 (10,3) 在队员 4 东边。
                original_locked, candidate_locked = states["status"][1], status[1]
                assert slot4["original"]["facing"] == (starting_save[target+3] if original_locked else 3)
                assert slot4["candidate"]["facing"] == (starting_save[target+3] if candidate_locked else 3)
                # 独立运行的法术状态、伤害和反击所得经验依各自随机数而异。
                actor = 0x12a3
                allowed = {actor + slot*80 + i for slot in (0, 4) for i in (37, 38, 39, 60, 64, 65)}
                allowed.update(actor + 18*80 + i for i in (64, 65))
                if bool(original_locked) != bool(candidate_locked):
                    allowed.add(target + 3)
                if original_amount != amount:
                    allowed.update((target + 68, target + 69))
                report["unexpected_save_differences"] = [hex(i) for i in diffs if i not in allowed]
            actual = played_tracks(content, cd1, cd2, disc)
            original = [int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", (recording / "dosbox.log").read_text(errors="replace"))]
            assert actual == original, (actual, original)
            if chest:
                sound = "MISC.VFS/BASEWAV.VFS/CHESS.WAV"
                assert content.count("FDPS field AI chest source " + sound) == 1
                report["sound"] = sound
            elif room_spell:
                landing_x, landing_y = states["landing"]
                sequence = [f"FDPS map spell result id={states['spell']} target={states['target']} hp=0 mp={states['mp']}",
                            marker, f"FDPS field AI unit={states['actor']} side=0 landing=({landing_x},{landing_y})"]
                assert all(content.count(line) == 1 for line in sequence)
                assert [content.index(line) for line in sequence] == sorted(content.index(line) for line in sequence)
            if spell13 and states["animation"]:
                report["spell_samples"] = check_backdrop_samples(content, install, 63, 13, 2, "E")
            elif spell13:
                name = "MISC.VFS/EMG13.SAF"
                assert content.count(f"FDPS original map spell id=13 source={name} targets=2") == 1
                assets = dict(iter_resources(install / "MISC.VFS", ".SAF"))
                expected = [(name, str(i)) for i, _ in saf_sample_frames(assets[name])]
                assert re.findall(r"FDPS field SFX (\S*EMG13\.SAF) frame=(\d+)", content) == expected
                report["spell_samples"] = expected
            elif not chest:
                effects = ["MISC.VFS/POSION.SAF"] * 4
                if combo:
                    effects.append("MISC.VFS/EMG13.SAF")
                if room_spell or quake:
                    effects = [f"MISC.VFS/EMG{states['spell']:02d}.SAF"]
                    if not quake or states["fallen"]:
                        effects.append("MISC.VFS/BASEANI.VFS/EXPLO.SAF")
                assets = dict(iter_resources(install / "MISC.VFS", ".SAF"))
                sounds = [(name, str(i)) for name in effects for i, _ in saf_sample_frames(assets[name])]
                assert re.findall(r"FDPS field SFX (\S+) frame=(\d+)", content) == sounds, sounds
                report["field_effect_samples"] = sounds
            report.update(tracks=actual, saved=fact(save))
            if combo:
                report["frame_mismatches"] = {}
                for label, references in phases.items():
                    try:
                        report["matches"][label] = match_recorded_frame(folder, after, references, recording)
                    except AssertionError as error:
                        report["frame_mismatches"][label] = str(error)
                assert not report["frame_mismatches"] and not report["unexpected_save_differences"], (
                    report["frame_mismatches"], report["unexpected_save_differences"])
                observed = [hit["candidate"] for hit in report["matches"].values()]
                assert len(set(observed)) == len(observed) and observed == sorted(observed), observed
                report["flashes"] = check_revival_flashes(folder, report["matches"])
        verify(inputs)
        report["passed"] = True
        keep = {v["candidate"] for v in report["matches"].values()}
        for path in folder.glob("frame*.png"):
            if path.name not in keep and path.resolve(strict=True).parent == folder:
                path.unlink()
        print(f"{case}: {', '.join(report['matches'])} match complete DOSBox-X frames; CD sources {actual}.")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
