"""Replay original landing saves and compare the original WGC checkpoints."""
from bisect import bisect_right
import json
import os
from pathlib import Path
import re
import sys
from zlib import crc32
import tempfile
import time

from PIL import Image, ImageChops

from launcher_windows_test import ROOT
from fdps.index_inputs import archived_entries
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_window_support import capture_series, check_fmv_audio_source, skip_opening, wait_for_wgc_frame
from fdps_reference_art_phases import (arrival35_move_variants, arrival39_sprite_variants, arrival41_shadow,
                                       dialogue_arrow, dialogue_variants, observed_dialogue, observed_field, phase_planes)
from fdps_reference_cd2_field_window import SIZE
from fdps_reference_defeat_window import reference_entries
from fdps_reference_first_victory_window import compare_checkpoint, reference_frames, unit_hud_frames
from fdps_reference_palette import indexed_frame, original_vga_plane, terrain_palette, terrain_palette_frame
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


WAIT_PALETTES = re.compile(r"FDPS field unit menu waiting choice=3 palette=(\d+) draw_ns=\d+ highlight=(\d+)")


def movement_phase_frames(output, frames, directory, frequency, weights):
    anchor = re.search(r"FDPS field scanout free-field .*?time_ns=(\d+) counter=(\d+)", output)
    reference_ns, counter = map(int, anchor.groups())
    draw_ns = [int(ready) for ready in re.findall(r"FDPS field landing draw .*? ready_ns=(\d+)", output)]
    for row in frames:
        presented = row["wgc_timestamp_100ns"] * 100 + reference_ns - counter * 1_000_000_000 // frequency
        index = bisect_right(draw_ns, presented) - 1
        if not 0 <= index < len(draw_ns) - 1:
            continue
        # 每次绘制先增加一次相位。只使用前后相邻绘制权重相同的实窗帧。
        weight = weights[((21 + index) % 56) // 4]
        if weight == weights[((22 + index) % 56) // 4]:
            yield directory / row["file"], weight


def last_actor_hold_frames(output):
    # sub_38B60 @0x38c76 在片段 24 和 25 之间提交 12 帧。
    hold = output.split("FDPS field landing event=35 fragment=24 ", 1)[1]
    hold = hold.split("FDPS field landing event=35 fragment=25 ", 1)[0]
    return len(re.findall(r"^FDPS field focus frame=\d+ ", hold, re.MULTILINE))


def run(app, driver, artifacts, install, cd1, cd2, reference):
    protected = (install, cd1, cd2, reference, (ROOT / "original_game").resolve())
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts/runs").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt, fixture, tracks = (reference / name for name in ("report.json", "dos/FDE.SAV", "cd-tracks.txt"))
    original = json.loads(receipt.read_bytes())
    case, outcome = original["fixture"], original["arrival"]
    code, stage, disc = (case[key] for key in ("code", "stage", "disc"))
    assert original["passed"] and outcome["code"] == code and fact(fixture)["sha256"] == case["fixture_sha256"]
    x, y = case["target"]
    tag = f"arrival-{code}"
    names = reference_frames(reference, original)
    commands = [f"{tag}-move", f"{tag}-wait"] if case["mode"] else [f"{tag}-confirm"]
    pages = list(names)[2 + len(commands):]
    assert list(names)[:2 + len(commands)] == ["title", f"{tag}-field", *commands]
    assert [name for name in pages if "-page-" in name] == [
        f"{tag}-page-{i}" for i in range(1, outcome["pages"] + 1)]
    assert [name for name in pages if "-choice-" in name] == [
        f"{tag}-choice-{i}" for i in range(1, len(outcome["choices"]) + 1)]
    highlight_only = f"{tag}-wait" if code == 39 else None
    indexed = {row["name"]: reference / f"{row['name']}-{row['guest_sample']}.vga"
               for row in original["checkpoints"] if "guest_sample" in row and
               (row["name"] == highlight_only or stage == 22 and
                (row["name"].endswith(("-field", "-wait")) or "-page-" in row["name"]))}
    arrow_pages = {row["name"]: reference / f"{row['name']}-{row['guest_sample']}.vga"
                   for row in original["checkpoints"] if code in (35, 38, 41) and row.get("name") in pages and
                   "-page-" in row["name"]}
    sprite_pages = {row["name"]: reference / f"{row['name']}-{row['guest_sample']}.vga"
                    for row in original["checkpoints"] if code == 39 and row.get("name") in (f"{tag}-page-4", f"{tag}-page-6")}
    sprite_actor_files = (reference / "EVENT-BEFORE-ACTORS.BIN", reference / "EVENT-AFTER-ACTORS.BIN") if sprite_pages else ()
    move_name = f"{tag}-move"
    move_raw = next((reference / f"{move_name}-{row['guest_sample']}.vga" for row in original["checkpoints"]
                     if code == 35 and row.get("name") == move_name), None)
    field_name = f"{tag}-field"
    shadow_field = next((reference / f"{field_name}-{row['guest_sample']}.vga" for row in original["checkpoints"]
                         if code == 41 and row.get("name") == field_name), None)
    sources = reference_entries(reference, (receipt, fixture, tracks, *names.values(), *indexed.values(),
                                           *arrow_pages.values(), *sprite_pages.values(), *sprite_actor_files))
    if shadow_field:
        sources.extend(reference_entries(reference, (shadow_field,)))
    if move_raw:
        sources.extend(reference_entries(reference, (move_raw,)))
    inserted = cd1 if disc == 1 else cd2
    track_ids = re.findall(r"^CDROM: Playing track # (\d+)\b", tracks.read_text("ascii"), re.MULTILINE)
    assert len(track_ids) >= 2 and track_ids[0] == "2"
    audio = [(track.zfill(2), (inserted / f"audio/track{track.zfill(2)}.ogg").resolve(strict=True)) for track in track_ids]
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    sources.extend((install / name, record) for name, record in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    sources.append((inserted / "PACK.VFS", identity["disc"][str(disc)]["pack"]))
    sources.extend((path, fact(path)) for path in (app, driver, inserted / "FD1.VID", inserted / "FD1.AUD",
                                                  *(path for _, path in audio)))
    verify(sources)
    expected = {}
    for name, path in names.items():
        with Image.open(path) as image:
            assert image.size == SIZE
            expected[name] = image.convert("RGB")
    executable = (install / "FDPS.EXE").read_bytes() if indexed else b""
    arrow, shadows = None, {}
    camera = (0, 480)  # Original MAP25 fixture at cursor (6,24).
    if arrow_pages:
        misc = dict(archived_entries((install / "MISC.VFS").read_bytes(), "MISC.VFS", ".CEL"))
        arrow = dialogue_arrow(misc)
    if shadow_field:
        dac, plane = original_vga_plane(shadow_field.read_bytes(), expected[field_name])
        patches = arrival41_shadow(install, misc, dac, plane, original["states"]["loaded-field"]["units"][0], camera)
        shadows = {crc32(pixels): (pixels, {"shadow": pose}) for pose, pixels in phase_planes(plane, patches)}
    phase_frames = {}
    hud_unit = None
    if code in (22, 35, 38, 39):
        offset = 0x12a3 + 80 * case["mover"]
        hud_unit = decode_save(fixture)[offset:offset + 80]
        assert list(hud_unit[:2]) == case["cursor"]
    sprite_phases = {}
    if sprite_pages:
        before, after = (path.read_bytes() for path in sprite_actor_files)
        assert len(before) == len(after) == 80 * outcome["counts"][0] == 80 * outcome["counts"][1]
        actor = before[12 * 80:13 * 80]
        assert actor == after[12 * 80:13 * 80]
        sprite_camera = tuple(24 * cell for cell in decode_save(fixture)[0x30c6:0x30c8])
        for name, path in sprite_pages.items():
            sprite_dac, sprite_plane = original_vga_plane(path.read_bytes(), expected[name])
            sprite_phases[name] = arrival39_sprite_variants(install, actor, sprite_camera, sprite_plane, sprite_dac)
    move_phases = {}
    if move_raw:
        # sub_2C330 的 14 段混色权重直接取自已校验的 FDPS.EXE。
        strength = executable[0x2a480:0x2a48e]
        assert strength == bytes((2, 3, 4, 5, 6, 7, 7, 7, 6, 5, 4, 3, 2, 2))
        move_weights = tuple(16 - value for value in strength)
        move_dac, move_plane = original_vga_plane(move_raw.read_bytes(), expected[move_name])
        move_phases = arrival35_move_variants(install, decode_save(fixture), move_plane, move_dac, move_weights)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f"{tag}-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts and not any(work.is_relative_to(path) for path in protected)
    save, config, log = (work / name for name in ("FDE.SAV", "reference.cfg", "run.log"))
    initial = fixture.read_bytes()
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="app=trace,audio=debug", SDL_PREFERRED_LOCALES="zh_CN")
    command = [str(app), "--config", str(config), "--insert-disc", str(disc)]
    report = dict(stage=stage, event=code, starting_disc=disc, fixture=fact(fixture), processes=[], keys=[],
                  series={}, checkpoints=[], passed=False)

    def seen(message, count=1):
        deadline = time.monotonic() + 12
        while process.poll() is None and time.monotonic() < deadline:
            output = log.read_text(encoding="utf-8")
            if output.count(message) >= count:
                return output
            time.sleep(.012)
        raise AssertionError(f"Missing game response {message!r}: {log}")

    def key(name):
        controls.key(name, pulse_ms=8)
        delivery = report["keys"][-1]["delivery"]
        assert delivery["qpc_valid"] and int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16), delivery
        return delivery

    def arrow_variants(name, terrain=None):
        dac, plane = original_vga_plane(arrow_pages[name].read_bytes(), expected[name])
        if terrain is not None:
            dac, _ = terrain_palette(executable, dac, stage, terrain)
        return dialogue_variants(plane, dac, arrow, ())

    def sample(name, start, wait=2.8, terrain=None, highlight=None):
        image = expected[name]
        if name in indexed:
            image, phases = terrain_palette_frame(executable, indexed[name].read_bytes(), image, stage, terrain, highlight)
            phase_frames[name] = (image, phases)
        alternatives = tuple(variant for variant, _ in arrow_variants(name, terrain)) if name in arrow_pages else ()
        if name in sprite_phases:
            alternatives = tuple(variant for variant, _ in sprite_phases[name])
        if name == move_name and move_phases:
            alternatives = tuple(move_phases.values())
        if name == field_name and hud_unit:
            alternatives = unit_hud_frames(install, stage, hud_unit, image)
        if name == field_name and shadows:
            alternatives = tuple(indexed_frame(pixels, dac) for pixels, _ in shadows.values())
        wait_for_wgc_frame(folder, image, wait, after_ms=start["down_tick_ms"] if start else 0,
                           additional=alternatives)
        return start["down_qpc"] if start else 0

    try:
        with running(command, work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            report["startup_audio"] = check_fmv_audio_source(log, inserted / "FD1.AUD")
            seen(f"FDPS CD source CD{disc}/02 ")
            record = report["series"]
            ranges = []
            with (controls.pulse_session(),
                  capture_series(controls, "landing", record, size=SIZE, interval_ms=8,
                                 max_ms=min(120000, 24000 + (5000 if arrow_pages else 2600) * len(pages)),
                                 frame_limit=3600) as folder):
                sample("title", None)
                down = key("DOWN")
                ranges.append(("title", 0, down["down_qpc"]))
                key("DOWN")
                loaded = key("ENTER")
                seen("FDPS first field ready")
                first_copy = seen("FDPS first field copy ")
                phase, field_counter = map(int, re.search(
                    r"FDPS first field copy palette=(\d+) .* counter=(\d+)", first_copy).groups())
                report["first_field_counter"] = field_counter
                start = sample(field_name, loaded, terrain=phase)
                opened = key("ENTER")
                ranges.append((field_name, start, opened["down_qpc"]))
                if case["mode"]:
                    seen("FDPS field movement ready")
                    dx, dy = x - case["start"][0], y - case["start"][1]
                    moved = key({(-1, 0): "LEFT", (1, 0): "RIGHT", (0, -1): "UP", (0, 1): "DOWN"}[dx, dy])
                    start = sample(f"{tag}-move", moved)
                    walked = key("ENTER")
                    ranges.append((f"{tag}-move", start, walked["down_qpc"]))
                    selected = original["landing_command"]["initial_selection"]
                    seen(f"FDPS field unit menu ready choice={selected} ")
                    wait = walked
                    if selected != 3:
                        wait = key("DOWN")
                        seen("FDPS field menu choice=3")
                    wait_name = f"{tag}-wait"
                    if wait_name in indexed:
                        output = seen("FDPS field unit menu waiting choice=3 ")
                        terrain, highlight = map(int, WAIT_PALETTES.search(output).groups())
                        start = sample(wait_name, wait, terrain=None if wait_name == highlight_only else terrain,
                                       highlight=highlight)
                    else:
                        start = sample(wait_name, wait)
                    accepted = key("ENTER")
                    ranges.append((f"{tag}-wait", start, accepted["down_qpc"]))
                    seen(f"FDPS field wait committed at ({x},{y})")
                else:
                    seen("FDPS field system menu ready")
                    key("LEFT")
                    seen("FDPS field menu choice=1")
                    asked = key("ENTER")
                    seen("FDPS field end turn asks")
                    start = sample(f"{tag}-confirm", asked)
                    accepted = key("ENTER")
                    ranges.append((f"{tag}-confirm", start, accepted["down_qpc"]))
                    seen(f"FDPS field arrival event={code} cell=({x},{y})")
                page_index = choice_index = refusals = 0
                for page in pages:
                    choice = "-choice-" in page
                    if choice:
                        seen("FDPS opening choice fragment=", choice_index + 1)
                        refused = outcome["choices"][choice_index]
                        choice_index += 1
                        refusals += refused
                    else:
                        page_index += 1
                        output = seen("FDPS opening dialogue ", page_index)
                    # 选项和箭头按 12 拍循环，小像按 16 拍循环。
                    # 覆盖共同的 48 拍周期，仍要求该页有整帧逐像素匹配。
                    terrain = int(re.findall(r"FDPS opening dialogue 0x[0-9a-f]+ palette=(\d+)",
                                             output)[page_index - 1]) if page in indexed else None
                    start = sample(page, accepted, 4.5 if page in arrow_pages else 2.05, terrain=terrain)
                    # sub_17990 @0x17c24 accepts Space and Delete.
                    accepted = key(("DELETE" if refused else "SPACE") if choice else "ENTER")
                    ranges.append((page, start, accepted["down_qpc"]))
                seen("FDPS field event dialogue finished", len(outcome["fragments"]))
                output = seen(f"FDPS field landing completed event={code} ")
                committed = re.findall(
                    rf"^FDPS field landing completed event={code} actor=(\d+) count=(\d+) funds=(\d+) "
                    r"state=(\d+) latch=(\d+) items=([0-9a-f]*)$", output, re.MULTILINE)
                assert len(committed) == 1, committed
                actor, count, funds, state, latch = map(int, committed[0][:5])
                items = list(bytes.fromhex(committed[0][5]))
                original_latch = outcome["latch"]
                assert (actor, count, funds, items) == (case["mover"], outcome["counts"][-1], outcome["funds"][-1],
                                                       outcome["items"][-1]), committed
                assert (state, latch) == ((255, 0) if original_latch is None else (original_latch, 1)), committed
                report["committed"] = dict(actor=actor, count=count, funds=funds, items=items, state=state, latch=latch)
                menu = "unit" if case["mode"] else "system"
                menu_frames = re.findall(rf"FDPS field {menu} menu copy phase=(open|confirm|close) radius=(\d+)", output)
                # sub_16130, sub_16200 and the close loop each publish one frame per step.
                expected_menu = [("open", radius) for radius in (1, 5, 9, 13, 17, 21, 24, 25)]
                expected_menu.append(("confirm", 24))
                expected_menu.extend(("close", radius) for radius in (23, 19, 15, 11, 7, 3))
                assert [(phase, int(radius)) for phase, radius in menu_frames] == expected_menu, menu_frames
                report["menu_frames"] = menu_frames
                fragments = re.findall(rf"FDPS field landing event={code} fragment=(\d+)", output)
                assert list(map(int, fragments)) == outcome["fragments"], fragments
                if case["mode"]:
                    wait_return = output.split(f"FDPS field wait committed at ({x},{y})", 1)[1]
                    before_dispatch = wait_return.split(f"FDPS field landing event={code} ", 1)[0]
                    assert "FDPS field free painting" not in before_dispatch, before_dispatch
                if code == 35:
                    phase = re.search(r"FDPS field unit menu input choice=3 confirm=1 .* palette=(\d+)\n", output)
                    assert phase
                    report["wait_terrain_phase"] = int(phase[1])
                    report["last_actor_hold_frames"] = last_actor_hold_frames(output)
                    assert report["last_actor_hold_frames"] == 12, report["last_actor_hold_frames"]
                assert output.count("FDPS opening dialogue ") == page_index
                assert output.count("FDPS opening choice refused=1") == refusals
                assert output.count("FDPS opening choice refused=0") == choice_index - refusals
                choice_sequence = re.findall(r"FDPS opening choice (fragment=|first frame copied |refused=)", output)
                assert choice_sequence == ["fragment=", "first frame copied ", "refused="] * choice_index, choice_sequence
                assert "FDPS disc prompt" not in output
                played = [(track, Path(path).resolve(strict=True)) for track, path in
                          re.findall(rf"FDPS CD source CD{disc}/(\d\d) (.+)", output)]
                assert played[:len(audio)] == audio, played
                report["cd_tracks"] = track_ids
            frequency = record["summary"]["qpc_frequency"]
            terrain_prefix = output.split("FDPS field movement ready", 1)[0]
            page_logs = output.split("FDPS opening dialogue ") if arrow_pages or sprite_phases else ()
            for name, start, end in ranges:
                if name == field_name:
                    # 只比较载入后已经提交光标的战场，阵营横幅的底图属于前一个状态。
                    start = max(start, field_counter)
                    candidates = [folder / row["file"] for row in record["frames"]
                                  if start * 10_000_000 <= row["wgc_timestamp_100ns"] * frequency < end * 10_000_000]
                else:
                    eligible = [row for row in record["frames"] if start <= row["arrival_qpc"] < end]
                    candidates = [folder / row["file"] for row in eligible]
                image, phases = phase_frames.get(name, (expected[name], None))
                move_weight = None
                if name == move_name and move_phases:
                    for path, weight in movement_phase_frames(output, eligible, folder, frequency, move_weights):
                        with Image.open(path) as shot:
                            if shot.convert("RGB").tobytes() == move_phases[weight].tobytes():
                                image, candidates, move_weight = move_phases[weight], [path], weight
                                break
                if phases and name in (field_name, f"{tag}-wait"):
                    # 读取本段实际提交的地形和高亮色位，整张画面仍须逐像素一致。
                    if name == field_name:
                        ground_phases = re.findall(r"FDPS field draw clock=\d+ palette=(\d+)", terrain_prefix)
                        observed = [(int(ground) // 4, None) for ground in ground_phases]
                    else:
                        observed = [(int(ground) // 4, int(highlight)) for ground, highlight in WAIT_PALETTES.findall(output)]
                    raw = indexed[name].read_bytes()
                    variants = {}
                    for ground, highlight in dict.fromkeys(observed):
                        terrain = None if name == highlight_only else ground * 4
                        variant, colors = terrain_palette_frame(executable, raw, expected[name], stage, terrain, highlight)
                        if name == field_name and hud_unit:
                            for pose, frame in enumerate(unit_hud_frames(install, stage, hud_unit, variant)):
                                variants[frame.tobytes()] = frame, dict(colors, hud=pose)
                        else:
                            variants[variant.tobytes()] = variant, colors
                    for path in candidates:
                        with Image.open(path) as shot:
                            match = variants.get(shot.convert("RGB").tobytes())
                        if match:
                            image, phases = match
                            candidates = [path]
                            break
                arrow_phase = None
                if name == field_name and shadows:
                    matched = observed_field(dac, shadows, executable, stage, output, candidates, "free-field", camera)
                    if matched:
                        path, image, phases = matched
                        candidates = [path]
                if name in arrow_pages:
                    page = int(name.rsplit("-", 1)[1])
                    terrain = phases["ground"]["candidate"] * 4 if phases else None
                    matched = observed_dialogue(candidates, arrow_variants(name, terrain), page_logs[page])
                    if matched:
                        path, image, arrow_phase = matched
                        candidates = [path]
                sprite_phase = None
                if name in sprite_phases:
                    page = int(name.rsplit("-", 1)[1])
                    matched = observed_dialogue(candidates, sprite_phases[name], page_logs[page], sprite_camera)
                    if matched:
                        path, image, sprite_phase = matched
                        candidates = [path]
                target = work / f"{name}.png"
                hud = unit_hud_frames(install, stage, hud_unit, image) if name == field_name and hud_unit and not phases else ()
                compare_checkpoint(name, names[name], image, target, candidates, report, variants=hud, phase_key="hud_phase")
                if arrow_phase:
                    report["checkpoints"][-1]["arrow_phase"] = arrow_phase
                if sprite_phase:
                    report["checkpoints"][-1]["sprite_phase"] = sprite_phase
                if move_weight is not None:
                    report["checkpoints"][-1]["range_weight"] = move_weight
                if phases:
                    with Image.open(target) as shot:
                        red, green, blue = ImageChops.difference(expected[name], shot.convert("RGB")).split()
                    delta = ImageChops.lighter(ImageChops.lighter(red, green), blue)
                    report["checkpoints"][-1].update(
                        palette_phases=phases, archived_rgb_differences=SIZE[0] * SIZE[1] - delta.histogram()[0])
            assert save.read_bytes() == initial
        verify(sources)
        mismatches = [row["name"] for row in report["checkpoints"] if row["different_pixels"]]
        exact = len(names) - len(mismatches)
        print(f"Original MAP{stage:02d} event {code}: {exact}/{len(names)} exact WGC checkpoints; "
              f"{outcome['pages']} pages; CD{disc} tracks {'/'.join(track_ids)}", flush=True)
        assert not mismatches, mismatches
        report["passed"] = True
    finally:
        if save.is_file() and save.read_bytes() == initial:
            save.unlink()
        if report["passed"]:
            assert folder.resolve(strict=True).parent == work
            for row in record["frames"]:
                (folder / row["file"]).unlink()
        (work / "report.json").write_text(json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    if len(sys.argv) != 8:
        raise SystemExit(2)
    run(*(Path(arg).resolve(strict=i != 2) for i, arg in enumerate(sys.argv[1:])))
