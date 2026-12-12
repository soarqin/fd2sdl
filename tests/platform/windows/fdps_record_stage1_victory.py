"""从原版存档打出最后一击，记录战场目标、胜利对白与下一关首回合。"""
import argparse
from contextlib import nullcontext
from hashlib import sha256
import json
from pathlib import Path
import re
import time

from PIL import Image

from fdps_dosbox_recording import read_field_snapshot, record_game, save_from_field
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps_reference_cel import cel_frame
from fdps_record_dialogue_pages import (fragment_pages, glyph_masks, keep_frame, record_key, record_response, record_victory_script,
                                        record_village_chapter, script_masks, terrain_hud_unit, text_mask, unselected_no_button)
from fdps_window_support import capture_series, reference_entries, wait_for_strike_palette


def record_chapter_entry_frames(folder, evidence, page_frames, start, settled):
    frames, order = {}, []
    with (folder / "frames.jsonl").open("rb") as index:
        for line in index:
            if not line.endswith(b"\n"):
                break
            row = json.loads(line)
            arrived = row["arrival_tick_ms"]
            if arrived < start:
                continue
            if arrived > settled:
                break
            with Image.open(folder / row["file"]) as image:
                assert image.size == (640, 400)
                full = image.convert("RGB")
            digest = sha256(full.tobytes()).hexdigest()
            if digest in page_frames:
                assert order, "No original chapter transition captured before the first dialogue"
                return {"frames": frames, "order": order, "first_dialogue_ms": arrived - start}
            keep_frame(frames, folder, row, full, evidence, "terrain-entry")
            order.append({"after_key_ms": arrived - start, "rgb_sha256": digest})
    raise AssertionError(("No original first dialogue frame in the chapter transition", folder))


def stage14_damage_display(install, evidence, motion):
    from fdps.check_le import read_model

    archive = install / "MISC.VFS"
    numbers = dict(iter_resources(archive, ".CEL"))["MISC.VFS/NUMBER.CEL"]
    dac = dict(iter_resources(archive, ".PAL"))["MISC.VFS/FDE.PAL"]
    item = dict(iter_resources(archive, ".DAT"))["MISC.VFS/ITEM.DAT"][99 * 23:100 * 23]
    assert item[13] == 30
    power = int.from_bytes(item[14:16], "little", signed=True)
    damage_rolls = {9 * power // 10 + power * roll // 1000: roll for roll in range(100)}
    palette = [tuple((v << 2) | (v >> 4) for v in dac[i:i + 3]) for i in range(0, len(dac), 3)]
    glyphs = []
    for digit in range(10):
        glyph = cel_frame(numbers, digit)
        assert glyph.size == (6, 8)
        glyphs.append([(i % 6, i // 6, palette[color]) for i, color in enumerate(glyph.getdata()) if color >= 0])
    # sub_1F510 @0x1f510：镜头停在目标格后，四列浮字在 320×200 画布上从 x=54 开始。
    raw = read_model((install / "FDPS.EXE").read_bytes())[3]
    heights = raw[0x1c2b4:0x1c2b4 + 25]
    levels = sorted(set(heights))
    matches = {}
    for digest, name in motion["frames"].items():
        with Image.open(evidence / name) as source:
            full = source.convert("RGB")
        assert full.size == (640, 400) and sha256(full.tobytes()).hexdigest() == digest
        pixels = full.resize((320, 200), Image.Resampling.NEAREST).load()
        digits, offsets = [], []
        for x in (54, 60, 66, 72):
            hits = [(digit, height) for height in levels for digit, ink in enumerate(glyphs)
                    if all(pixels[x + dx, 49 + height + dy] == color for dx, dy, color in ink)]
            if len(hits) != 1:
                break
            digit, height = hits[0]
            digits.append(str(digit))
            offsets.append(height)
        if len(digits) == 4:
            steps = [i for i in range(len(heights) - 3) if heights[i:i + 4] == bytes(offsets)]
            value = int("".join(digits))
            assert steps and value in damage_rolls, (name, value, offsets)
            matches[digest] = value, steps
    values = {value for value, _ in matches.values()}
    assert len(values) == 1, ("ICON14 damage numbers", values)
    value, = values
    visible, step = [], 0
    for sample in motion["order"]:
        digest = sample["rgb_sha256"]
        if digest in matches:
            later = [s for s in matches[digest][1] if s >= step]
            assert later, ("ICON14 damage animation order", digest, step, matches[digest][1])
            step = later[0]
            visible.append({**sample, "step": step})
    assert len({row["step"] for row in visible}) >= 2
    return {"value": value, "roll_mod_100": damage_rolls[value], "samples": visible}


def record_map46_actor(rpc, install, evidence, report, work):
    units, location = read_field_snapshot(rpc, install, work, "map46", 46, 10)
    assert len(units) == 800 and list(units[8::80]) == [143, 148, 149, 150, 151, 12, 0, 1, 6, 4]
    actor = units[4 * 80:5 * 80]
    assert actor[5] & 1 and actor[6:9] == bytes((0, 151, 151)) and actor[33] == 2
    path = evidence / "MAP46-ACTORS.BIN"
    path.write_bytes(units)
    report["scene_actor"] = {"map": 46, "slot": 4, "character": 151, **location,
                             "capture": path.name, "sha256": fact(path)["sha256"], "rpc": rpc.record}


def first_turn_hud(frame, occupied=None):
    # 放置演出仍画着光标。按左右地形栏的固定边框识别可操作战场，需要时再检查格内小像。
    marks = (((6, 140), (154, 170, 223)), ((46, 140), (243, 243, 243)), ((5, 193), (12, 16, 121)))
    for offset in (0, 267):
        if all(frame.getpixel((x + offset, y)) == color for (x, y), color in marks):
            if occupied is None:
                return True
            icon = frame.crop((12 + offset, 155, 35 + offset, 177))
            return any(r > 170 and g < 60 and b < 60 for r, g, b in icon.getdata()) == occupied
    return False


def record_duel_invitation(controls, rpc, install, evidence, report, states, ink, steps, answer, victory_mask, stage, count, loot_masks):
    table = dict(iter_resources(install / "FIELD.VFS", ".TXT"))[f"FIELD.VFS/FDETXT{stage + 1:02d}.TXT"]
    font = dict(iter_resources(install / "FIELD.VFS", ".FON"))["FIELD.VFS/FDETXT.FON"]
    if stage == 14:
        intro, prompt, flag, fallen, pending_result = 18, 19, 16, 35, 0
        fragment, replies = (20, 4) if answer == "accept" else (21, 5)
        report["event"] = 21
    elif stage == 18:
        intro, prompt, flag, fallen, pending_result = 13, 14, 17, 10, 2
        fragment, replies = (16, 2) if answer == "accept" else (15, 1)
    else:
        assert stage == 23
        intro, prompt, flag, fallen, pending_result = 21, 22, 17, 11, 2
        fragment, replies = (23 if answer == "accept" else 24), 2
    pages = list(glyph_masks(table, font, intro))
    question, = glyph_masks(table, font, prompt)
    reply = list(glyph_masks(table, font, fragment))
    assert len(pages) == (11 if stage == 14 else 1) and len(reply) == replies
    report.update(first_fragment=intro, answer=answer)
    record_victory_script(controls, evidence, report, states, f"stage {stage} fragment {intro}", pages, ink, steps,
                          target_phases=True, first_page_ms=1800, loot_masks=loot_masks)
    no_button = unselected_no_button(install).tobytes()
    cap = report["captures"].setdefault("invitation", {})
    with capture_series(controls, "invitation", cap, size=(640, 400), max_ms=95000, interval_ms=30,
                        frame_limit=3100) as folder, (folder / "frames.jsonl").open("rb") as index:
        start = record_key(controls, "ENTER", cap)
        record_response(evidence, states, "question", folder, index, start,
                        lambda im: text_mask(im, ink) == question and im.crop((255, 103, 279, 127)).tobytes() == no_button, 1200)
        actors, state = read_field_snapshot(rpc, install, controls.artifacts, "duel-question", stage, count + 1,
                                            reward_icon=35 if stage in (18, 23) else None)
        assert state["map_state"][flag] == 0 and state["result"] == pending_result
        assert actors[fallen * 80 + 5] & 1 and not actors[4 * 80 + 5] & 1 and not actors[count * 80 + 5] & 1
        assert actors[count * 80 + 6] == 0 and actors[count * 80 + 8] == 35
        (evidence / "QUESTION-ACTORS.BIN").write_bytes(actors)
        report["question"] = dict(state, units="QUESTION-ACTORS.BIN", fragment=prompt)
        for i, mask in enumerate(reply):
            key = "ESC" if i == 0 and answer == "decline" else "ENTER"
            start = record_key(controls, key, cap)
            record_response(evidence, states, f"fragment-{fragment}-{i + 1}", folder, index, start,
                            lambda im: text_mask(im, ink) == mask, 1000)
        start = record_key(controls, "ENTER", cap)
        if answer == "accept":
            record_response(evidence, states, "duel-field", folder, index, start + 500,
                            lambda im: first_turn_hud(im) and text_mask(im, ink) != reply[-1], 1500)
            actors, state = read_field_snapshot(rpc, install, controls.artifacts, "duel-field", stage, count + 1)
            expected_state = report["question"]["map_state"].copy()
            expected_state[flag] = 1
            assert state["map_state"] == expected_state and state["result"] == 0
            assert [slot for slot in range(count + 1) if not actors[slot * 80 + 5] & 1] == [4, count]
            (evidence / "DUEL-ACTORS.BIN").write_bytes(actors)
            report["duel_field"] = dict(state, units="DUEL-ACTORS.BIN")
        else:
            record_response(evidence, states, "victory-page-1", folder, index, start,
                            lambda im: text_mask(im, ink) == victory_mask, 1700, timeout=95)
            report["victory_script"] = f"WIN{stage:02d}.DAT"
    log = (controls.artifacts / "dosbox.log").read_text(encoding="utf-8", errors="replace")
    tracks = [int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", log)]
    expected = [2, 14] if stage == 14 else [2, 7]
    if answer == "decline":
        expected.append({14: 16, 18: 5, 23: 11}[stage])
    elif stage == 18:
        # 队员 4 已行动，原版自动播放敌方回合，随后回到下一我方回合。
        expected.extend((8, 7))
    assert [n for i, n in enumerate(tracks) if not i or n != tracks[i - 1]] == expected, tracks
    report.update(all_tracks=tracks, rpc=rpc.record)


def run(driver, emulator, install, cue, opening, stage, fixture, output, *, handoff=False, palette_reference=None,
        scene_actor=False, room=1, duel=None, duel_result=None, field_phases=False, terrain_clock=False):
    plain = decode_save(fixture)
    entry = fact(fixture)
    number = plain[0x30c5]
    if field_phases and (number != 16 or not handoff):
        raise ValueError("First-turn field phases require the stage 16 handoff")
    if terrain_clock and (number not in (20, 21, 22) or not handoff):
        raise ValueError("Terrain clock capture requires the stage 20, 21 or 22 handoff")
    if duel and (number not in (14, 18, 23) or handoff or palette_reference or scene_actor):
        raise ValueError("Duel invitations require the stage 14, 18 or 23 trigger save")
    if duel_result and (number not in (14, 18, 23) or handoff or palette_reference or scene_actor or (number != 14 and duel_result == "full")):
        raise ValueError("Duel results require a supported stage 14, 18 or 23 last-strike fixture")
    if room != 1 and (number != 10 or not handoff):
        raise ValueError("Room selection applies to the stage 10 handoff")
    attacker = 2 if number == 2 else 0
    baseline = json.loads((stage / "report.json").read_bytes())
    objective_masks = []
    stage6_hud = None
    stage9_label = None
    box, ink_pixels = (5, 142, 48, 154), 61
    restored_box = box
    if number == 1:
        digest = "012e5df796361a78f16d597569e8bb11efd8509eab0360bf18a31a8a39f0135c"
        seed, field_name, field_ink = "fixture.sav", "stage-one-event-field-0-wgc.png", (130, 158, 199)
        turn, count, hero, target, pages, chapter_pages = 10, 29, (14, 26), 2, 21, 20
        track_prefix = [2, 14, 6]
    elif number == 2:
        digest = "79cad9cfe85e805d7e74f75ce84bba09e4861313f64b7041766767d59ef52ad8"
        seed = "stage2.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 5, (25, 16), 4, 8, 32
        track_prefix = [2, 14, 9]
        texts = dict(iter_resources(install / "FIELD.VFS", ".TXT"))
        font = dict(iter_resources(install / "FIELD.VFS", ".FON"))["FIELD.VFS/FDETXT.FON"]
        objective_masks = list(glyph_masks(texts["FIELD.VFS/FDETXT03.TXT"], font, 13))
        assert len(objective_masks) == 2 and objective_masks[0] != objective_masks[1]
    elif number == 3:
        digest = "efa30a5d8df20351a3debe974e368ccdc88bf9915156d0a1034f6f7e97e7a141"
        seed = "stage3.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        box, ink_pixels = (273, 142, 316, 154), 60
        restored_box = (6, 142, 49, 154)
        turn, count, hero, target, pages, chapter_pages = 1, 26, (5, 14), 18, 13, 40
        track_prefix = [2, 14, 8, 5]
    elif number == 4:
        digest = "d7c3440fc663acfb8ab727cc60d098391d9c71e029fc4b2ffc2df6f03446c4ec"
        seed = "stage4.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink, ink_pixels = (154, 170, 223), 60
        turn, count, hero, target, pages, chapter_pages = 1, 35, (6, 19), 16, 4, 5
        track_prefix = [2, 5, 20]
    elif number == 5:
        digest = entry["sha256"]
        attacker = {"0dd0a03b9a8d6cf4eae8ba83cc4e880eca4c5265ef36679da9609d3835f97d44": 0,
                    "bf6fcf61a1f18b857ac5cfea2cdda272fb7148adfabecb58fbc98658badb3f13": 2}[digest]
        seed = "stage5.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        box, restored_box = (273, 142, 316, 154), (6, 142, 49, 154)
        turn, count, hero, target, pages, chapter_pages = 1, 29, (4, 9), 10, 12, 24
        track_prefix = [2, 5, 21]
    elif number == 6:
        digest = "ea9ace6d1c35d9df854859cba404d0c16cb262a243089289cc5ecdcdd31b4413"
        seed, field_name, field_ink = "dos/FDE.SAV", "trigger-field-1-wgc.png", (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 2, 9, (11, 17), 4, 17, 32
        track_prefix = [2, 10, 16]
    elif number == 8:
        digest = "5b49a4e39276ef26e37bc679c5c29d7ab1430e92e4fd1a1a9da331c492dc74d1"
        seed = "stage8.SAV"
        field_name = next(iter(baseline["states"]["next-field-right"].values()))
        field_ink, box = (154, 170, 223), (272, 142, 315, 154)
        turn, count, hero, target, pages, chapter_pages = 1, 32, (3, 18), 8, 7, 77
        track_prefix = [2, 14, 15]
    elif number == 10:
        digest = "ca13fb91fd1e2cbf4b047712ff990b1be8f20a7fc2fbf35c473545096fedb3e8"
        seed = "stage10.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 26, (10, 13), 12, 12, 16
        track_prefix = [2, 10, 17]
    elif number == 11:
        digest = {1: "98366fbd36d554adffd48436b154984fc1ec8a84928adb3aebcb74570538245b",
                  2: "4537baee0c4eb8448801b3803af3eb2d89398c7ddf47c581ddcb8037cc9805de",
                  3: "b12b8e179f64a6ae54561208b07ab08a113aa7f1fd6444a390744281f7337d44"}[baseline["room"]["group"]]
        seed = "stage11.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 10, (7, 9), 9, 6, 14
        track_prefix = [2, 15]
    elif number == 12:
        digest = entry["sha256"]
        attacker = {"6b60311a6dd05f16e632d4cfc4152fa938c48bc065cfcb4b691b4111f4085c28": 0,
                    "8c12dc81afb57846e8f928ab22c02513584716a15cc183324b0d400c398e7b08": 2}[digest]
        seed = "stage12.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 46, (4, 19), 13, 33, 49
        track_prefix = [2, 14, 21]
    elif number == 13:
        digest = "c8c0920e862d167bfe088d7253ddcecd1525373fce7c8878c9f48cb063bb9205"
        seed = "stage13.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 29, (7, 9), 9, 6, 14
        track_prefix = [2, 14, 10]
    elif number == 14:
        digest = ("c50d3c249f16c363a328c5529de03ab1981943268d71fae6cf78094ac10bbd5b" if duel else
                  "22c16c477b168ad477d80ee7ef62080805e75a2b87eb89f7cbef0943c456f818")
        seed = "stage14.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 53, (3, 21), 35 if duel else 10, 17, 13
        track_prefix = [2, 14, 16]
        if duel_result:
            digest = {"reward": "03949694c2b973724ca64b45db0b28e05d35d750b4077e78ec4b2c45c89e691b",
                      "full": "026bf1f0183e09b4737620c2a9cf91a9c1d9681099e9abdc0b19218e454ec3b1",
                      "loss": "8adc5232182f1e90c0f554519adf22e57f6963e9e01e8606f008b039f631bd17"}[duel_result]
            attacker, target, count = 4, 53, 54
            duel_fragments = {"reward": (23, 24), "full": (23,), "loss": (22,)}[duel_result]
    elif number == 15:
        digest = "89093e3806e4c7118714893675012e5595aa016443faac55c80dd6bd468dd18d"
        seed = "stage15.SAV"
        field_name = next(iter(baseline["states"]["field-up"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 35, (21, 33), 10, 1, 1
        track_prefix = [2, 14, 13]
    elif number == 16:
        digest = "507c9efb3da5436666e543887915749058ef68631ea7f8919d4d8d599ba5bff1"
        seed = "stage16.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, attacker, pages, chapter_pages = 1, 33, (0, 3), 10, 7, 7, 33
        track_prefix = [2, 14, 13]
    elif number == 18:
        seed = "stage18.SAV"
        origin = baseline["saved"]["sha256"]
        digest = {"05db1ed1252260c134415eb418366a146ae4b76fcfd88f1e46da826c8abed29f":
                  "59a6660cf8202d4e614d0db1081a0938d6fa2a4bf83fd1e39f65cf3500083f54",
                  "f8d1c683fbd8de78349585c1fa58f91766ad5f946015df9d7fb6d7a549b04f08":
                  "3ebc7023ad34549ce518b057fcf3da70794be9070f407a31cf940dde089dec9c"}[origin]
        field_name = next(iter(baseline["states"]["field-left"].values()))
        field_ink, box, restored_box = (154, 170, 223), (272, 142, 315, 154), (5, 142, 48, 154)
        turn, count, hero, target, attacker, pages, chapter_pages = 1, 54, (11, 6), 10, 4, 9, 61
        track_prefix = [2, 7, 5]
        if duel:
            deployed, early = {
                "05db1ed1252260c134415eb418366a146ae4b76fcfd88f1e46da826c8abed29f":
                ("2d6f46cde03b643a72095ce150e5d09e209cfb884d6af11227a7025f3bbd6dc4",
                 "29001c44e9736e2746ce84d8269446e914bbc94ebb22620dbf6d5027fc890f95"),
                "f8d1c683fbd8de78349585c1fa58f91766ad5f946015df9d7fb6d7a549b04f08":
                ("48303619ad0f9e7a9f6bf10ed7ef2e416de018cdb2ffa7ca608eb8174575eaf9",
                 "f95ac4749b2253b72e5414f222d44ae799f058293f0264bc6241349b2c24f8ba")}[origin]
            digest = entry["sha256"]
            assert digest == deployed or (digest == early and duel == "decline")
            if digest == deployed:
                turn, count = 6, 77
        if duel_result:
            digest = {"reward": "78fbd74a947e9946a201e12c7d234391cb6270482e0e7e49eb1b10bc54ac003e",
                      "loss": "64d9fe9bffc1f9ad545cf9b81ed15e39e8991b79168c22a5a23ab8dd7ee29270"}[duel_result]
            turn, count, target = 7, 78, 77
            duel_fragments = (17,) if duel_result == "reward" else (18,)
    elif number == 19:
        seed = "stage19.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, attacker, pages, chapter_pages = 1, 65, (5, 4), 11, 1, 11, 1
        track_prefix = [2, 6, 11]
    elif number == 20:
        seed = "stage20.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink, box = (154, 170, 223), (272, 142, 315, 154)
        turn, count, hero, target, attacker, pages, chapter_pages = 1, 49, (16, 20), 11, 2, 45, 14
        track_prefix = [2, 6, 11]
    elif number == 21:
        seed = "stage21.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink, box = (154, 170, 223), (272, 142, 315, 154)
        turn, count, hero, target, pages, chapter_pages = 1, 12, (23, 23), 11, 7, 20
        attacker = {(6, 18): 3, (3, 19): 2}[tuple(plain[0x12a3 + 11 * 80:0x12a5 + 11 * 80])]
        if attacker == 3:
            field_data = install / "FIELD.VFS"
            table = dict(iter_resources(field_data, ".TXT"))["FIELD.VFS/FDETXT22.TXT"]
            font = dict(iter_resources(field_data, ".FON"))["FIELD.VFS/FDETXT.FON"]
            objective_masks = list(glyph_masks(table, font, 18))
            assert len(objective_masks) == 18
        track_prefix = [2, 6, 12]
    elif number == 22:
        seed = "stage22.SAV"
        field_name = next(iter(baseline["states"]["field-up"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 43, (30, 23), 32, 11, 13
        attacker = {(11, 14): 3, (14, 13): 4}[tuple(plain[0x12a3 + target * 80:0x12a5 + target * 80])]
        fragments = (26, 27) if attacker == 3 else (26,)
        resources = install / "FIELD.VFS"
        table = dict(iter_resources(resources, ".TXT"))["FIELD.VFS/FDETXT23.TXT"]
        font = dict(iter_resources(resources, ".FON"))["FIELD.VFS/FDETXT.FON"]
        objective_masks = [mask for fragment in fragments for mask in glyph_masks(table, font, fragment)]
        assert len(objective_masks) == (20 if attacker == 3 else 2)
        track_prefix = [2, 7, 10, 9]
    elif number == 23:
        seed = "stage23.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 21, (29, 14), 11, 18, 27
        track_prefix = [2, 7, 11]
        if duel:
            digest = "decae34c13b044caa7b6601dbcefeb4f3aa44f1a31c95b0400b2a74788b48cd8"
            turn, count = 15, 82
        if duel_result:
            digest = {"reward": "d335feabf8b31428caf70fb4014c77cdaa54d946d5a7af6e0e919a2ffa8253ce",
                      "loss": "301420d057f40f0e79b551b9fdfeef11d95bdcd8fcdd89ee1611c0d31eaa2ac3"}[duel_result]
            turn, count, target, attacker = 15, 83, 82, 4
            duel_fragments = (25,) if duel_result == "reward" else (26,)
    elif number == 24:
        seed, field_name = "opening.sav", None
        assert baseline["case"] == "stage-24-opening" and baseline["saved"]["sha256"] == fact(stage / seed)["sha256"]
        turn, count, hero, target, pages, chapter_pages = 1, 53, (4, 2), 12, 42, 5
        attacker = {(3, 2): 1, (2, 1): 5}[tuple(plain[0x12a3 + target * 80:0x12a5 + target * 80])]
        track_prefix = [2, 7, 9]
        field = install / "FIELD.VFS"
        table = dict(iter_resources(field, ".TXT"))["FIELD.VFS/FDETXT25.TXT"]
        font = dict(iter_resources(field, ".FON"))["FIELD.VFS/FDETXT.FON"]
        objective_masks = list(glyph_masks(table, font, 25))
        assert len(objective_masks) == 1
    elif number == 25:
        seed = "stage25.SAV"
        field_name = next(iter(baseline["states"]["field-left"].values()))
        field_ink = (154, 170, 223)
        turn, count, hero, target, pages, chapter_pages = 1, 80, (6, 32), 12, 11, 11
        attacker = {(6, 31): 0, (10, 33): 5}[tuple(plain[0x12a3 + target * 80:0x12a5 + target * 80])]
        track_prefix = [2, 14]
        field = install / "FIELD.VFS"
        table = dict(iter_resources(field, ".TXT"))["FIELD.VFS/FDETXT26.TXT"]
        font = dict(iter_resources(field, ".FON"))["FIELD.VFS/FDETXT.FON"]
        objective_masks = [mask for fragment in (13, 24) for mask in glyph_masks(table, font, fragment)]
        assert len(objective_masks) == 5
    elif number == 27:
        seed = "fixture.sav"
        assert baseline["case"] == "event44-ready-draw"
        field_name = "ready-series/" + baseline["matches"]["round-ready-00"][0]
        field_ink = (154, 170, 223)
        # 原版完成回合后光标在角色上，读档时光标在空地。两处地形栏均显示 DP +0。
        box = restored_box = (5, 179, 48, 193)
        ink_pixels = 70
        turn, count, hero, target, attacker, pages, chapter_pages = 3, 52, (12, 18), 12, 1, 3, 5
        track_prefix = [2, 5, 7]
    elif number == 28:
        seed = "stage28.SAV"
        field_name = next(iter(baseline["states"]["field-right"].values()))
        field_ink, ink_pixels = (154, 170, 223), 65
        turn, count, hero, target, pages, chapter_pages = 1, 92, (5, 19), 12, 2, 24
        track_prefix = [2, 5, 10]
    else:
        raise ValueError(f"No original last-strike recording setup for stage {number}")
    if duel_result:
        resources = install / "FIELD.VFS"
        table = dict(iter_resources(resources, ".TXT"))[f"FIELD.VFS/FDETXT{number + 1:02d}.TXT"]
        font = dict(iter_resources(resources, ".FON"))["FIELD.VFS/FDETXT.FON"]
        objective_masks = [mask for fragment in duel_fragments for mask in glyph_masks(table, font, fragment)]
    cursor = [hero[0], hero[1] - 1] if number == 15 else [hero[0] + 1, hero[1]]
    if number == 16:
        cursor = [3, 7]
    if number == 18:
        cursor = [10, 6]
    if number == 21:
        cursor = [7, 19]
    if number == 22:
        cursor = [11, 14]
    if number == 25:
        cursor = [5, 32]
    if number == 27:
        cursor = [10, 18]
    assert baseline["passed"]
    inputs = reference_entries(stage, (stage / "report.json", stage / seed))
    if field_name:
        field = stage / field_name
        inputs += reference_entries(stage, (field,))
    if number == 24:
        title = stage.parent / "turn-event-25/turn13/title-wgc.png"
        inputs += reference_entries(title.parent, (title,))
    elif number in (2, 3, 4, 5, 8, 10, 11, 12, 13, 14, 15, 16, 18, 19, 20, 21, 22, 23, 25, 28):
        expected_case = "stage7-rescue" if number == 8 else f"stage{number - 1}-handoff"
        assert baseline["case"] == expected_case and baseline["saved"]["sha256"] == fact(stage / seed)["sha256"]
        assert list(decode_save(stage / seed)[0x30c8:0x30ca]) == cursor
        title = stage.parent / ("event44-ready/title-wgc.png" if number == 28 else
                                "turn-event-25/turn13/title-wgc.png" if number >= 18 else "stage-two-event/title-wgc.png")
        assert any(Path(row["path"]).name == title.name and row["sha256"] == fact(title)["sha256"]
                   for row in baseline["sources"])
        inputs += reference_entries(title.parent, (title,))
    else:
        assert baseline["restored_cursor"]["observed"] == cursor
        title = stage / "title-wgc.png"
        inputs += reference_entries(stage, (title,))
    inputs += reference_entries(opening, (opening / "recording.json",))
    if number == 5:
        stage6_field = stage.parent / "turn-event-9/trigger-field-1-wgc.png"
        inputs += reference_entries(stage6_field.parent, (stage6_field,))
        with Image.open(stage6_field) as stored:
            assert stored.size == (320, 200)
            stage6_hud = stored.convert("RGB")
    elif number == 8:
        field_reference = stage.parent / "turn-event-15/turn3"
        native_field = field_reference / "trigger-field-1-wgc.png"
        entry_save = field_reference / "dos/FDE.SAV"
        inputs += reference_entries(field_reference, (native_field, entry_save, field_reference / "report.json"))
        original = json.loads((field_reference / "report.json").read_bytes())
        assert original["passed"] and original["restored_cursor"]["observed"] == [2, 3]
        assert decode_save(entry_save)[0x30c3:0x30ca] == bytes((3, 16, 9, 0, 1, 2, 3))
        with Image.open(native_field) as stored:
            assert stored.size == (320, 200)
            hud = stored.convert("RGB")
        stage9_label = hud.crop((5, 142, 48, 154)).tobytes()
        assert terrain_hud_unit(hud, stage9_label, False)
    target_dy = 1 if (number, attacker) == (24, 5) else -1
    if number in (19, 20, 21, 22, 23, 24, 25, 27, 28) and not (duel or duel_result):
        # 从已核对摘要的上关结果档重建全部改动，允许原版在新运行中产生不同的分配器字节。
        expected = bytearray(decode_save(stage / seed)[:-4])
        ax, ay = expected[0x12a3 + attacker * 80:0x12a5 + attacker * 80]
        other_targets = {22: (), 24: (13, 14), 25: (13, 14, 15)}.get(number, range(count))
        for slot in range(count):
            base = 0x12a3 + slot * 80
            if slot == target:
                assert expected[base + 6] == 0 and not expected[base + 5] & 1
                expected[base:base + 2] = bytes((ax, ay + target_dy))
                expected[base + 64:base + 66] = b"\x01\x00"
            elif slot in other_targets and not expected[base + 6] and not expected[base + 5] & 1:
                expected[base + 5] |= 1
                expected[base + 64:base + 66] = b"\x00\x00"
        assert plain[:-4] == expected
    else:
        assert entry["sha256"] == digest
    inputs.append((fixture, entry))
    if palette_reference:
        assert number == 2 and not handoff and not output.is_relative_to(palette_reference)
        base = json.loads((palette_reference / "report.json").read_bytes())
        assert base["passed"] and base["case"] == "stage2-victory-dialogue"
        assert base["fixture"]["sha256"] == base["saved"]["sha256"] == digest
        samples = base["strike_input_frames"]
        inputs += reference_entries(palette_reference, [palette_reference / "report.json",
                                    *(palette_reference / row["frame"] for row in samples)])
    assert plain[0x30c3:0x30c6] == bytes((turn, count, number))
    assert plain[0x12a3:0x12a5] == bytes(hero) and plain[0x30c8:0x30ca] == bytes(cursor)
    x, y = plain[0x12a3 + attacker * 80:0x12a5 + attacker * 80]
    steps = ["LEFT" if x < cursor[0] else "RIGHT"] * abs(cursor[0] - x)
    steps += ["UP" if y < cursor[1] else "DOWN"] * abs(cursor[1] - y)
    enemy = plain[0x12a3 + target * 80:0x12a3 + (target + 1) * 80]
    assert enemy[:2] == bytes((x, y + target_dy)) and int.from_bytes(enemy[64:66], "little") == (4096 if duel_result == "loss" else 1)
    loot_masks = no_button = None
    if number in (11, 19, 23) and not duel_result:
        # sub_26180 读取单位的掉落。仅当出手队员的道具栏已满时，原版询问是否替换。
        item = int.from_bytes(enemy[0x32:0x34], "little")
        assert enemy[0x31] == 0 and item == (87 + baseline["room"]["group"] if number == 11 else 185 if number == 23 else 222)
        bag_start = 0x12ad + attacker * 80
        original_bag = plain[bag_start:bag_start + 16]
        assert all(not flags & 0x80 for flags in original_bag[::2]) == (number != 23)
        common = dict(iter_resources(install / "FIELD.VFS", ".TXT"))["FIELD.VFS/FDETXT00.TXT"]
        font = dict(iter_resources(install / "FIELD.VFS", ".FON"))["FIELD.VFS/FDETXT.FON"]
        item_name, = fragment_pages(common, 201 + item)
        loot_masks = {}
        for name, fragment in (("loot-received", 486), ("loot-choice", 487), ("loot-discarded", 488)):
            if number == 23 and name != "loot-received":
                continue
            mask, = glyph_masks(common, font, fragment, item_name=item_name)
            loot_masks[mask] = name
        no_button = unselected_no_button(install).tobytes()
    script = f"WIN{number:02d}.DAT"
    next_stage = number + 1
    masks = script_masks(install, script, number)
    assert len(masks) == pages
    palette = dict(iter_resources(install / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    ink = tuple((v << 2) | (v >> 4) for v in palette[624:627])

    def capture(controls, save, evidence, report):
        states = {}
        report.update(responses=[], attack={"unit": attacker, "target": target})
        if not duel:
            report["victory_script"] = script
        if loot_masks:
            report["loot"] = {"item": item, "recipient": attacker}
        with Image.open(title) as image:
            expected = image.convert("RGB")
        assert controls.wait(expected, startup=True, timeout=45).tobytes() == expected.tobytes()
        # 原档与专用档的光标都在同一空地。第 3 关交接时地形栏在右侧，标题续玩后回到左侧。
        if field_name:
            with Image.open(field) as image:
                logical = image.convert("RGB").resize((320, 200), Image.Resampling.NEAREST)
                pattern = [pixel == field_ink for pixel in logical.crop(box).getdata()]
            assert pattern.count(True) == ink_pixels
            first = pattern.index(True)
        for key in ("DOWN", "DOWN", "ENTER"):
            controls.key(key)
        time.sleep(5)
        deadline = time.monotonic() + 24
        while time.monotonic() < deadline:
            frame = controls.frame()
            if number == 24 and first_turn_hud(frame, False):
                break
            if field_name:
                pixels = list(frame.crop(restored_box).getdata())
                if [pixel == pixels[first] for pixel in pixels] == pattern:
                    break
            time.sleep(.08)
        else:
            raise AssertionError((f"stage {number} field did not return", controls.artifacts))
        if number == 24:
            actors, state = read_field_snapshot(rpc, install, controls.artifacts, "stage24-entry", number, count)
            assert actors == plain[0x12a3:0x12a3 + 80*count] and state["result"] == 0
            report["entry"] = state
        if duel:
            record_duel_invitation(controls, rpc, install, evidence, report, states, ink, steps, duel, masks[0], number, count, loot_masks)
            return states
        if duel_result:
            flag = 16 if number == 14 else 17
            opening_units, loaded = read_field_snapshot(rpc, install, controls.artifacts, "duel-entry", number, count, reward_icon=35)
            report["entry"] = loaded
            (evidence / "ENTRY-ACTORS.BIN").write_bytes(opening_units)
            assert opening_units == plain[0x12a3:0x12a3 + count * 80] and loaded["map_state"][flag] and not loaded["result"]
            def before_reward():
                units, state = read_field_snapshot(rpc, install, controls.artifacts, "duel-outcome", number, count)
                (evidence / "OUTCOME-ACTORS.BIN").write_bytes(units)
                report["outcome"] = state

            record_victory_script(controls, evidence, report, states, script, masks[:1], ink, steps, target_phases=True,
                                  first_page_ms=2200, objective_masks=objective_masks, on_objective=before_reward if number in (18, 23) else None)
            bag = slice(4 * 80 + 10, 4 * 80 + 26)
            expected = bytearray(opening_units[bag])
            if number in (18, 23):
                # 胜利首段已经同步名册。战场受伤、阵亡和换物前的状态须取自决斗结果对白。
                units_name = "OUTCOME-ACTORS.BIN"
                units = (evidence / units_name).read_bytes()
                required = 165 if number == 18 else 166
                assert units[bag] == expected and expected[-2:] == bytes((0, required))
                assert report["outcome"]["map_state"][flag] and not report["outcome"]["result"]
                roster_file = evidence / f"WIN{number}-ROSTER.BIN"
                scene, population = (44, 5) if number == 18 else (23, 83)
                _, settled = read_field_snapshot(rpc, install, controls.artifacts, "victory-roster", scene, population, roster_file=roster_file)
                roster = roster_file.read_bytes()
                assert settled["roster_count"] == plain[0x30cc]
                member, = (roster[i:i+80] for i in range(0, len(roster), 80) if roster[i+8] == opening_units[4*80+8])
                if duel_result == "reward":
                    expected[-2:] = bytes((0, required + 1))
                assert member[10:26] == expected and not member[5] and member[64:66] == member[66:68] and member[68:70] == member[70:72]
            else:
                units_name = "WIN14-ACTORS.BIN"
                units, settled = read_field_snapshot(rpc, install, controls.artifacts, "duel-settled", 14, 54)
                (evidence / units_name).write_bytes(units)
                if duel_result == "reward":
                    expected[-2:] = bytes((0, 165))
                assert units[bag] == expected and settled["map_state"][flag] and settled["result"] == 2
            report["victory"] = settled
            gained = (units[4 * 80 + 0x21] - opening_units[4 * 80 + 0x21]) * 100 + units[4 * 80 + 0x3c] - opening_units[4 * 80 + 0x3c]
            ally_hp, foe_hp = (int.from_bytes(units[i * 80 + 0x40:i * 80 + 0x42], "little") for i in (4, target))
            if duel_result == "loss":
                assert gained == 0 and ally_hp == 0 and foe_hp > 0
            else:
                assert gained == {14: 27, 18: 28, 23: 64}[number] and ally_hp > 0 and foe_hp == 0, (gained, ally_hp, foe_hp)
            assert save.read_bytes() == fixture.read_bytes()
            log = (controls.artifacts / "dosbox.log").read_text(encoding="utf-8", errors="replace")
            tracks = [int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", log)]
            assert [n for i, n in enumerate(tracks) if not i or tracks[i-1] != n] == track_prefix
            report.update(duel_result=duel_result, fragments=list(duel_fragments),
                          all_tracks=tracks, units=units_name, rpc=rpc.record)
            return states
        def align_strike(folder):
            return wait_for_strike_palette(folder, palette_reference, samples, controls.trace, next_color=True)

        record_victory_script(controls, evidence, report, states, script, masks, ink, steps, target_phases=True,
                              first_page_ms=2200 if number != 1 else 0, objective_masks=objective_masks,
                              align_strike=align_strike if palette_reference else None, loot_masks=loot_masks, no_button=no_button)
        assert [r["page"] for r in report["responses"]] == list(range(1, pages + 1))
        objectives = range(1, len(objective_masks) + 1)
        assert [r["page"] for r in report.get("objective_responses", ())] == list(objectives)
        assert set(states) == {"actor", "movement", "attack-menu", "target", *(f"objective-{i}" for i in objectives),
                               *(f"page-{i}" for i in range(1, pages + 1)), *((loot_masks or {}).values())}
        if scene_actor and number == 5:
            record_map46_actor(rpc, install, evidence, report, controls.artifacts)
        assert save.read_bytes() == fixture.read_bytes()
        log = (controls.artifacts / "dosbox.log").read_text(encoding="utf-8", errors="replace")
        report["tracks"] = [int(track) for track in re.findall(r"CDROM: Playing track # (\d+)", log)]
        tracks = report["tracks"]
        if number == 25:
            assert tracks[:2] == [2, 2]  # 标题和第 25 关玩家阶段各自请求第 2 轨。
        if number in (11, 12, 14, 15, 16, 18, 19, 20, 21, 22, 23, 24, 25, 27, 28):  # 等待玩家按键时，原盘可重新请求同一轨。
            tracks = [track for i, track in enumerate(tracks) if not i or tracks[i - 1] != track]
        assert tracks == track_prefix, report["tracks"]
        if scene_actor and number == 10:
            # ICON11 第 1 页在地图 52 等键。读取换图后的实际单位表，含六个过场专用角色。
            chapter = script_masks(install, "ICON11.DAT", 11)
            assert len(chapter) == 16 and not handoff
            record_village_chapter(controls, evidence, report, states, install, ink, chapter[:1])
            units, location = read_field_snapshot(rpc, install, controls.artifacts, "map52", 52, 19)
            assert list(units[8::80]) == [*range(148, 157), 122, 0, 1, 2, 3, 4, 6, 7, 8, 9]
            path = evidence / "MAP52-ACTORS.BIN"
            path.write_bytes(units)
            report["scene_actors"] = {"map": 52, "fragment": 9, "page": 1, **location,
                                      "capture": path.name, "sha256": fact(path)["sha256"], "rpc": rpc.record}
        if handoff or (number == 13 and scene_actor):
            chapter = script_masks(install, f"ICON{next_stage:02d}.DAT", next_stage)
            assert len(chapter) == chapter_pages
            def record_chapter_palette(page, folder, start, settled):
                if page in ((1, 4, 6, 9, 12, 14) if number == 20 else (1, 2, 4, 6, 8, 12, 13)):
                    # ICON23 在对白 11 后部署第 1 组。末两页已有 21 个单位。
                    count = 21 if number == 22 and page >= 12 else 12
                    _, state = read_field_snapshot(rpc, install, controls.artifacts, f"chapter{next_stage}-{page}",
                                                   next_stage, count, terrain_clock=True)
                    report["terrain_clocks"][f"chapter-{page}"] = state
                if number == 22 and page == 1:
                    report["terrain_entry"] = record_chapter_entry_frames(folder, evidence, states["chapter-1"],
                                                                         start, settled)

            if terrain_clock:
                stage_map = {20: 51, 21: 21, 22: 50}[number]
                _, state = read_field_snapshot(rpc, install, controls.artifacts, f"win{number}", stage_map, 12, terrain_clock=True)
                report["terrain_clocks"] = {"victory": state}

            def record_script_turn(page, folder, start, settled):
                # ICON14 的第 4 页在 62 23 00 前，第 5 页在行动后、增援前。两处都已停在等键对白。
                if page not in (4, 5):
                    return
                label = "before" if page == 4 else "after"
                units, location = read_field_snapshot(rpc, install, controls.artifacts, f"map14-{label}", 14, 52)
                assert units[35 * 80 + 8] == 128
                path = evidence / f"MAP14-ACTORS-{label.upper()}.BIN"
                path.write_bytes(units)
                report.setdefault("script_turn", {})[label] = {"page": page, **location, "capture": path.name,
                                                               "sha256": fact(path)["sha256"]}
                report["script_turn"]["rpc"] = rpc.record
                if page == 5 and not handoff:
                    frames, order = {}, []
                    with (folder / "frames.jsonl").open("rb") as captured:
                        for line in captured:
                            if not line.endswith(b"\n"):
                                break
                            row = json.loads(line)
                            if row["arrival_tick_ms"] < start:
                                continue
                            if row["arrival_tick_ms"] > settled:
                                break
                            with Image.open(folder / row["file"]) as image:
                                digest = keep_frame(frames, folder, row, image.convert("RGB"), evidence, "script-turn")
                            order.append({"after_key_ms": row["arrival_tick_ms"] - start, "rgb_sha256": digest})
                    assert len(frames) > 1 and len(order) >= len(frames)
                    motion = {"frames": frames, "order": order}
                    report["script_turn"]["motion"] = motion
                    report["script_turn"]["damage"] = stage14_damage_display(install, evidence, motion)
            record_village_chapter(controls, evidence, report, states, install, ink, chapter if handoff else chapter[:5],
                                   pages_per_capture=14 if chapter_pages > 40 else None,
                                   on_page=record_chapter_palette if terrain_clock and number in (20, 22) else
                                   record_script_turn if number == 13 and scene_actor else None,
                                   manual_save=number in (15, 16, 20, 21, 25, 27, 28),
                                   first_page_timeout=100 if number == 24 else 50)
            if not handoff:
                return states
            if number == 10:
                # sub_22600 的两次答复返回部署组 1、2 或 3。片段 18 是三条路线共用的末页。
                field_table = dict(iter_resources(install / "FIELD.VFS", ".TXT"))["FIELD.VFS/FDETXT41.TXT"]
                font = dict(iter_resources(install / "FIELD.VFS", ".FON"))["FIELD.VFS/FDETXT.FON"]
                fragments = {1: (16, 17, 18), 2: (16, 19, 20, 18), 3: (16, 19, 21, 18)}[room]
                button = unselected_no_button(install).tobytes()
                cap = report["captures"].setdefault("rooms", {})
                with capture_series(controls, "rooms", cap, size=(640, 400), max_ms=80000,
                                    interval_ms=30, frame_limit=2500) as folder, (folder / "frames.jsonl").open("rb") as index:
                    for fragment in fragments:
                        mask, = glyph_masks(field_table, font, fragment)
                        # Esc 在 sub_17990 返回非零，等同拒绝当前房间。
                        refused = fragment == 19 or fragment == 21
                        start = record_key(controls, "ESC" if refused else "ENTER", cap)
                        def ready(im):
                            return text_mask(im, ink) == mask and (fragment not in (16, 19) or
                                                                   im.crop((255, 103, 279, 127)).tobytes() == button)
                        record_response(evidence, states, f"room-{fragment}", folder, index, start, ready, 1800)
                report["room"] = {"group": room, "fragments": list(fragments)}
            cap = report["captures"].setdefault(f"stage{next_stage}", {})

            def field_visible(frame):
                if stage9_label is not None:
                    return terrain_hud_unit(frame, stage9_label, True)
                if stage6_hud is not None:
                    box = (5, 142, 48, 154)
                    return frame.crop(box).tobytes() == stage6_hud.crop(box).tobytes()
                if number in (10, 11, 12, 13, 14, 15, 16, 18, 19, 20, 21, 22, 23, 24, 25, 27, 28):
                    return first_turn_hud(frame, True)
                return frame.getbbox() is not None and text_mask(frame, ink) != chapter[-1]

            def moved_to_empty_cell(frame):
                if number in (10, 11, 12, 13, 14, 15, 16, 18, 19, 20, 21, 22, 23, 24, 25, 27, 28):
                    return first_turn_hud(frame, False)
                if stage9_label is not None:
                    return terrain_hud_unit(frame, stage9_label, False)
                if not field_visible(frame):
                    return False
                box = (10, 155, 33, 177)
                return stage6_hud is None or frame.crop(box).tobytes() == stage6_hud.crop(box).tobytes()

            if field_phases:
                # 保持最后一页，再用同一个确认键进章卡，单独记录两种时钟下的原版整帧。
                report["last_page_extra_wait_ms"] = 240
                time.sleep(.240)
            with capture_series(controls, f"stage{next_stage}", cap, size=(640, 400), max_ms=60000, interval_ms=25,
                                frame_limit=2200) as folder, (folder / "frames.jsonl").open("rb") as index:
                start = record_key(controls, "ENTER", cap)
                record_response(evidence, states, "field", folder, index, start + 6000, field_visible,
                                15000 if field_phases else 4500)
                # 第 9 关主角右侧有队员，第 15 关左右都有队员。移至空格才能打开战场菜单。
                direction = {8: "LEFT", 14: "UP", 21: "UP", 24: "LEFT", 28: "UP"}.get(number, "RIGHT")
                moved = f"field-{direction.lower()}"
                start = record_key(controls, direction, cap)
                record_response(evidence, states, moved, folder, index, start + 500, moved_to_empty_cell, 4000)
            assert set(states["field"]).isdisjoint(states[moved])
            save_from_field(controls, save, fixture)
            result = decode_save(save)
            assert result[0x30c3] == 1 and result[0x30c5] == next_stage
            if number == 1:
                assert result[0x30c3:0x30ca] == bytes((1, 5, 2, 16, 10, 26, 16)) and result[0x30cc] == 3
            elif number == 6:
                assert result[0x30c3:0x30ca] == bytes((1, 19, 7, 0, 0, 5, 4)) and result[0x30cc] == 14
            elif number == 2:
                assert result[0x30c3:0x30ca] == bytes((1, 26, 3, 1, 10, 6, 14))
                assert result[0x30cc] == plain[0x30cc] + 1 == 4 and result[0x08a3 + 80 * 3 + 8] == 1
            elif number == 3:
                assert result[0x30cc] == plain[0x30cc] == 4
                assert result[0x30c3:0x30ca] == bytes((1, 35, 4, 2, 16, 7, 19))
                assert result[0x12a3 + 80 * 5 + 0x26] == 255
            elif number == 4:
                assert result[0x30cc] == plain[0x30cc] == 4
                assert result[0x30c4] == 29 and result[0x30c8:0x30ca] == bytes((5, 9))
            elif number == 5:
                assert result[0x30cc] == plain[0x30cc] + 1 == 5 and result[0x08a3 + 4 * 80 + 8] == 3
                assert result[0x30c4] == 9 and result[0x30c8:0x30ca] == bytes((12, 17))
            elif number == 8:
                assert result[0x30c4] == 16 and result[0x30cc] == plain[0x30cc] == 15
                assert result[0x12a3:0x12a5] == bytes((3, 3)) and result[0x30c8:0x30ca] == bytes((2, 3))
            elif number == 10:
                assert result[0x12a3:0x12a5] == bytes((7, 9)) and result[0x30c8:0x30ca] == bytes((8, 9))
                assert result[0x30cc] == plain[0x30cc] == 16 and result[0x30c4] == 10
                assert result[0x12a3 + 9 * 80 + 8] == 112 + room
            elif number == 11:
                assert result[0x12a3:0x12a5] == bytes((4, 19)) and result[0x30c8:0x30ca] == bytes((5, 19))
                assert result[0x30cc] == plain[0x30cc] == 16 and result[0x30c4] == 46
                assert result[0x12ad:0x12bd] == plain[0x12ad:0x12bd]
            elif number == 12:
                assert result[0x12a3:0x12a5] == bytes((7, 9)) and result[0x30c8:0x30ca] == bytes((8, 9))
                assert result[0x30cc] == plain[0x30cc] == 16 and result[0x30c4] == 29
            elif number == 13:
                assert result[0x12a3:0x12a5] == bytes((3, 21)) and result[0x30c8:0x30ca] == bytes((4, 21))
                assert result[0x30cc] == plain[0x30cc] + 1 == 17 and result[0x30c4] == 53
                assert result[0x08a3 + 16 * 80 + 8] == 5
            elif number == 14:
                assert result[0x12a3:0x12a5] == bytes((21, 33)) and result[0x30c8:0x30ca] == bytes((21, 32))
                assert result[0x30c4] == 35 and result[0x30cc] == plain[0x30cc] == 17
            elif number == 15:
                assert result[0x12a3 + 3 * 80:0x12a5 + 3 * 80] == bytes((2, 7))
                assert result[0x30c8:0x30ca] == bytes((3, 7)) and result[0x30cc] == plain[0x30cc] == 17
            elif number == 16:
                assert result[0x12a3:0x12a5] == bytes((17, 19)) and result[0x30c8:0x30ca] == bytes((18, 19))
                assert result[0x30c4] == 28 and result[0x30cc] == plain[0x30cc] == 17
            elif number == 18:
                x, y = result[0x12a3:0x12a5]
                assert result[0x30c8:0x30ca] == bytes((x + 1, y)) and result[0x30cc] == plain[0x30cc] == 13
            elif number == 19:
                assert result[0x12a3:0x12a5] == bytes((16, 20)) and result[0x30c8:0x30ca] == bytes((17, 20))
                assert result[0x30c4] == 49 and result[0x30cc] == plain[0x30cc] == 13
                member, = (result[i:i + 80] for i in range(0x08a3, 0x08a3 + 13 * 80, 80) if result[i + 8] == 6)
                assert member[10:26] == original_bag
            elif number == 20:
                assert result[0x12a3 + 3 * 80:0x12a5 + 3 * 80] == bytes((6, 19))
                assert result[0x30c8:0x30ca] == bytes((7, 19)) and result[0x30c4] == 12
                assert result[0x30cc] == plain[0x30cc] == 13
            elif number == 21:
                assert result[0x12a3 + 3 * 80:0x12a5 + 3 * 80] == bytes((11, 15))
                assert result[0x30c8:0x30ca] == bytes((11, 14)) and result[0x30c4] == 43
                assert result[0x30cc] == plain[0x30cc] == 13
                bag = 0x12ad + 3 * 80
                items = bytearray(plain[bag:bag + 16])
                if attacker == 3:
                    first = next(i for i in range(0, 16, 2) if items[i] & 128)
                    items[first:first + 2] = bytes((0, 186))
                member, = (result[i:i+80] for i in range(0x08a3, 0x08a3 + 13 * 80, 80) if result[i+8] == 1)
                assert result[bag:bag + 16] == member[10:26] == items
            elif number in (27, 28):
                x, y = result[0x12a3:0x12a5]
                moved = (x+1, y) if number == 27 else (x, y-1)
                assert result[0x30c8:0x30ca] == bytes(moved)
                assert result[0x30c4] == (92 if number == 27 else 13) and result[0x30cc] == plain[0x30cc] == 12
            elif number == 22:
                assert result[0x30c3:0x30ca] == bytes((1, 21, 23, 20, 8, 30, 14))
                assert result[0x30cc] == plain[0x30cc] + 1 == 14 and result[0x08a3 + 13 * 80 + 8] == 10
                bag = 0x12ad + 3 * 80
                items = bytearray(plain[bag:bag + 16])
                if attacker == 3:
                    used = next(i for i in range(0, 16, 2) if items[i+1] == 186 and not items[i] & 128)
                    items[used:-2] = items[used+2:]
                    items[-2] = 128
                    first_empty = next(i for i in range(0, 16, 2) if items[i] & 128)
                    items[first_empty:first_empty+2] = bytes((0, 220))
                member, = (result[i:i+80] for i in range(0x08a3, 0x08a3 + 13 * 80, 80) if result[i+8] == 1)
                assert result[bag:bag + 16] == member[10:26] == items
            if number == 23:
                assert result[0x30c3:0x30c6] == bytes((1, 53, 24)) and result[0x30cc] == plain[0x30cc] == 14
                assert result[0x30c8:0x30ca] == bytes((5, 2))
                assert result[0x12ad:0x12bd] == result[0x08ad:0x08bd] == original_bag[:-2] + bytes((0, 185))
            if number == 24:
                assert result[0x30c3:0x30c6] == bytes((1, 80, 25)) and result[0x30cc] == plain[0x30cc] == 12
                assert result[0x30c8:0x30ca] == bytes((result[0x12a3] - 1, result[0x12a4]))
            if number in (24, 25) and attacker == 5:
                for base, size in ((0x08a3, result[0x30cc]), (0x12a3, result[0x30c4])):
                    member, = (result[i:i+80] for i in range(base, base + size * 80, 80)
                               if result[i+6] == 2 and result[i+8] == 2)
                    assert (member[33], member[60]) == (23, 90), (member[33], member[60])
            if number == 25:
                assert result[0x30c3:0x30c6] == bytes((1, 37, 26)) and result[0x30cc] == plain[0x30cc] == 12
                assert result[0x30c8:0x30ca] == bytes((result[0x12a3] + 1, result[0x12a4]))
                bag = bytearray(plain[0x12ad:0x12bd])
                first = next(i for i in range(0, 16, 2) if bag[i] & 128)
                assert 162 not in bag[1:first:2]
                bag[first:first + 2] = bytes((0, 98))
                assert result[0x12ad:0x12bd] == result[0x08ad:0x08bd] == bag
            report["next_field"] = {"stage": next_stage, "turn": result[0x30c3], "units": result[0x30c4],
                                    "roster": result[0x30cc], "cursor": list(result[0x30c8:0x30ca])}
            assert result[0x312b:0x59a3] == plain[0x312b:0x59a3]
            (evidence / f"stage{next_stage}.SAV").write_bytes(save.read_bytes())
            log = (controls.artifacts / "dosbox.log").read_text(encoding="utf-8", errors="replace")
            report["all_tracks"] = [int(track) for track in re.findall(r"CDROM: Playing track # (\d+)", log)]
            if number == 1:
                assert report["all_tracks"] == [2, 14, 6, 3, 7, 14], report["all_tracks"]
            elif number == 20:
                after_victory = report["all_tracks"][len(report["tracks"]):]
                assert [n for i, n in enumerate(after_victory) if not i or after_victory[i - 1] != n] == [11, 6], after_victory
            elif number in (2, 3, 4, 5, 8, 10, 11, 12, 13, 14, 15, 16, 18, 19, 21, 22, 23, 24, 25, 27, 28):
                tracks = report["all_tracks"]
                expected = {2: [2, 14, 9, 3, 13, 8, 10, 14], 3: [2, 14, 8, 5, 3, 6, 14, 5],
                            4: [2, 5, 20, 3, 20, 5], 5: [2, 5, 21, 3, 16, 15, 10],
                            8: [2, 14, 15, 3, 15, 22, 7], 10: [2, 10, 17, 3, 9, 11, 15],
                            11: [2, 15, 3, 13, 14], 12: [2, 14, 21, 3, 18, 10, 14],
                            13: [2, 14, 10, 3, 13, 14], 14: [2, 14, 16, 3, 14],
                            15: [2, 14, 13, 14], 16: [2, 14, 13, 14, 10],
                            18: [2, 7, 5, 3, 9, 10, 6], 19: [2, 6, 11, 3, 4, 6], 21: [2, 6, 12, 10, 7],
                            22: [2, 7, 10, 9, 3, 4, 7], 23: [2, 7, 11, 3, 5, 12, 7], 24: [2, 7, 9, 3, 13, 2],
                            25: [2, 14, 11, 14], 27: [2, 5, 7, 8, 5], 28: [2, 5, 10, 13, 14]}[number]
                assert [track for i, track in enumerate(tracks) if not i or tracks[i - 1] != track] == expected, tracks
            else:
                tracks = report["all_tracks"]
                # ICON07 在地图 48 的 25 页对白中循环播放第 18 轨。原盘此轨长 34 秒 50 帧。
                assert tracks[:4] == [2, 10, 16, 3] and set(tracks[4:-2]) == {18} and tracks[-2:] == [10, 15], tracks
        return states

    guest = nullcontext()
    if scene_actor or duel or duel_result or terrain_clock or number == 24:
        from fd2_dosbox_snapshot import OwnedRPC
        assert duel or duel_result or terrain_clock or number in (5, 13, 24) or (number == 10 and not handoff)
        guest = OwnedRPC({})
    case = f"stage{number}-handoff" if handoff else f"stage{number}-victory-dialogue"
    if duel:
        case = f"stage{number}-duel-{duel}"
    elif duel_result:
        case = f"stage{number}-duel-result-{duel_result}"
    elif scene_actor and number == 10:
        case = "stage10-scene52"
    elif scene_actor and number == 13 and not handoff:
        case = "stage13-script-turn"
    with guest as rpc:
        record_game(driver, emulator, install, cue, opening, output, fixture, inputs, disc=2 if number >= 18 else 1, cycles=20000,
                    case=case,
                    capture=capture, receipt="recording.json", saved_evidence=f"stage{next_stage}.SAV" if handoff else None, rpc=rpc)


if __name__ == "__main__":
    owned_job_required()
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--handoff", action="store_true")
    mode.add_argument("--duel-invitation", dest="duel", choices=("accept", "decline"),
                      help="击倒最后的目标，确认接受后返回决斗战场或拒绝后进入胜利对白")
    mode.add_argument("--duel-result", choices=("reward", "full", "loss"), help="由决斗战场完成最后一击，核对结算对白和道具")
    parser.add_argument("--room", type=int, choices=(1, 2, 3), default=1, help="第 11 关章序的选择，依次为同意左房、同意中房和两次拒绝")
    mode.add_argument("--next-strike-palette", type=Path, metavar="RECORDING", help="从第 2 关原录制的相邻调色时刻出招")
    parser.add_argument("--scene-actor", action="store_true", help="在 WIN05、ICON11 或 ICON14 的等键对白保存原版活动单位")
    parser.add_argument("--field-phases", action="store_true", help="在 ICON17 末页稍候，记录首回合地图和地形栏小像的实际组合")
    parser.add_argument("--terrain-clock", action="store_true", help="记录 WIN20–22 的原版地形色带，以及 ICON21、ICON23 的对白相位")
    for name in ("driver", "emulator", "install", "cue", "opening", "stage", "fixture", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    args = parser.parse_args()
    run(args.driver, args.emulator, args.install, args.cue, args.opening, args.stage, args.fixture, args.output,
        handoff=args.handoff, palette_reference=args.next_strike_palette.resolve() if args.next_strike_palette else None,
        scene_actor=args.scene_actor, room=args.room, duel=args.duel, duel_result=args.duel_result, field_phases=args.field_phases,
        terrain_clock=args.terrain_clock)
