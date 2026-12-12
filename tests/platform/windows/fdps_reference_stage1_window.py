"""从原版存档完成战场目标，逐页核对实窗并保存下一关首回合。"""
import argparse
from contextlib import contextmanager, nullcontext
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import tempfile
import time

from PIL import Image

from fdps_reference_first_victory_window import unit_hud_frames
from fdps_reference_stage17_window import attack_effects, compare_frames, compare_save, saf_sample_frames
from fdps_reference_growth_input import growth_input, project_handoff_growth, stage21_target_phases
from fdps_record_dialogue_pages import script_commands, unselected_no_button
from fdps_record_stage1_victory import stage14_damage_display
from fdps_window_support import (capture_series, match_recorded_frame, recorded_dialogue_phases, reference_entries,
                                 skip_opening, wait_for_strike_palette)
from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fdps.index_inputs import iter_resources
from fd2_windows_job import owned_job_required
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def chapter_entry_world_trace(chapter_log):
    # 章序的移镜、步行和朝向各有独立脚本位置。保留相位随每次视口复制的推进。
    world = re.compile(r"FDPS opening world camera=\((\d+),(\d+)\) clock=(\d+) palette=(\d+) "
                       r"copy_us=(\d+) start_ns=(\d+)(?: compose_us=(\d+) palette_clock=(\d+))?")
    command = re.compile(r"FDPS opening map (0x[0-9a-f]+) clock=\d+ palette=(\d+)")
    draws = []
    pending = None
    for line in chapter_log.splitlines():
        if line.startswith("FDPS opening dialogue "):
            break
        if match := world.fullmatch(line):
            x, y, clock, phase, copy_us, start_ns = map(int, match.groups()[:6])
            pending = dict(camera_px=[x, y], game_tick=clock, terrain_phase=phase,
                           copy_us=copy_us, start_ns=start_ns)
            if match[7] is not None:
                pending.update(compose_us=int(match[7]), palette_clock=int(match[8]))
        elif (match := command.fullmatch(line)) and pending:
            assert int(match[2]) == pending["terrain_phase"], (line, pending)
            draws.append(dict(script_offset=match[1], **pending))
            pending = None
    assert draws, "No chapter world drawings before the first dialogue"
    return draws


def story_effects(install, output, victory, chapter):
    archive = install / "ICONANI.VFS"
    scripts = dict(iter_resources(archive, ".DAT"))
    clips = dict(iter_resources(archive, ".SAF"))
    expected = []
    for script in (victory, chapter):
        for command in script_commands(scripts[f"ICONANI.VFS/{script}"]):
            if command[0] == 6:
                path = f"ICONANI.VFS/ICON{command[1]:04d}.SAF"
                expected.extend((path, sample, frame) for frame, sample in saf_sample_frames(clips[path]))
    played = re.findall(r"^FDPS (ICONANI\.VFS/ICON\d+\.SAF) sample (\d+) frame (\d+)$", output, re.M)
    assert [(name, int(sample), int(frame)) for name, sample, frame in played] == expected, (played, expected)
    return expected


def compare_scripted_ray(install, directory, frames, interval, reference, motion, output):
    first, last = interval
    candidate = {"frames": {}, "order": []}
    for row in frames:
        if first <= row["arrival_tick_ms"] < last:
            with Image.open(directory / row["file"]) as image:
                assert image.size == (640, 400)
                digest = sha256(image.convert("RGB").tobytes()).hexdigest()
            candidate["frames"].setdefault(digest, row["file"])
            candidate["order"].append({"rgb_sha256": digest, "after_key_ms": row["arrival_tick_ms"] - first})
    native = stage14_damage_display(install, reference, motion)
    display = stage14_damage_display(install, directory, candidate)
    (damage, seed), = re.findall(r"FDPS scripted item 99 actor=35 target=9 damage=(\d+) HP=255->0 RNG=0x([\da-fA-F]{8})", output)
    roll = (((int(seed, 16) * 1103515245 + 12345) >> 16) & 0x7fff) % 100
    assert int(damage) == display["value"] and roll == display["roll_mod_100"]
    effects = re.findall(r"FDPS field SFX (\S+) frame=(\d+)", output)
    assert effects == [("MISC.VFS/BASEANI.VFS/EXPLO.SAF", "2")]

    def phases(folder, capture, digits):
        before, after = (digits["samples"][i]["after_key_ms"] for i in (0, -1))
        flash, groups = [], {"ray": {}, "spin": {}, "explosion": {}}
        wall, explosion_started = None, False
        for row in capture["order"]:
            digest, tick = row["rgb_sha256"], row["after_key_ms"]
            if before <= tick <= after or tick >= after + 1700:
                continue
            path = capture["frames"][digest]
            with Image.open(folder / path) as image:
                frame = image.convert("RGB")
            level = frame.getpixel((0, 0))[0]
            if tick < before and level:
                flash.append((level, path, frame.crop((0, 0, 192, 48))))
            elif tick < before:
                if not flash:
                    wall = frame.crop((0, 0, 192, 48))
                red, green, blue = frame.getpixel((320, 116))
                if red == green == blue and red:
                    groups["ray"][digest] = path
            elif tick > after + 490:
                # 目标格的 EXPLO.SAF 占据大片橙红像素；转身的人物小像只占数个同色像素。
                warm = sum(r > 208 and g < 177 and b < 75 for r, g, b in
                           frame.crop((84, 66, 170, 164)).resize((43, 49), Image.Resampling.NEAREST).getdata())
                if warm > 100:
                    explosion_started = True
                    groups["explosion"][digest] = path
                elif not explosion_started:
                    groups["spin"][digest] = path
        assert len(set(level for level, _, _ in flash)) > 1 and max(v for v, _, _ in flash) > 140
        assert [v for v, _, _ in flash] == sorted((v for v, _, _ in flash), reverse=True)
        return flash, groups, wall

    native_flash, native_groups, base = phases(reference, motion, native)
    actual_flash, actual_groups, wall = phases(directory, candidate, display)
    assert base.tobytes() == wall.tobytes()
    # 原版逐项写 DAC，中途取样可能混有两个亮度级。核对两端各自采到的完整换色。
    for observations in (native_flash, actual_flash):
        levels_seen = set()
        for level, _, region in observations:
            levels = [min(63, (v >> 2) + (level >> 2)) for v in range(256)]
            expected = base.point([(v << 2) | (v >> 4) for v in levels] * 3)
            if expected.tobytes() == region.tobytes():
                levels_seen.add(level)
        assert len(levels_seen) > 1 and max(levels_seen) > 140, ("ICON14 flash", levels_seen)
    matched = {}
    for name, actual in actual_groups.items():
        common = actual.keys() & native_groups[name].keys()
        assert common, ("ICON14", name, "no complete frame matches the original")
        matched[name] = [{"original": native_groups[name][h], "candidate": actual[h], "rgb_sha256": h}
                         for h in sorted(common, key=actual.get)]
    return {"seed": seed, "native_damage": native, "damage": display, "effects": effects, "matches": matched,
            "flash": [path for _, path, _ in actual_flash],
            "number_frames": [candidate["frames"][s["rgb_sha256"]] for s in display["samples"]]}


@contextmanager
def resumed_battle(app, driver, work, install, cd1, cd2, fixture, report, *, trace=False):
    log, cfg, save = (work / n for n in ("game.log", "game.cfg", "FDE.SAV"))
    save.write_bytes(fixture.read_bytes())
    disc = 2 if decode_save(save)[0x30c5] >= 18 else 1
    report["startup_disc"] = disc
    cfg.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n", encoding="utf-8")
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), FDPSSDL_TEST_AUDIO_QUIET="1", SDL_AUDIO_DRIVER="dummy", SDL_LOGGING="app=debug,audio=debug")
    if trace:
        env["SDL_LOGGING"] = "app=trace,audio=debug"
    with running([str(app), "--config", str(cfg), "--insert-disc", str(disc)], work, env, log, driver,
                 report["processes"]) as process:
        controls = Capture(driver, process, work, report["keys"], startup_skip=False)

        def wait_for(marker, offset=0, timeout=35):
            deadline = time.monotonic() + timeout
            with log.open("rb") as stream:
                while process.poll() is None and time.monotonic() < deadline:
                    stream.seek(offset)
                    if marker.encode() in stream.read():
                        return
                    time.sleep(.025)
            raise AssertionError((marker, log))

        def press(key, marker, timeout=35):
            pos = log.stat().st_size
            controls.key(key, fast=True)
            wait_for(marker, pos, timeout)
            return controls.trace[-1]["delivery"]["down_tick_ms"]

        skip_opening(controls, log)
        wait_for(f"FDPS CD source CD{disc}/02 ")
        for key in ("DOWN", "DOWN"):
            controls.key(key, fast=True)
        press("ENTER", "FDPS first field ready")
        assert b"FDPS disc prompt" not in log.read_bytes(), log
        yield controls, press, wait_for, log, save


def wait_stage20_strike(controls, log, victory_phase):
    # 单次物理攻击从选敌的最后一帧到 WIN20 推进 14 次地形色带。地图 51 沿用最后的相位。
    # 只选择提交确认键的时刻，游戏继续通过原有的绘制、倒地、经验和胜利流程。
    target_phase = (victory_phase - 14) % 60
    # 选敌在下一帧绘制后读取已投递的按键。上一帧复制完成即投递，可在确认帧保留原版相位。
    previous = (target_phase - 1) % 60
    marker = re.compile(rb"FDPS field target draw clock=(\d+) palette=" + str(previous).encode() + rb" ")
    deadline = time.monotonic() + 8
    with log.open("rb") as stream:
        stream.seek(0, 2)
        while controls.process.poll() is None and time.monotonic() < deadline:
            pos = stream.tell()
            line = stream.readline()
            if not line.endswith(b"\n"):
                stream.seek(pos)
                time.sleep(.001)
                continue
            found = marker.search(line)
            if found:
                return {"clock": int(found[1]), "target_phase": target_phase, "victory_phase": victory_phase}
    raise AssertionError(("Stage 20 target never reached the recorded palette", target_phase, log))


def played_tracks(log_text, cd1, cd2, field_disc):
    # 战场存档从对应盘启动，标题和战场曲目均应来自该盘。
    tracks = re.findall(r"FDPS CD source CD(\d+)/(\d+) (.+)", log_text)
    assert tracks and tracks[0][:2] == (str(field_disc), "02")
    for disc, number, path in tracks:
        assert int(disc) == field_disc
        assert Path(path).samefile((cd1 if disc == "1" else cd2) / f"audio/track{number}.ogg")
    return [int(number) for _, number, _ in tracks]


def match_move_hud(install, stage, unit, folder, frames, spans, recorded, recording, *, projected_hp=None):
    # sub_2DCF0 @0x2deaf reads the HUD pose separately from the movement range and field actors.
    candidates = {}
    for row in frames:
        if any(first <= row["arrival_tick_ms"] < end for first, end in spans):
            with Image.open(folder / row["file"]) as image:
                assert image.size == (640, 400)
                digest = sha256(image.convert("RGB").tobytes()).hexdigest()
            candidates.setdefault(digest, row["file"])
    if not candidates:
        return None
    for digest, native_path in recorded.items():
        with Image.open(recording / native_path) as image:
            assert image.size == (640, 400)
            original = image.convert("RGB")
        assert sha256(original.tobytes()).hexdigest() == digest
        for pose, variant in enumerate(unit_hud_frames(install, stage, unit, original, projected_hp=projected_hp)):
            expected = variant.tobytes()
            variant_digest = sha256(expected).hexdigest()
            candidate = candidates.get(variant_digest)
            if candidate:
                with Image.open(folder / candidate) as image:
                    assert image.convert("RGB").tobytes() == expected
                match = {"series": folder.name, "candidate": candidate, "original": native_path,
                         "rgb_sha256": variant_digest, "original_rgb_sha256": digest}
                if projected_hp is None:
                    match["hud_pose"] = pose
                else:
                    match["projected_hp"] = projected_hp
                return match
    return None


def checkpoint_ranges(ranges, checkpoints):
    if checkpoints is None:
        return ranges
    return {name: intervals for name, intervals in ranges.items() if name in checkpoints}


def retain_checkpoint_frames(directory, frames, ranges, report):
    keep = {row["candidate"] for row in report["matches"].values() if row["series"] == directory.name}
    intervals = [interval for name in report["missing"] for interval in ranges.get(name, ())]
    keep.update(row["file"] for row in frames if any(first <= row["arrival_tick_ms"] < last for first, last in intervals))
    for path in directory.glob("frame*.png"):
        assert path.resolve(strict=True).parent == directory
        if path.name not in keep:
            path.unlink()


def duel_window(app, driver, artifacts, install, cd1, cd2, fixture, recording, original, *, checkpoints=None):
    seed = decode_save(fixture)
    stage = seed[0x30c5]
    ending = original.get("duel_result")
    answer = ending or original["answer"]
    if ending:
        assert ending in ("reward", "full", "loss") and original["case"] == f"stage{stage}-duel-result-{ending}"
        assert original["attack"] == {"unit": 4, "target": {14: 53, 18: 77, 23: 82}[stage]}
    else:
        assert stage in (14, 18, 23) and answer in ("accept", "decline") and original["case"] == f"stage{stage}-duel-{answer}"
        if stage == 14:
            assert original["attack"] == {"unit": 0, "target": 35} and original["event"] == 21
        elif stage == 18:
            assert original["attack"] == {"unit": 4, "target": 10}
        else:
            assert original["attack"] == {"unit": 0, "target": 11} and original["loot"]["item"] == 185
    assert original["passed"]
    assert original["fixture"]["sha256"] == fact(fixture)["sha256"]
    assert all(c["summary"]["backend"] == "WGC-HWND-session" for c in original["captures"].values())
    phases = original["states"]
    if checkpoints is not None:
        assert stage == 23 and checkpoints <= phases.keys(), (stage, sorted(checkpoints - phases.keys()))
    records = ["report.json", "dosbox.conf", *(n for group in phases.values() for n in group.values())]
    if ending:
        records += ["ENTRY-ACTORS.BIN", original["units"]]
        if stage in (18, 23):
            records.append(original["victory"]["roster"])
    else:
        records.append(original["question"]["units"])
        if answer == "accept":
            records.append(original["duel_field"]["units"])
    inputs = reference_entries(recording, [recording / n for n in records])
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    assert any(Path(s["path"]).name == "FDPS.EXE" and s["sha256"] == identity["installation"]["FDPS.EXE"]["sha256"]
               for s in original["sources"])
    inputs += [(install / n, row) for n, row in identity["installation"].items() if Path(n).suffix in ASSET_SUFFIXES or n == "FDPS.EXE"]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1, cd2), 1)]
    inputs += [(path, fact(path)) for path in (app, driver, fixture)]
    verify(inputs)
    artifacts.mkdir(parents=True, exist_ok=True)
    prefix = f"duel-{answer}-" if checkpoints is None else f"focused-duel-{answer}-"
    work = Path(tempfile.mkdtemp(prefix=prefix, dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts
    report = {"passed": False, "keys": [], "processes": [], "matches": {}, "missing": [], "capture": {},
              "sources": [dict(path=str(p), sha256=e["sha256"]) for p, e in inputs]}
    if checkpoints is not None:
        report["requested_checkpoints"] = sorted(checkpoints)
    final = "duel-field" if answer == "accept" else "victory-page-1"
    reply, pages = (20, 4) if answer == "accept" else (21, 5)
    cell, target = ("(3,23)", "(3,22)") if ending else ("(3,21)", "(3,20)")
    first_key, intro_pages, prompt = "DOWN" if ending else "LEFT", 11, 19
    if stage == 18:
        cell, target, first_key, intro_pages, prompt = "(11,3)", "(11,2)", "UP", 1, 14
        reply, pages = (16, 2) if answer == "accept" else (15, 1)
    elif stage == 23:
        cell, target, first_key, intro_pages, prompt = "(29,14)", "(29,13)", "LEFT", 1, 22
        reply, pages = (23 if answer == "accept" else 24), 2
        if ending:
            cell, target, first_key = "(31,13)", "(31,12)", "UP"
    actions = [("actor", first_key, f"FDPS field cursor {cell}"),
               ("movement", "ENTER", f"FDPS field movement ready at {cell}"),
               ("attack-menu", "ENTER", "FDPS field unit menu ready choice=0"), ("target", "ENTER", f"FDPS field target ready at {target}")]
    # 目标、菜单闪烁时有多个相位，在真正出手前往返原版允许的取消路径。
    actions += [("attack-menu", "ESC", actions[2][2]), ("target", "ENTER", actions[3][2])] * 4
    if ending:
        final = "page-1"
        if stage == 23:
            objective_count = 8 if ending == "reward" else 2
        else:
            objective_count = 2 if stage == 18 else 1 if ending == "full" else 3
        actions += [(f"objective-{i}", "ENTER", "FDPS opening dialogue ") for i in range(1, objective_count + 1)]
        actions.append((final, "ENTER", "FDPS opening dialogue "))
    else:
        actions += [(f"page-{i}", "ENTER", "FDPS opening dialogue ") for i in range(1, intro_pages + 1)]
        actions.append(("question", "ENTER", f"FDPS opening choice fragment={prompt}"))
        actions += [(f"fragment-{reply}-{i}", "ESC" if i == 1 and answer == "decline" else "ENTER", "FDPS opening dialogue ")
                    for i in range(1, pages + 1)]
        # 第 23 关由主角发起邀请，队员 4 仍可行动，确认后直接恢复本回合战场。
        returned = {14: "FDPS field attack committed", 18: f"FDPS field round ready turn={seed[0x30c3] + 1} ", 23: None}[stage]
        actions.append((final, "ENTER", returned if answer == "accept" else "FDPS opening dialogue "))
    automatic = {"loot-received"} if stage == 23 and not ending else set()
    assert set(phases) == {name for name, _, _ in actions} | automatic
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report) as (controls, press, _, log, save):
            if ending and stage == 14:
                press("LEFT", "FDPS field cursor (3,21)")
                press("DOWN", "FDPS field cursor (3,22)")
            elif ending and stage == 23:
                press("RIGHT", "FDPS field cursor (31,14)")
            elif stage == 18:
                for key, position in (("RIGHT", "(11,6)"), ("UP", "(11,5)"), ("UP", "(11,4)")):
                    press(key, f"FDPS field cursor {position}")
            captures = []
            groups = [actions[:12], actions[12:]] if stage == 23 else [actions]
            for index, group in enumerate(groups):
                cap = report["capture"] if not index else report.setdefault("dialogue_capture", {})
                label = "invitation" if not index else "dialogue"
                starts = []
                with capture_series(controls, label, cap, size=(640, 400), interval_ms=25,
                                    max_ms=120000, frame_limit=3500) as folder:
                    for name, key, marker in group:
                        if marker is None:
                            controls.key(key, fast=True)
                            starts.append((name, controls.trace[-1]["delivery"]["down_tick_ms"]))
                        else:
                            starts.append((name, press(key, marker, timeout=90 if name == final else 35)))
                        assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                        time.sleep(4.5 if name == final else 2.0)
                end = cap["frames"][-1]["arrival_tick_ms"] + 1
                spans = {}
                for (name, first), (_, last) in zip(starts, starts[1:] + [("", end)], strict=True):
                    spans.setdefault(name, []).append((first, last))
                if automatic and "page-1" in spans:
                    spans["loot-received"] = spans["page-1"]
                report.setdefault("intervals", {}).update(spans)
                captures.append((folder, cap, spans))
            assert save.read_bytes() == fixture.read_bytes()
            output = log.read_text(encoding="utf-8")
            if ending:
                assert list(map(int, re.findall(r"FDPS field victory dialogue fragment=(\d+)", output))) == original["fragments"]
                assert f"FDPS field victory ICONANI.VFS/WIN{stage:02d}.DAT" in output
                source = original["entry"]["experience_source"]
                assert source["icon"] == 35 and source["at"] - source["enemy_table"] == -241
                assert source["resources"] == [{"path": "MISC.VFS/FRIAPRDA.DAT", "offset": 1203, "size": 1440}]
                table = dict(iter_resources(install / "MISC.VFS", ".DAT"))["MISC.VFS/FRIAPRDA.DAT"]
                assert len(table) == 1440 and table[1203] == source["byte"]
                before, after = ((recording / n).read_bytes() for n in ("ENTRY-ACTORS.BIN", original["units"]))
                assert before == seed[0x12a3:0x12a3 + seed[0x30c4] * 80] and len(after) == len(before)
                gained = (after[4 * 80 + 0x21] - before[4 * 80 + 0x21]) * 100 + after[4 * 80 + 0x3c] - before[4 * 80 + 0x3c]
                earned = [int(n) for n in re.findall(r"FDPS field experience actor=4 amount=(\d+)", output)]
                assert earned == ([gained] if gained else []), (earned, gained)
            elif stage == 14:
                assert re.findall(r"FDPS fallen event 21 dialogue fragment=(\d+) actors=54", output) == ["18", "19", str(reply)]
                assert output.index("FDPS field experience actor=0 amount=42") < output.index("FDPS fallen event 21")
            else:
                actors = seed[0x30c4] + 1
                first = original["first_fragment"]
                assert re.findall(rf"FDPS field victory story fragment=(\d+) actors={actors}\b", output) == [str(first), str(prompt), str(reply)]
                assert output.index(f"FDPS field experience actor={original['attack']['unit']} ") < output.index("FDPS field victory story")
            if not ending:
                assert f"FDPS opening choice refused={int(answer == 'decline')}" in output
            report["tracks"] = played_tracks(output, cd1, cd2, 2 if stage >= 18 else 1)
            # DOS 光驱按曲目长度重新请求循环播放，SDL 在同一条 Ogg 流内循环。
            assert report["tracks"] == [n for i, n in enumerate(original["all_tracks"]) if not i or n != original["all_tracks"][i-1]]
            # 第 23 关拒绝邀请或反击落败时，对手 82 仍在场，原版在战后清除敌军 HP 时再次播放撤退。
            extra_fall = (stage == 14 and not ending) or (stage == 23 and answer in ("decline", "loss"))
            report["effects"] = attack_effects(install, fixture, output, original["attack"]["unit"],
                                               counter_slot=original["attack"]["target"] if ending == "loss" else None,
                                               collapses=2 if extra_fall else 1)
        for folder, cap, spans in captures:
            spans = checkpoint_ranges(spans, checkpoints)
            compare_frames(folder, cap["frames"], spans, phases, recording, report)
            if stage == 23 and ending and "movement" in spans and "movement" in report["missing"]:
                at = 0x12a3 + original["attack"]["unit"] * 80
                match = match_move_hud(install, stage, seed[at:at + 80], folder, cap["frames"], spans["movement"],
                                       phases["movement"], recording)
                if match:
                    report["matches"]["movement"] = match
                    report["missing"].remove("movement")
        verify(inputs)
        if checkpoints is not None:
            assert checkpoints <= report["matches"].keys() | set(report["missing"])
            for folder, cap, spans in captures:
                retain_checkpoint_frames(folder, cap["frames"], checkpoint_ranges(spans, checkpoints), report)
        assert not report["missing"], report["missing"]
        if checkpoints is None:
            for folder, cap, spans in captures:
                retain_checkpoint_frames(folder, cap["frames"], spans, report)
        report["passed" if checkpoints is None else "focused_passed"] = True
        print(f"Stage {stage} duel {answer}: {len(report['matches'])} exact 640x400 checkpoints, "
              f"tracks {report['tracks']}, unchanged save")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


def stage15_save_menu_reference(handoff, chapter, settings, seed, media):
    reference = handoff.with_name("stage16-handoff")
    if not (reference / "SHA256SUMS").is_file():
        return {}, []

    # sub_24650 的三个手工槽相同，借用另一份原版 SAVE.CEL 色带录像补齐菜单相位。
    alternate = json.loads((reference / "report.json").read_bytes())
    assert alternate["passed"] and alternate["case"] == "stage16-handoff" and media(alternate) == media(chapter)
    assert (reference / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0] == settings
    saved = reference / "stage17.SAV"
    assert alternate["saved"]["sha256"] == fact(saved)["sha256"]
    manual_slots = slice(0x312b, 0x59a3)
    assert decode_save(saved)[manual_slots] == decode_save(handoff / "stage16.SAV")[manual_slots] == seed[manual_slots]

    cap = alternate["captures"]["chapter"]
    ready, summary = cap["ready"], cap["summary"]
    window = ready["pid"], ready["hwnd"]
    assert ready["ready"] and summary["ok"] and summary["backend"] == "WGC-HWND-session"
    assert (summary["pid"], summary["hwnd"]) == window
    keys = [(row["key"], row["delivery"]["down_tick_ms"]) for row in alternate["keys"] if "key" in row
            and (row["delivery"]["pid"], row["delivery"]["hwnd"]) == window]
    first = cap["frames"][0]["arrival_tick_ms"]
    cancel = min(tick for key, tick in keys if key == "ESC" and tick >= first)
    confirm = max(tick for key, tick in keys if key == "ENTER" and tick < cancel)
    window_frames = {row["file"] for row in cap["frames"]
                     if (row["pid"], row["hwnd"]) == window and (row["client_width"], row["client_height"]) == (640, 400)
                     and confirm <= row["arrival_tick_ms"] < cancel}
    frames = alternate["states"]["interlude-save"]
    assert frames and all(Path(path).parent == Path("interlude-save") and Path(path).name in window_frames
                          for path in frames.values())
    inputs = reference_entries(reference, [reference / n for n in ("report.json", "dosbox.conf", saved.name, *frames.values())])
    return {digest: f"../{reference.name}/{path}" for digest, path in frames.items()}, inputs


def stage22_trade_field_reference(handoff, chapter, media):
    reference = handoff.with_name("stage22-handoff-terrain-entry")
    if reference == handoff or not (reference / "SHA256SUMS").is_file():
        return {}, []
    # 同一路线的第二份实窗只补充首回合地形栏与色带同时出现的整帧。
    extra = json.loads((reference / "report.json").read_bytes())
    media_identity = media(chapter, include_icon=True)
    assert extra["passed"] and "ICON.CEL" in media_identity and media(extra, include_icon=True) == media_identity
    assert extra["fixture"]["sha256"] == chapter["fixture"]["sha256"]
    assert all(extra[key] == chapter[key] for key in ("case", "attack", "victory_script", "tracks", "all_tracks", "next_field"))
    assert [row["key"] for row in extra["keys"] if "key" in row] == [row["key"] for row in chapter["keys"] if "key" in row]
    port = rb"(?m)^mcp_server=[0-9]+(?=\r?$)"
    settings = [(p / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0] for p in (handoff, reference)]
    assert re.subn(port, b"mcp_server=", settings[0]) == re.subn(port, b"mcp_server=", settings[1])

    cap = extra["captures"]["stage23"]
    ready, summary = cap["ready"], cap["summary"]
    window = ready["pid"], ready["hwnd"]
    assert ready["ready"] and summary["ok"] and summary["backend"] == "WGC-HWND-session"
    assert (summary["pid"], summary["hwnd"]) == window
    assert (ready["client_width"], ready["client_height"]) == (640, 400)
    first, last = (cap["frames"][i]["arrival_tick_ms"] for i in (0, -1))
    keys = [(row["key"], row["delivery"]["down_tick_ms"]) for row in extra["keys"] if "key" in row
            and (row["delivery"]["pid"], row["delivery"]["hwnd"]) == window
            and first <= row["delivery"]["down_tick_ms"] <= last]
    assert [key for key, _ in keys] == ["ENTER", "RIGHT"]
    first_field = {row["file"] for row in cap["frames"]
                   if (row["pid"], row["hwnd"]) == window and (row["client_width"], row["client_height"]) == (640, 400)
                   and keys[0][1] <= row["arrival_tick_ms"] < keys[1][1]}
    frames = extra["states"]["field"]
    assert frames and all(Path(path).parent == Path("field") and Path(path).name in first_field for path in frames.values())
    inputs = reference_entries(reference, [reference / n for n in ("report.json", "dosbox.conf", *frames.values())])
    return {digest: f"../{reference.name}/{path}" for digest, path in frames.items()}, inputs


def run(app, driver, artifacts, install, cd1, cd2, fixture, recording, handoff=None, *, checkpoints=None):
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts").resolve())
    assert not any(artifacts.is_relative_to(p) for p in (install, cd1, cd2, fixture.parent, recording,
                                                         (ROOT / "original_game").resolve()))
    original = json.loads((recording / "report.json").read_bytes())
    if original["case"].startswith(("stage14-duel-", "stage18-duel-", "stage23-duel-")):
        return duel_window(app, driver, artifacts, install, cd1, cd2, fixture, recording, original, checkpoints=checkpoints)
    seed = decode_save(fixture)
    stage = seed[0x30c5]
    actor_slot = 2 if stage == 2 else 0
    if stage == 1:
        hero, target, target_slot, pages, chapter_count = "(14,26)", "(14,25)", 2, 21, 20
        actors, roster, moved_cell, initial_tracks = 5, 3, (26, 16), [2, 14, 6]
    elif stage == 2:
        hero, target, target_slot, pages, chapter_count = "(7,10)", "(7,9)", 4, 8, 32
        actors, roster, moved_cell, initial_tracks = 26, 4, (6, 14), [2, 14, 9]
    elif stage == 3:
        hero, target, target_slot, pages, chapter_count = "(5,14)", "(5,13)", 18, 13, 40
        actors, roster, moved_cell, initial_tracks = 35, 4, (7, 19), [2, 14, 8, 5]
    elif stage == 4:
        hero, target, target_slot, pages, chapter_count = "(6,19)", "(6,18)", 16, 4, 5
        actors, roster, moved_cell, initial_tracks = 29, 4, (5, 9), [2, 5, 20]
    elif stage == 5:
        actor_slot = original["attack"]["unit"]
        hero, target = {0: ("(4,9)", "(4,8)"), 2: ("(2,10)", "(2,9)")}[actor_slot]
        target_slot, pages, chapter_count = 10, 12, 24
        actors, roster, moved_cell, initial_tracks = 9, 5, (12, 17), [2, 5, 21]
    elif stage == 6:
        hero, target, target_slot, pages, chapter_count = "(11,17)", "(11,16)", 4, 17, 32
        actors, roster, moved_cell, initial_tracks = 19, 14, (5, 4), [2, 10, 16]
    elif stage == 8:
        hero, target, target_slot, pages, chapter_count = "(3,18)", "(3,17)", 8, 7, 77
        actors, roster, moved_cell, initial_tracks = 16, 15, (2, 3), [2, 14, 15]
    elif stage == 9:
        hero, pages, chapter_count = "(3,22)", 14, 20
        actors, roster, moved_cell, initial_tracks = 26, 16, (11, 13), [2, 7, 16]
    elif stage == 10:
        hero, target, target_slot, pages, chapter_count = "(10,13)", "(10,12)", 12, 12, 16
        actors, roster, moved_cell, initial_tracks = 10, 16, (8, 9), [2, 10, 17]
    elif stage == 11:
        hero, target, target_slot, pages, chapter_count = "(7,9)", "(7,8)", 9, 6, 14
        actors, roster, moved_cell, initial_tracks = 46, 16, (5, 19), [2, 15]
    elif stage == 12:
        actor_slot = original["attack"]["unit"]
        hero, target = {0: ("(4,19)", "(4,18)"), 2: ("(6,21)", "(6,20)")}[actor_slot]
        target_slot, pages, chapter_count = 13, 33, 49
        actors, roster, moved_cell, initial_tracks = 29, 16, (8, 9), [2, 14, 21]
    elif stage == 13:
        hero, target, target_slot, pages, chapter_count = "(7,9)", "(7,8)", 9, 6, 14
        actors, roster, moved_cell, initial_tracks = 53, 17, (4, 21), [2, 14, 10]
    elif stage == 14:
        hero, target, target_slot, pages, chapter_count = "(3,21)", "(3,20)", 10, 17, 13
        actors, roster, moved_cell, initial_tracks = 35, 17, (21, 32), [2, 14, 16]
    elif stage == 15:
        hero, target, target_slot, pages, chapter_count = "(21,33)", "(21,32)", 10, 1, 1
        actors, roster, moved_cell, initial_tracks = 33, 17, (3, 7), [2, 14, 13]
    elif stage == 16:
        actor_slot = 7
        hero, target, target_slot, pages, chapter_count = "(3,6)", "(3,5)", 10, 7, 33
        actors, roster, moved_cell, initial_tracks = 28, 17, (18, 19), [2, 14, 13]
    elif stage == 18:
        actor_slot = 4
        hero, target, target_slot, pages, chapter_count = "(11,3)", "(11,2)", 10, 9, 61
        actors, roster, moved_cell, initial_tracks = 65, 13, (6, 4), [2, 7, 5]
    elif stage == 19:
        actor_slot = 1
        hero, target, target_slot, pages, chapter_count = "(6,3)", "(6,2)", 11, 11, 1
        actors, roster, moved_cell, initial_tracks = 49, 13, (17, 20), [2, 6, 11]
    elif stage == 20:
        actor_slot = 2
        hero, target, target_slot, pages, chapter_count = "(18,21)", "(18,20)", 11, 45, 14
        actors, roster, moved_cell, initial_tracks = 12, 13, (7, 19), [2, 6, 11]
    elif stage == 21:
        actor_slot = original["attack"]["unit"]
        hero, target = {3: ("(6,19)", "(6,18)"), 2: ("(3,20)", "(3,19)")}[actor_slot]
        target_slot, pages, chapter_count = 11, 7, 20
        actors, roster, moved_cell, initial_tracks = 43, 13, (11, 14), [2, 6, 12]
    elif stage == 22:
        actor_slot = original["attack"]["unit"]
        hero, target = {3: ("(11,15)", "(11,14)"), 4: ("(14,14)", "(14,13)")}[actor_slot]
        target_slot, pages, chapter_count = 32, 11, 13
        actors, roster, moved_cell, initial_tracks = 21, 14, (30, 14), [2, 7, 10, 9]
    elif stage == 23:
        hero, target, target_slot, pages, chapter_count = "(29,14)", "(29,13)", 11, 18, 27
        actors, roster, moved_cell, initial_tracks = 53, 14, (5, 2), [2, 7, 11]
    elif stage == 24:
        actor_slot = original["attack"]["unit"]
        hero, target = {1: ("(3,3)", "(3,2)"), 5: ("(2,0)", "(2,1)")}[actor_slot]
        target_slot, pages, chapter_count = 12, 42, 5
        actors, roster, moved_cell, initial_tracks = 80, 12, (5, 32), [2, 7, 9]
    elif stage == 25:
        actor_slot = original["attack"]["unit"]
        hero, target = {0: ("(6,32)", "(6,31)"), 5: ("(10,34)", "(10,33)")}[actor_slot]
        target_slot, pages, chapter_count = 12, 11, 11
        actors, roster, moved_cell, initial_tracks = 37, 12, (9, 23), [2, 2, 14]
    elif stage == 27:
        actor_slot = 1
        hero, target, target_slot, pages, chapter_count = "(12,17)", "(12,16)", 12, 3, 5
        actors, roster, moved_cell, initial_tracks = 92, 12, (6, 19), [2, 5, 7]
    elif stage == 28:
        hero, target, target_slot, pages, chapter_count = "(5,19)", "(5,18)", 12, 2, 24
        actors, roster, moved_cell, initial_tracks = 13, 12, (7, 14), [2, 5, 10]
    else:
        raise ValueError(f"No last-strike window reference for stage {stage}")
    room = 1
    terrain_clocks = original.get("terrain_clocks") if stage == 20 else None
    rooms = (16, 17, 18) if stage == 10 else ()
    next_stage = stage + 1
    interlude = "interlude-save" if stage in (15, 16, 20, 21, 25, 27, 28) else "village"
    direction = {8: "LEFT", 14: "UP", 21: "UP", 24: "LEFT", 28: "UP"}.get(stage, "RIGHT")
    moved = f"field-{direction.lower()}"
    script = f"WIN{stage:02d}.DAT"
    saved_file = f"stage{next_stage}.SAV"
    victory_pages = range(1, pages + 1)
    entry_pages = range(1, chapter_count + 1)
    objectives = range(1, 3) if stage == 2 else ()
    if stage == 21 and actor_slot == 3:
        objectives = range(1, 19)
    elif stage == 22:
        objectives = range(1, 21 if actor_slot == 3 else 3)
    elif stage == 24:
        objectives = range(1, 2)
    elif stage == 25:
        objectives = range(1, 6)
    assert original["passed"] and original["case"] in (f"stage{stage}-victory-dialogue", f"stage{stage}-handoff")
    assert original["fixture"]["sha256"] == fact(fixture)["sha256"]
    if original["case"] == f"stage{stage}-handoff":
        handoff = handoff or recording
    else:
        assert original["saved"]["sha256"] == original["fixture"]["sha256"]
    assert original["victory_script"] == script
    action = "exit" if stage == 9 else "attack"
    if stage == 9:
        assert original[action] == {"unit": 0, "from": [3, 22], "to": [3, 23]}
        assert original["next_field"] == {"stage": 10, "turn": 1, "units": actors, "roster": roster,
                                          "leader": [10, 13], "cursor": list(moved_cell), "funds": 34954}
    else:
        assert original[action] == {"unit": actor_slot, "target": target_slot}
    start = 0x12a3 + actor_slot * 80
    assert hero == "(%d,%d)" % tuple(seed[start:start + 2])
    assert [row["page"] for row in original["responses"]] == list(victory_pages)
    assert [row["page"] for row in original.get("objective_responses", ())] == list(objectives)
    assert all(rec["summary"]["backend"] == "WGC-HWND-session" for rec in original["captures"].values())
    commands = ("exit-cell", "unit-menu", "wait") if stage == 9 else ("attack-menu", "target")
    loot = ("loot-received", "loot-choice", "loot-discarded") if stage in (11, 19) else ("loot-received",) if stage == 23 else ()
    replace_loot = "loot-choice" in loot
    if loot:
        assert original["loot"]["item"] == seed[0x12a3 + target_slot * 80 + 0x32] and original["loot"]["recipient"] == actor_slot
        if replace_loot:
            assert int(original["loot"]["refusal"]["hwnd"], 16) == int(original["captures"]["strike"]["ready"]["hwnd"], 16)
    battle_names = {"actor", "movement", *commands, *(f"page-{i}" for i in victory_pages),
                    *(f"objective-{i}" for i in objectives), *loot}
    phases = {name: original["states"][name] for name in battle_names}
    if original["case"] == f"stage{stage}-victory-dialogue":
        assert phases == original["states"]
    inputs = reference_entries(recording, [recording / "report.json", recording / "dosbox.conf",
                               *(recording / n for group in phases.values() for n in group.values())])
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    assert any(Path(s["path"]).name == "FDPS.EXE" and s["sha256"] == identity["installation"]["FDPS.EXE"]["sha256"]
               for s in original["sources"])
    inputs += [(install / n, row) for n, row in identity["installation"].items() if Path(n).suffix in ASSET_SUFFIXES or n == "FDPS.EXE"]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1, cd2), 1)]
    inputs += [(p, fact(p)) for p in (app, driver, fixture, cd1 / "FD1.VID", cd1 / "FD1.AUD")]
    disc_number = 2 if stage >= 18 else 1
    media_names = {"FDPS.EXE", "DOSBOX-X.EXE", f"FDPS{disc_number}.BIN", f"FDPS{disc_number}.CUE", "ICONANI.VFS", "FIELD.VFS", "MISC.VFS"}

    def media(receipt, *, include_icon=False):
        names = media_names | {"ICON.CEL"} if include_icon else media_names
        return {Path(s["path"]).name.upper(): s["sha256"] for s in receipt["sources"]
                if Path(s["path"]).name.upper() in names}

    settings = (recording / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0]
    other_phases = []
    if handoff:
        assert not artifacts.is_relative_to(handoff)
        chapter = json.loads((handoff / "report.json").read_bytes())
        assert chapter["passed"] and chapter["case"] == f"stage{stage}-handoff"
        assert chapter["fixture"]["sha256"] == original["fixture"]["sha256"]
        assert (chapter[action], chapter["victory_script"]) == (original[action], original["victory_script"])
        assert [row["page"] for row in chapter["responses"]] == list(victory_pages)
        assert [row["page"] for row in chapter.get("objective_responses", ())] == list(objectives)
        assert (handoff / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0] == settings
        assert media(chapter).keys() == media_names and media(chapter) == media(original)
        assert chapter["saved"]["sha256"] == fact(handoff / saved_file)["sha256"]
        assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in chapter["captures"].values())
        assert any(Path(s["path"]).name == "FDPS.EXE" and s["sha256"] == identity["installation"]["FDPS.EXE"]["sha256"]
                   for s in chapter["sources"])
        if stage == 10:
            room = chapter["room"]["group"]
            rooms = {1: (16, 17, 18), 2: (16, 19, 20, 18), 3: (16, 19, 21, 18)}[room]
            assert list(rooms) == chapter["room"]["fragments"]
        chapter_names = {interlude, "field", moved, *(f"chapter-{n}" for n in entry_pages), *(f"room-{n}" for n in rooms)}
        assert set(chapter["states"]) == phases.keys() | chapter_names
        chapter_phases = {name: chapter["states"][name] for name in chapter_names}
        if stage == 15:
            extra_save_menu, extra_inputs = stage15_save_menu_reference(handoff, chapter, settings, seed, media)
            chapter_phases[interlude] = {**extra_save_menu, **chapter_phases[interlude]}
            inputs += extra_inputs
        if stage in (21, 25):
            # sub_24650 只用三个手工槽绘制 SAVE.CEL，LOADKON 与菜单色带由各自的时钟推进。
            # 同一章间页面可核对其他原版记录已采到的相位；升级、赠礼及对白仍用本路线的记录。
            main_keys = [k["key"] for k in chapter["keys"] if "key" in k]
            save_references = (("stage21-handoff", "stage21-handoff-no-reward", "stage21-handoff-no-reward-terrain")
                               if stage == 21 else ("stage25-handoff", "stage25-member-handoff"))
            for other_name in save_references:
                other = handoff.with_name(other_name)
                if other == handoff or not (other / "SHA256SUMS").is_file():
                    continue
                alternate = json.loads((other / "report.json").read_bytes())
                assert alternate["passed"] and media(alternate) == media(chapter)
                assert all(alternate[k] == chapter[k] for k in ("case", "next_field", "victory_script", "all_tracks"))
                extra_keys = [k["key"] for k in alternate["keys"] if "key" in k]
                if alternate["attack"] == chapter["attack"]:
                    assert alternate["fixture"]["sha256"] == chapter["fixture"]["sha256"] and extra_keys == main_keys
                else:
                    # 击倒者不同可能改变对白页数，从章间存档按下 Esc 起核对后续操作。
                    after_menu = list(reversed(main_keys)).index("ESC") + 1
                    assert extra_keys[-after_menu:] == main_keys[-after_menu:]
                assert alternate["captures"]["chapter"]["summary"]["backend"] == "WGC-HWND-session"
                config = (other / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0]
                rpc_line = rb"(?m)^mcp_server=\d+\r?\n"
                assert re.sub(rpc_line, b"", config) == re.sub(rpc_line, b"", settings)
                assert alternate["saved"]["sha256"] == fact(other / saved_file)["sha256"]
                manual_slots = slice(0x312b, 0x59a3)
                assert decode_save(other / saved_file)[manual_slots] == decode_save(handoff / saved_file)[manual_slots] == seed[manual_slots]
                frames = alternate["states"][interlude]
                inputs += reference_entries(other, [other / n for n in ("report.json", "dosbox.conf", saved_file, *frames.values())])
                chapter_phases[interlude] = {**{digest: f"../{other.name}/{path}" for digest, path in frames.items()},
                                             **chapter_phases[interlude]}
        field_reference = handoff.with_name("stage16-handoff-field-phases")
        if stage == 16 and (field_reference / "SHA256SUMS").is_file():
            extra = json.loads((field_reference / "report.json").read_bytes())
            assert extra["passed"] and extra["case"] == chapter["case"] and extra["last_page_extra_wait_ms"] == 240
            assert extra["fixture"]["sha256"] == chapter["fixture"]["sha256"] and media(extra) == media(chapter)
            assert (field_reference / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0] == settings
            assert extra["next_field"] == chapter["next_field"] and extra["attack"] == chapter["attack"]
            chapter_keys = [row["key"] for row in chapter["keys"] if "key" in row]
            assert chapter_keys and [row["key"] for row in extra["keys"] if "key" in row] == chapter_keys
            assert extra["captures"]["stage17"]["summary"]["backend"] == "WGC-HWND-session"
            assert extra["saved"]["sha256"] == chapter["saved"]["sha256"] == fact(field_reference / saved_file)["sha256"]
            frames = extra["states"]["field"]
            inputs += reference_entries(field_reference, [field_reference / "report.json", field_reference / "dosbox.conf",
                                       field_reference / saved_file, *(field_reference / path for path in frames.values())])
            chapter_phases["field"] = {**chapter_phases["field"], **{
                digest: f"../{field_reference.name}/{path}" for digest, path in frames.items()}}
        if stage == 22 and actor_slot == 3:
            extra_field, extra_inputs = stage22_trade_field_reference(handoff, chapter, media)
            chapter_phases["field"] = {**extra_field, **chapter_phases["field"]}
            inputs += extra_inputs
        if stage == 10:
            button = unselected_no_button(install).resize((48, 48), Image.Resampling.NEAREST).tobytes()
            for fragment in (f"room-{n}" for n in rooms if n in (16, 19)):
                # 排除文字已出现但两个选项尚未画出的过渡帧。
                waiting = {}
                for digest, filename in chapter_phases[fragment].items():
                    with Image.open(handoff / filename) as frame:
                        if frame.convert("RGB").crop((510, 206, 558, 254)).tobytes() == button:
                            waiting[digest] = filename
                assert waiting, f"Missing visible room choice in {fragment}"
                chapter_phases[fragment] = waiting
        inputs += reference_entries(handoff, [handoff / "report.json", handoff / "dosbox.conf", handoff / saved_file,
                                    *(handoff / n for group in chapter["states"].values() for n in group.values())])
        if stage == 13:
            ray_reference = handoff.parent / "stage13-script-turn"
            ray = json.loads((ray_reference / "report.json").read_bytes())
            assert ray["passed"] and ray["case"] == "stage13-script-turn" and media(ray) == media(chapter)
            assert ray["fixture"]["sha256"] == original["fixture"]["sha256"]
            # 两次 DOSBox-X 进程各自分配调试 RPC 端口，游戏、时钟和渲染设置应相同。
            ray_settings = (ray_reference / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0]
            port = rb"(?m)^mcp_server=[0-9]+(?=\r?$)"
            assert re.subn(port, b"mcp_server=", settings) == re.subn(port, b"mcp_server=", ray_settings)
            assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in ray["captures"].values())
            motion = ray["script_turn"]["motion"]
            files = ["report.json", "dosbox.conf", *motion["frames"].values()]
            for phase in ("before", "after"):
                units = ray["script_turn"][phase]
                assert units["sha256"] == fact(handoff / units["capture"])["sha256"] == fact(ray_reference / units["capture"])["sha256"]
                files.append(units["capture"])
            inputs += reference_entries(ray_reference, [ray_reference / n for n in files])
        if handoff != recording:
            other_phases.append((handoff, chapter["states"]))
    timed_growth = handoff is not None and stage in (21, 22)
    strike_name = "objective-1" if objectives else "page-1"
    target_phases = stage21_target_phases(install, handoff, chapter, actor_slot) if stage == 21 and timed_growth else None
    adjacent = recording.parent / "stage2-strike-adjacent"
    if stage == 2 and adjacent != recording and (adjacent / "SHA256SUMS").is_file():
        branch = json.loads((adjacent / "report.json").read_bytes())
        extra, files = recorded_dialogue_phases(adjacent, "stage2-victory-dialogue", program_sha=media(original)["FDPS.EXE"],
                                                fixture_sha=original["fixture"]["sha256"], pages=victory_pages, names=battle_names)
        assert (adjacent / "dosbox.conf").read_bytes().split(b"[autoexec]", 1)[0] == settings
        assert media(branch).keys() == media_names and media(branch) == media(original) and branch["tracks"] == initial_tracks
        assert (branch["victory_script"], branch["attack"]) == (script, original["attack"])
        assert [row["page"] for row in branch["objective_responses"]] == list(objectives)
        assert branch["strike_timing"]["next_color"]
        inputs += files + reference_entries(adjacent, [adjacent / "dosbox.conf"])
        other_phases.append((adjacent, extra))
    for source, extra in other_phases:
        for name in battle_names:
            for digest, filename in extra[name].items():
                phases[name].setdefault(digest, (source / filename).as_posix())
    if checkpoints is not None:
        available = battle_names | (chapter_names if handoff else set())
        assert stage in (20, 21, 22, 23, 27, 28) and checkpoints <= available, (stage, sorted(checkpoints - available))
    verify(inputs)
    artifacts.mkdir(parents=True, exist_ok=True)
    prefix = f"stage{stage}-" if checkpoints is None else f"focused-stage{stage}-"
    work = Path(tempfile.mkdtemp(prefix=prefix, dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts
    initial = fixture.read_bytes()
    report = {"passed": False, "keys": [], "processes": [], "capture": {}, "matches": {}, "missing": [],
              "sources": [dict(path=str(p), sha256=e["sha256"]) for p, e in inputs]}
    if checkpoints is not None:
        report["requested_checkpoints"] = sorted(checkpoints)
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report,
                            trace=bool(terrain_clocks) or timed_growth or stage in (27, 28)) as (controls, press, wait_for, log, save):
            cx, cy = seed[0x30c8:0x30ca]
            ax, ay = seed[start:start + 2]
            horizontal = 1 if ax >= cx else -1
            route = [("RIGHT" if horizontal == 1 else "LEFT", x, cy) for x in range(cx + horizontal, ax + horizontal, horizontal)]
            vertical = 1 if ay >= cy else -1
            route.extend(("DOWN" if vertical == 1 else "UP", ax, y) for y in range(cy + vertical, ay + vertical, vertical))
            for key, x, y in route[:-1]:
                press(key, f"FDPS field cursor ({x},{y})")
            if stage == 9:
                assert (cx, cy) == (ax, ay) and not route
                actions = [("movement", "ENTER", f"FDPS field movement ready at {hero}"),
                           ("exit-cell", "DOWN", "FDPS field cursor (3,23)"),
                           ("unit-menu", "ENTER", "FDPS field unit menu ready"),
                           ("wait", "DOWN", "FDPS field menu choice=3")]
            else:
                actions = [("actor", route[-1][0], f"FDPS field cursor {hero}"),
                           ("movement", "ENTER", f"FDPS field movement ready at {hero}"),
                           ("attack-menu", "ENTER", "FDPS field unit menu ready choice=0"),
                           ("target", "ENTER", f"FDPS field target ready at {target}")]
                actions += [("attack-menu", "ESC", "FDPS field unit menu ready choice=0"),
                            ("target", "ENTER", f"FDPS field target ready at {target}")] * 4
            actions += [(f"objective-{i}", "ENTER", "FDPS opening dialogue ") for i in objectives]
            if replace_loot:
                actions.append(("loot-choice", "ENTER", "FDPS field loot replacement prompt"))
            actions += [(f"page-{i}", "ESC" if replace_loot and i == 1 else "ENTER", "FDPS opening dialogue ") for i in victory_pages]
            # 长胜利剧情在已停住的对白页换 WGC 会话，每次按键都属于一个明确的采集区间。
            count = len(actions) - pages + 12 if pages > 24 else len(actions)
            if timed_growth:
                count = 12
            elif stage == 22:
                count = 9
            elif stage == 25:
                count = 12 + len(objectives)
            elif stage == 23:
                count = 12
            battle_series = []
            report["intervals"] = {}
            for offset in range(0, len(actions), count):
                cap = report["capture"] if not offset else report.setdefault(f"battle_{offset}_capture", {})
                label = "battle" if not offset else f"battle-{offset}"
                starts = []
                if timed_growth and actions[offset][0] == strike_name:
                    # 选敌等候可能超过单次 WGC 时限，先等到预计按键前约三秒再开连拍。
                    growth_input(controls, log, install, seed, decode_save(handoff / saved_file),
                                 actor_slot, target_phases, prepare_capture=True)
                with capture_series(controls, label, cap, size=(640, 400), interval_ms=25,
                                    max_ms=120000, frame_limit=3500) as folder:
                    if stage == 9 and not offset:
                        starts.append(("actor", 0))
                        time.sleep(3)
                    for name, key, marker in actions[offset:offset + count]:
                        if stage == 2 and name == "objective-1" and original.get("strike_input_frames"):
                            report["strike_timing"] = wait_for_strike_palette(
                                folder, recording, original["strike_input_frames"], controls.trace)
                        if terrain_clocks and name == "page-1":
                            report["terrain_input"] = wait_stage20_strike(controls, log, terrain_clocks["victory"]["terrain_phase"])
                        long_scene = (stage, name) in ((18, "page-1"), (19, "page-2"), (22, "page-5"),
                                                       (23, "page-1"), (24, "page-42"))
                        if timed_growth and name == strike_name:
                            at = log.stat().st_size
                            with controls.pulse_session():
                                timing = growth_input(controls, log, install, seed, decode_save(handoff / saved_file),
                                                      actor_slot, target_phases)
                            report["growth_input"] = timing
                            wait_for("FDPS field level ready ", at)
                            delivered = log.read_bytes()[at:].decode("utf-8")
                            rolled = re.findall(r"FDPS field level ready .*?RNG=0x([0-9a-f]+)", delivered)
                            assert int(rolled[-1], 16) == timing["growth_rng"], (rolled[-1], timing)
                            confirmed, = re.findall(r"FDPS field target confirmed clock=(\d+) palette=(\d+) ", delivered)
                            timing["actual_target_clock"], timing["actual_target_palette"] = map(int, confirmed)
                            wait_for(marker, at)
                            starts.append((name, timing["delivery"]["down_tick_ms"]))
                        else:
                            starts.append((name, press(key, marker, 85 if long_scene else 35)))
                        if terrain_clocks and name == "page-1":
                            victory = re.search(r"FDPS field victory ICONANI\.VFS/WIN20\.DAT [^\n]*?palette=(\d+)",
                                                log.read_text(encoding="utf-8"))
                            assert victory and int(victory[1]) == terrain_clocks["victory"]["terrain_phase"], report["terrain_input"]
                        assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                        if stage == 2 and name == "movement":
                            time.sleep(6)
                        elif stage == 27 and name == "movement":
                            time.sleep(8)
                        else:
                            time.sleep(1.65 if name.startswith("page-") else 2.45)
                        if stage == 2 and name == "objective-1":
                            report["first_objective"] = match_recorded_frame(folder, starts[-1][1], phases[name], recording)
                end = cap["frames"][-1]["arrival_tick_ms"] + 1
                ranges = {}
                for (name, first), (_, last) in zip(starts, starts[1:] + [("", end)], strict=True):
                    ranges.setdefault(name, []).append([first, last])
                if replace_loot and "loot-choice" in ranges:
                    # 自动接收和放弃道具均出现在同一次按键内，另行核对四帧的先后。
                    ranges["loot-received"] = ranges["loot-choice"]
                    ranges["loot-discarded"] = ranges["page-1"]
                elif stage == 23 and "page-1" in ranges:
                    ranges["loot-received"] = ranges["page-1"]
                report["intervals"].update(ranges)
                battle_series.append((folder, cap, ranges))
            text = log.read_text(encoding="utf-8")
            before, marker, after = text.partition(f"FDPS field victory ICONANI.VFS/{script} ")
            assert marker and before.count("FDPS opening dialogue ") == len(objectives) and after.count("FDPS opening dialogue ") == pages
            if stage == 2:
                assert before.count("FDPS field victory dialogue fragment=13") == 1
            if stage == 21:
                assert before.count("FDPS fallen event 32 dialogue fragment=18") == (actor_slot == 3)
            if stage == 22:
                lines = re.findall(r"FDPS fallen event 33 dialogue fragment=(\d+)", before)
                assert lines == (["26", "27"] if actor_slot == 3 else ["26"])
                living = sum(not seed[i+6] and not seed[i+5] & 1 for i in range(0x12a3, 0x12a3 + 43 * 80, 80))
                assert re.findall(r"FDPS field units removed: (\d+) ", before) == ["1", str(living)]
            tracks = played_tracks(text, cd1, cd2, disc_number)
            native_tracks = original["tracks"]
            if stage == 24:
                assert "FDPS fallen unit=12 dialogue fragment=25" in before and "FDPS field collapse: 38 units" in before
            if stage == 25:
                assert before.index("FDPS fallen unit=12 dialogue fragment=13") < before.index("FDPS field victory story fragment=24")
                assert native_tracks[:2] == [2, 2]
                native_tracks = [2] + [n for i, n in enumerate(native_tracks) if not i or native_tracks[i - 1] != n]
            if stage in (11, 12, 14, 15, 16, 18, 19, 20, 21, 22, 23, 24, 27, 28):
                native_tracks = [n for i, n in enumerate(native_tracks) if not i or native_tracks[i - 1] != n]
            if replace_loot:
                item = original["loot"]["item"]
                assert before.index(f"FDPS field loot ready actor={actor_slot} kind=0 value={item} ") < before.index(
                    "FDPS field loot replacement prompt") < before.index("FDPS field loot discarded")
            assert tracks == native_tracks == initial_tracks
            report["victory_tracks"] = tracks
            if stage == 9:
                assert "FDPS field wait committed at (3,23)" in before
                assert "FDPS field collapse: 8 units" in before and "FDPS field units removed: 8 " in before
                retreat = re.findall(r"FDPS field SFX (\S+) frame=(\d+)", before)
                assert retreat == [("MISC.VFS/BASEANI.VFS/EXPLO.SAF", "2")]
                report["effects"] = {"retreat": retreat}
            else:
                report["effects"] = attack_effects(install, fixture, text, actor_slot,
                                                   collapses=2 if stage in (22, 24, 25) or (stage == 21 and actor_slot == 3) else 1)
            interlude_marker = (f"FDPS interlude SAVE.CEL stage={next_stage}" if interlude == "interlude-save" else
                                "FDPS village VILLAGE.CEL selection=0")
            actions = [(interlude, "ENTER", interlude_marker)]
            actions += [(f"chapter-{i}", "ESC" if interlude == "interlude-save" and i == 1 else "ENTER",
                         "FDPS opening dialogue ") for i in entry_pages]
            if stage == 10:
                for fragment in rooms:
                    key = "ESC" if fragment in (19, 21) else "ENTER"
                    marker = f"FDPS opening choice fragment={fragment}" if fragment in (16, 19) else "FDPS opening dialogue "
                    actions.append((f"room-{fragment}", key, marker))
            actions += [("field", "ENTER", "FDPS first field ready"),
                        (moved, direction, f"FDPS field cursor ({moved_cell[0]},{moved_cell[1]})")]
            # 一次 WGC 会话最多 120 秒。长章序及房间询问前在等键页切换，保留完整可操作战场。
            count = 24 if chapter_count > 32 else len(actions)
            if stage == 14:
                # ICON15 第 1、11 页前各有一段约 35 秒的编队演出。
                count = 11
            if stage == 23:
                count = 14
            if rooms:
                count = 1 + chapter_count
            chapter_series = []
            for first in range(0, len(actions), count):
                keys = actions[first:first + count]
                cap, ticks = {}, []
                label = {0: "chapter", count: "chapter-next"}.get(first, f"chapter-{first}")
                series = nullcontext()
                if handoff:
                    report[label.replace("-", "_") + "_capture"] = cap
                    series = capture_series(controls, label, cap, size=(640, 400), interval_ms=25,
                                            max_ms=120000, frame_limit=3500)
                with series as directory:
                    for name, key, marker in keys:
                        # ICON28 从章间存档关闭到首段对白，原版实跑约 39 秒。
                        long_entry = (stage, name) in ((14, "chapter-1"), (14, "chapter-11"), (27, "chapter-1"))
                        timeout = 100 if (stage, name) == (24, "chapter-1") else 65 if long_entry else 35
                        tick = press(key, marker, timeout)
                        if handoff:
                            ticks.append((name, tick))
                            assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                            time.sleep(4.5 if name.startswith("field") or name == "interlude-save" else 1.65)
                if handoff:
                    chapter_series.append((directory, cap, ticks))
            assert save.read_bytes() == initial
            text = log.read_text(encoding="utf-8")
            assert f"FDPS chapter entry ICONANI.VFS/ICON{next_stage:02d}.DAT" in text
            assert text.count("FDPS opening dialogue ") == len(objectives) + pages + chapter_count + (2 if stage == 10 else 0)
            if stage in (20, 22) and handoff and "terrain_clocks" in chapter:
                # 原版在胜利末页和指定的章序对白等键时读取地形相位，SDL 在同一页展开时记录。
                victory, entry = text.split(f"FDPS chapter entry ICONANI.VFS/ICON{next_stage:02d}.DAT")
                pattern = r"FDPS opening dialogue 0x[0-9a-f]+ palette=(\d+)"
                chapter_palettes = re.findall(pattern, entry)
                assert len(chapter_palettes) == chapter_count
                phases_at_page = {"victory": int(re.findall(pattern, victory)[-1])}
                phases_at_page.update({f"chapter-{i}": int(p) for i, p in enumerate(chapter_palettes, 1)})
                report["terrain_clocks"] = {
                    name: {"original": state["terrain_phase"], "sdl": phases_at_page[name]}
                    for name, state in chapter["terrain_clocks"].items()}
                report["terrain_entry_world"] = chapter_entry_world_trace(entry)
            report["story_effects"] = story_effects(install, text, script, f"ICON{next_stage:02d}.DAT")
            report["all_tracks"] = played_tracks(text, cd1, cd2, disc_number)
            if handoff:
                original_tracks = chapter["all_tracks"]
                if stage == 6:
                    # 原版驱动每圈重播都登记第 18 轨，SDL 在同一条 Ogg 流内循环。
                    assert set(original_tracks[4:-2]) == {18}
                    original_tracks = original_tracks[:4] + [18] + original_tracks[-2:]
                elif stage in (14, 15):
                    # ICON15、ICON16 及其首回合分别请求第 14 轨，DOS 光驱还会循环同一轨。
                    prefix = 3 if stage == 15 else 4
                    assert len(original_tracks[prefix:]) >= 2 and set(original_tracks[prefix:]) == {14}
                    _, entry = text.split(f"FDPS chapter entry ICONANI.VFS/ICON{next_stage:02d}.DAT", 1)
                    story, field = entry.split(f"FDPS opening battle stage={next_stage} ", 1)
                    assert re.findall(r"FDPS CD source CD1/(\d+)", story) == ["14"]
                    assert re.findall(r"FDPS CD source CD1/(\d+)", field) == ["14"]
                    original_tracks = original_tracks[:prefix] + [14, 14]
                elif stage in (2, 3, 4, 5, 8, 9, 10, 11, 12, 16, 18, 19, 21, 22, 23, 24, 27, 28):
                    original_tracks = [n for i, n in enumerate(original_tracks) if not i or original_tracks[i-1] != n]
                elif stage == 25:
                    assert original_tracks[:2] == [2, 2]
                    original_tracks = [2] + [n for i, n in enumerate(original_tracks) if not i or original_tracks[i-1] != n]
                elif stage == 20:
                    # WIN20 和 ICON21 分别请求 CD2 第 11 轨，两次请求之间经过章间存档。
                    after_victory = original_tracks[len(chapter["tracks"]):]
                    assert original_tracks[:len(chapter["tracks"])] == chapter["tracks"]
                    after_victory = [n for i, n in enumerate(after_victory) if not i or after_victory[i-1] != n]
                    assert after_victory == [11, 6]
                    original_tracks = initial_tracks + after_victory
                assert report["all_tracks"] == original_tracks
            save_start = log.stat().st_size
            for key, marker in (("ENTER", "FDPS field system menu ready"), ("ENTER", "FDPS field save menu ready"),
                                ("LEFT", "FDPS field menu choice=1"), ("ENTER", "FDPS field question fragment=499"),
                                ("ENTER", "FDPS field active save written")):
                press(key, marker)
            plain = decode_save(save)
            assert plain[0x30c3:0x30c6] == bytes((1, actors, next_stage)) and plain[0x30cc] == roster
            if stage == 10:
                assert plain[0x12a3 + 80 * 9 + 8] == 112 + room
            assert plain[0x30c8:0x30ca] == bytes(moved_cell) and plain[0x312b:0x59a3] == seed[0x312b:0x59a3]
            report["saved"] = fact(save)
            if stage in (4, 10) and handoff:
                wait_for("FDPS first field ready", save_start)
                next_cursor = f"FDPS field cursor ({moved_cell[0] + 1},{moved_cell[1]})"
                press("RIGHT", next_cursor)
                for key, marker in (("ENTER", "FDPS field system menu ready"), ("ENTER", "FDPS field save menu ready"),
                                    ("RIGHT", "FDPS field menu choice=2"), ("ENTER", "FDPS field question fragment=517")):
                    press(key, marker)
                cap = report["reload_capture"] = {}
                with capture_series(controls, "reload", cap, size=(640, 400), interval_ms=25, max_ms=30000, frame_limit=900) as reload_folder:
                    tick = press("ENTER", "FDPS first field ready")
                    assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                    report["reloaded"] = match_recorded_frame(reload_folder, tick, chapter_phases["field-right"], handoff)
                    press("RIGHT", next_cursor)
                assert fact(save) == report["saved"]
        for directory, cap, ranges in battle_series:
            ranges = checkpoint_ranges(ranges, checkpoints)
            compare_frames(directory, cap["frames"], ranges, phases, recording, report)
            if stage == 27 and "movement" in ranges and "movement" in report["missing"]:
                match = match_move_hud(install, stage, seed[start:start + 80], directory, cap["frames"],
                                       ranges["movement"], phases["movement"], recording)
                if match:
                    report["matches"]["movement"] = match
                    report["missing"].remove("movement")
        if loot and not report["missing"]:
            loot_pages = (*loot, "page-1")
            if checkpoints is None or set(loot_pages) <= checkpoints:
                ordered = [report["matches"][name]["candidate"] for name in loot_pages]
                assert ordered == sorted(set(ordered))
            char_id = seed[start + 8]
            member, = (plain[i:i+80] for i in range(0x8a3, 0x8a3 + 80 * plain[0x30cc], 80) if plain[i+8] == char_id)
            expected_bag = seed[start+10:start+26] if replace_loot else seed[start+10:start+24] + bytes((0, original["loot"]["item"]))
            assert member[10:26] == expected_bag
        chapter_captures = []
        if handoff:
            report["chapter_reference"] = str(handoff)
            report["chapter_intervals"] = {}
            native_save = expected_save = decode_save(handoff / saved_file)
            project_growth = stage in (3, 23, 27, 28) or (stage, actor_slot) in ((24, 1), (25, 0))
            if project_growth:
                expected_save, report["growth_projection"] = project_handoff_growth(install, seed, native_save, text)
            for directory, cap, ticks in chapter_series:
                end = cap["frames"][-1]["arrival_tick_ms"] + 1
                ranges = {name: [[first, last]] for (name, first), (_, last) in
                          zip(ticks, ticks[1:] + [("", end)], strict=True)}
                report["chapter_intervals"].update(ranges)
                ranges = checkpoint_ranges(ranges, checkpoints)
                compare_frames(directory, cap["frames"], ranges, chapter_phases, handoff, report)
                if project_growth and stage in (3, 25, 28) and "field" in ranges and "field" in report["missing"]:
                    match = match_move_hud(install, next_stage, native_save[0x12a3:0x12f3], directory,
                                           cap["frames"], ranges["field"], chapter_phases["field"], handoff,
                                           projected_hp=report["growth_projection"]["modeled_max_hp"])
                    if match:
                        report["matches"]["field"] = match
                        report["missing"].remove("field")
                if checkpoints is not None:
                    chapter_captures.append((directory, cap, ranges))
                if stage == 13 and "chapter-5" in ranges:
                    action = text.split("FDPS chapter entry ICONANI.VFS/ICON14.DAT", 1)[1]
                    report["scripted_ray"] = compare_scripted_ray(install, directory, cap["frames"], ranges["chapter-5"][0],
                                                                  ray_reference, motion, action)
            compare_save(plain, expected_save, seed, install, report)
            if project_growth:
                comparison = report["save_comparison"]
                comparison["projected_differences"] = comparison["differences"]
                comparison["differences"] = [{"offset": i, "original": original, "sdl": expected}
                                             for i, (original, expected) in enumerate(zip(native_save, expected_save, strict=True))
                                             if original != expected]
        verify(inputs)
        if checkpoints is not None:
            assert checkpoints <= report["matches"].keys() | set(report["missing"])
            for directory, cap, ranges in battle_series + chapter_captures:
                retain_checkpoint_frames(directory, cap["frames"], checkpoint_ranges(ranges, checkpoints), report)
        assert not report["missing"], report["missing"]
        for series, _, _ in ([] if checkpoints is not None else battle_series + chapter_series):
            keep = {m["candidate"] for m in report["matches"].values() if m["series"] == series.name}
            if stage == 13 and any(series == path for path, _, _ in chapter_series):
                ray = report["scripted_ray"]
                keep.update(ray["flash"] + ray["number_frames"])
                keep.update(row["candidate"] for matches in ray["matches"].values() for row in matches)
            if series == battle_series[0][0] and "strike_timing" in report:
                keep.add(report["strike_timing"]["candidate"])
                keep.add(report["first_objective"]["candidate"])
            for path in series.glob("frame*.png"):
                assert path.resolve(strict=True).parent == series
                if path.name not in keep:
                    path.unlink()
        if "reloaded" in report:
            for path in reload_folder.glob("frame*.png"):
                assert path.resolve(strict=True).parent == reload_folder
                if path.name != report["reloaded"]["candidate"]:
                    path.unlink()
        report["passed" if checkpoints is None else "focused_passed"] = True
        print(f"{script}: {len(report['matches'])} exact 640x400 checkpoints, {chapter_count + len(rooms)} stage-{next_stage} chapter pages, "
              f"{actors} actors and {roster} party members saved")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("app", "driver", "artifacts", "install", "cd1", "cd2", "fixture", "recording"):
        parser.add_argument(name, type=Path)
    parser.add_argument("handoff", type=Path, nargs="?")
    parser.add_argument("--checkpoint", action="append", help="Compare and retain only the named checkpoint (repeatable)")
    args = parser.parse_args()
    checkpoints = set(args.checkpoint) if args.checkpoint is not None else None
    paths = {name: path.resolve() if path is not None else None for name, path in vars(args).items() if name != "checkpoint"}
    owned_job_required()
    run(**paths, checkpoints=checkpoints)
