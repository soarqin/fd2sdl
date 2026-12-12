"""从第 27 关原版背包记录各类道具的窗口、浮字和单位表。"""
from hashlib import sha256
import json
from pathlib import Path
import shutil
from struct import pack_into, unpack_from
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_dosbox_snapshot import OwnedRPC
from fd2_g2_battle_oracle import checksum, crypt
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps.verify_field_damage_session import duel_parameters
from fdps_dosbox_recording import read_field_snapshot, record_game
from fdps_record_dialogue_pages import captured_frames, glyph_masks, keep_frame, record_key, record_response, text_mask
from fdps_window_support import capture_series, reference_entries


# 道具、使用者、槽、共同文本编号及合成材料的槽。三份独立存档均取自同一原版回合。
STORY_CASES = {
    "field-story-a": ((164, 0, 2, 541, None), (173, 1, 0, 541, None), (187, 2, 2, 541, None),
                      (164, 7, 2, 542, None), (187, 6, 4, 545, 5)),
    "field-story-b": ((173, 7, 2, 543, None), (187, 6, 4, 544, None)),
    "field-story-c": ((187, 6, 4, 545, 3),),
}

# 施法者和选格中心。29、33 直接使用原版回合档，其余每例只保留一个受击目标。
PARTY_SPELLS = {
    20: (2, (9,17)), 21: (2, (12,18)),
    26: (4, (6,19)), 27: (4, (10,19)), 28: (4, (10,19)), 29: (7, (18,16)),
    30: (2, (10,19)), 31: (8, (14,17)), 33: (1, (12,18)), 34: (11, (10,19)),
    35: (7, (4,19)), 36: (0, (10,19)), 38: (5, (10,19)), 39: (11, (10,19)),
}


def wait_story_transition(folder, index, after, region, target):
    previous = None
    for _, full, _ in captured_frames(folder, index, after, time.monotonic() + 5):
        current = full.crop(region).tobytes()
        if current == target and previous is not None and previous != current:
            return
        previous = current
    raise AssertionError(("Original terrain color or map pose not reached", folder, region))


def record_story(controls, evidence, report, snapshot, press, units, state, cases, install, auto_pose=None):
    field = install / "FIELD.VFS"
    table = dict(iter_resources(field, ".TXT"))["FIELD.VFS/FDETXT00.TXT"]
    font = dict(iter_resources(field, ".FON"))["FIELD.VFS/FDETXT.FON"]
    states = {}
    for item, caster, slot, fragment, material in cases:
        name = f"item{item}-{fragment}"
        cell = list(units[80*caster:80*caster+2])
        press(*directions(state["cursor"], cell), "ENTER", "ENTER", "RIGHT", "ENTER", "ENTER", *(["DOWN"] * slot), "ENTER")
        before, aim = snapshot(name + "-aim")
        assert before == units and aim["cursor"] == cell
        pages = list(glyph_masks(table, font, fragment))
        frames = {}
        cap = report["captures"][name] = {}
        with capture_series(controls, name, cap, size=(640, 400), interval_ms=8, max_ms=65000,
                            frame_limit=3300) as folder, (folder / "frames.jsonl").open("rb") as index:
            if auto_pose:
                # M270 镜头在 (3,13) 时，框外的这个像素可识别确认瞬间的地形色带。
                region = (622, 216, 623, 217)
                wait_story_transition(folder, index, 0, region, auto_pose.crop(region).tobytes())
            after = record_key(controls, "ENTER", cap)
            for number, mask in enumerate(pages, 1):
                first = mask.index(255)
                def matches(image):
                    ink = image.getpixel((138 + first % 147, 131 + first // 147))
                    return text_mask(image, ink) == mask
                automatic = fragment == 543 and number == len(pages)
                after = record_response(evidence, frames, f"{name}-page{number}", folder, index, after,
                                        matches, 0 if automatic else 1300, timeout=14)
                if number == 1:
                    waiting, _ = snapshot(name + "-dialogue")
                    assert waiting == before
                    if auto_pose:
                        region = (0, 0, 640, 236)
                        index.seek(0, 2)
                        wait_story_transition(folder, index, after, region, auto_pose.crop(region).tobytes())
                if not automatic:
                    after = record_key(controls, "ENTER", cap)
            record_response(evidence, frames, name + "-field", folder, index, after + 950,
                            lambda image: not matches(image), 2300, timeout=12)
        after_units, state = snapshot(name + "-result")
        assert state["cursor"] == cell and after_units[80*caster+5] == units[80*caster+5] | 128
        assert after_units[:80*caster] == units[:80*caster] and after_units[80*(caster+1):] == units[80*(caster+1):]
        if fragment in (541, 544):
            expected = bytearray(units)
            expected[80*caster+5] |= 128
            assert after_units == expected
        (evidence / (name + "-ACTORS.BIN")).write_bytes(after_units)
        states[name] = dict(item=item, caster=caster, slot=slot, fragment=fragment, material=material,
                            cell=cell, camera=aim["camera"], frames=frames)
        print(name, "original dialogue pages", len(pages), "actor table verified", flush=True)
        units = after_units
    return states

def directions(start, end):
    dx, dy = end[0] - start[0], end[1] - start[1]
    return ["RIGHT" if dx > 0 else "LEFT"] * abs(dx) + ["DOWN" if dy > 0 else "UP"] * abs(dy)


def spell_captures(controls, evidence, report, frames, popup_clocks=False, raster=None, rpc=None):
    def capture(name, key, seconds, sample_clock=None):
        cap = report["captures"][name] = {}
        if raster == "target" and name == "cast":
            rpc.target(evidence)
        trace_popups = raster == "popup" and name == "cast"
        with capture_series(controls, name, cap, size=(640, 400), interval_ms=65 if trace_popups else 24,
                            max_ms=120000 if trace_popups else (seconds + 5)*1000,
                            frame_limit=1900 if trace_popups else (seconds + 5)*44) as folder:
            if name == "cast":
                # 同一视口内留一轮施法前的水色和小像动作，便于核对确认键落在哪次刷新。
                time.sleep(2)
            if sample_clock:
                cap["before_input"] = sample_clock("before-input")
            key_started = time.monotonic()
            controls.key(key)
            delivery = controls.trace[-1]["delivery"]
            assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
            until = time.monotonic() + seconds
            if trace_popups:
                rpc.popups(evidence, sample_clock)
                time.sleep(2)
            elif sample_clock:
                time.sleep(.55)
                cap["during_effect"] = sample_clock("during-effect")
                if popup_clocks:
                    # 已有整窗记录在确认后约 2.5、3.8、5.1 秒绘制三轮浮字。按实际队列核实每次取样。
                    for label, seconds_after_key, glyphs, targets in (
                        ("attack", 2.5, [59, 60, 60], [1, 2, 6]),
                        ("defense", 3.8, [61, 62, 63], [1, 2]),
                        ("accuracy", 5.1, [61, 62, 64], [1, 2, 6]),
                    ):
                        time.sleep(max(0, key_started + seconds_after_key - time.monotonic()))
                        clock = sample_clock(label)
                        assert clock["popup_targets"] == [slot for slot in targets for _ in range(3)]
                        assert clock["popup_glyphs"] == glyphs * len(targets), clock
                        cap[label] = clock
            time.sleep(max(0, until-time.monotonic()))
        kept = frames[name] = {}
        start = delivery["down_tick_ms"]
        rows = [row for row in cap["frames"] if row["arrival_tick_ms"] >= start + (0 if name == "cast" else 750)]
        if name == "cast":
            rows = cap["frames"]
        for row in rows:
            with Image.open(folder / row["file"]) as shot:
                assert shot.size == (640, 400)
                keep_frame(kept, folder, row, shot.convert("RGB"), evidence, name)
        assert kept and cap["summary"]["backend"] == "WGC-HWND-session"
    return capture


def record_party_spell(controls, evidence, report, snapshot, press, units, state, spell, install, rpc, popup_clocks=False,
                       raster=None):
    caster, center = PARTY_SPELLS[spell]
    at = caster * 80
    learned = [i for i in range(40) if units[at+26+i//8] & (1 << (i%8))]
    frames = {}
    capture = spell_captures(controls, evidence, report, frames, popup_clocks, raster, rpc)
    press(*directions(state["cursor"], units[at:at+2]), "ENTER", "ENTER", "LEFT")
    index = learned.index(spell)
    if index:
        press("ENTER", *(["DOWN"] * (index - 1)))
    capture("list", "DOWN" if index else "ENTER", 2)
    capture("aim", "ENTER", 2)
    before, first = snapshot("aim")
    assert before == units
    press("ESC")
    before, _ = snapshot("cancel")
    assert before == units
    press("ENTER", *directions(first["cursor"], center))
    before, aim = snapshot("again")
    assert before == units and aim["cursor"] == list(center)
    destination = (9, 18)
    if spell == 21:
        capture("destination", "ENTER", 2)
        before, second = snapshot("destination")
        assert before == units and second["cursor"] == list(center)
        press("ENTER")  # 队友占据的起点不能当作目的地。
        before, occupied = snapshot("occupied")
        assert before == units and occupied["cursor"] == list(center)
        press(*directions(center, (10, 18)), "ENTER")
        before, blocked = snapshot("blocked-terrain")
        assert before == units and blocked["cursor"] == [10, 18]
        press("LEFT")
        before, aim = snapshot("landing")
        assert before == units and aim["cursor"] == list(destination)
    def sample_clock(label):
        # 同一轮完整快照已核对平坦 DS 和对象基址。趁等键或特效时只读一次，保留原始时钟区供复核。
        from fdps.check_le import read_model
        _, objects, _, _, _ = read_model((install / "FDPS.EXE").read_bytes())
        start, end = 0x60150, 0x69d68
        src = aim["data_base"] - objects[1].relbase + start
        previous = rpc.record["snapshots"][-1]
        assert previous["view_linear_base"] == 0 and previous["view_selector"] == previous["registers_before"]["DS"]
        raw = evidence / (label.upper() + ".BIN")
        command = f"EXEC MEMDUMPBIN {previous['view_selector']:X}:{src:X} {end-start:X} {raw}"
        t0 = time.perf_counter_ns()
        reply = rpc.request(command)
        t1 = time.perf_counter_ns()
        assert any("Memory dump binary success." in line for line in reply)
        data = raw.read_bytes()
        def get(va):
            return unpack_from("<I", data, va-start)[0]
        assert len(data) == end-start and get(0x69cf4) == 27 and get(0x60150) == 52 and get(0x69cd8) == aim["actor_table"]
        steps = 25 * get(0x60168) + get(0x69d1c)
        assert steps % 16 == get(0x69cc8) and get(0x69d24) < 40
        glyphs = get(0x64378)
        assert glyphs <= 9
        return {"game_tick": get(0x69d64), "actor_steps": steps, "actor_clock": get(0x69d18),
                "terrain_phase": get(0x69d24), "terrain_clock": get(0x69d20), "raw": raw.name,
                "popup_targets": list(data[0x641e8-start:0x641e8-start+glyphs]),
                "popup_glyphs": list(data[0x642b0-start:0x642b0-start+glyphs]),
                "sample_started_ns": t0, "sample_finished_ns": t1}

    capture("cast", "ENTER", 10 if spell == 33 else 14, sample_clock if spell in (20,21,33) else None)
    after, result = snapshot("cast")
    expected = bytearray(units)
    expected[at+5] |= 128
    if spell in (20, 21):
        pack_into("<H", expected, at+68, unpack_from("<H", units, at+68)[0] - 50)
        targets = [0] if spell == 21 else [i for i in range(len(units)//80)
                   if not units[80*i+5] & 1 and units[80*i+6] == units[at+6] and
                   abs(units[80*i]-center[0]) + abs(units[80*i+1]-center[1]) <= 3]
        experience = 0
        if spell == 21:
            assert units[:2] == bytes(center)
            expected[:2] = bytes(destination)
        else:
            assert targets == [1, 2, 6], targets
            for slot in targets:
                start = 80*slot
                for attr in (34, 35, 36):
                    old, current = units[start+attr], after[start+attr]
                    assert current == old if old else current in (2, 3)
                    if not old:
                        experience += units[start+33]*10
                    expected[start+attr] = current
                expected[start+72:start+80] = after[start+72:start+80]
            experience //= units[at+33] + 30
            expected[at+60] += experience
        assert after == expected, [(i,a,b) for i,(a,b) in enumerate(zip(after,expected)) if a != b]
        (evidence / "AFTER-ACTORS.BIN").write_bytes(after)
        return {"caster": caster, "spell": spell, "aim": first, "cast_aim": aim, "center": list(center),
                "destination": list(destination) if spell == 21 else None, "targets": targets,
                "experience": experience, "after": result, "frames": frames}
    if spell != 33:
        _, chance, reach, radius, cost = duel_parameters(install, units, caster, 14, spell)
        targets = attack_targets(units, caster, center, reach, radius, True)
        expected_targets = {"field-spell29":[18,27], "field-spell31-ray":[32,14]}.get(report["case"], [14])
        assert targets == expected_targets, targets
        enemy = dict(iter_resources(install / "MISC.VFS", ".DAT"))["MISC.VFS/ENEMYDAT.DAT"]
        amounts, experience = [], 0
        for slot in targets:
            hp = unpack_from("<H", units, slot*80+64)[0]
            remaining = unpack_from("<H", after, slot*80+64)[0]
            power = duel_parameters(install, units, caster, slot, spell)[0]
            damage = hp - remaining
            assert remaining > 0 and (damage in {9*power//10+power*r//1000 for r in range(100)} or
                                      (chance < 100 and damage == 0))
            amounts.append(damage)
            maximum = unpack_from("<H", units, slot*80+66)[0]
            experience += enemy[(units[slot*80+7]-60)*10+9] * units[slot*80+33] * damage // maximum
            pack_into("<H", expected, slot*80+64, remaining)
        experience //= units[at+33] + 30
        expected[at+60] += experience
        pack_into("<H", expected, at+68, unpack_from("<H", units, at+68)[0]-cost)
        assert after == expected, [(i,a,b) for i,(a,b) in enumerate(zip(after,expected)) if a != b]
        (evidence / "AFTER-ACTORS.BIN").write_bytes(after)
        return {"caster": caster, "spell": spell, "aim": first, "cast_aim": aim, "center": list(center),
                "targets": targets, "amounts": amounts, "experience": experience, "after": result, "frames": frames}
    targets = [i for i in range(len(units)//80) if units[80*i+6] == units[at+6] and not units[80*i+5] & 1
               and abs(units[80*i]-center[0]) + abs(units[80*i+1]-center[1]) <= 2]
    experience = 0
    for slot in targets:
        start = 80*slot
        hp, maximum = unpack_from("<HH", units, start+64)
        assert maximum-hp <= 720
        pack_into("<H", expected, start+64, maximum)
        level = units[start+33] + (30 if 15 <= units[start+7] < 34 else 0)
        experience += (maximum-hp) * 25 * level // maximum
    experience //= units[at+33] + 30
    expected[at+60] += experience
    pack_into("<H", expected, at+68, unpack_from("<H", units, at+68)[0]-55)
    assert after == expected, [(i,a,b) for i,(a,b) in enumerate(zip(after,expected)) if a != b]
    (evidence / "AFTER-ACTORS.BIN").write_bytes(after)
    return {"caster": caster, "spell": spell, "aim": first, "cast_aim": aim, "center": list(center), "targets": targets,
            "experience": experience, "after": result, "frames": frames}


def record_player_quake(controls, evidence, report, snapshot, press, units, state, spell, radius):
    cell = (13, 18)
    frames = {}
    capture = spell_captures(controls, evidence, report, frames)

    press(*directions(state["cursor"], cell), "ENTER", "ENTER", "LEFT", "ENTER", *(["DOWN"] * (spell - 8)))
    capture("aim", "ENTER", 3)
    before, aim = snapshot("aim")
    assert before == units and aim["cursor"] == list(cell)
    outside = (cell[0] - radius - 1, cell[1])
    press(*directions(cell, outside), "ENTER")
    before, rejected = snapshot("outside")
    assert before == units and rejected["cursor"] == list(outside)
    capture("cancel", "ESC", 3)
    before, _ = snapshot("cancel")
    assert before == units
    press("ENTER")
    before, again = snapshot("again")
    assert before == units and again["cursor"] == list(cell)
    press(*directions(cell, (9,18)))
    capture("cast", "ENTER", 10 if spell == 11 else 7)
    after, state = snapshot("cast")
    expected = bytearray(units)
    expected[5*80+5] |= 0x80
    pack_into("<H", expected, 5*80+68, 0)
    assert after == expected, [(i,x,y) for i,(x,y) in enumerate(zip(expected, after)) if x != y]
    (evidence / "AFTER-ACTORS.BIN").write_bytes(after)
    return {"caster": 5, "spell": spell, "aim": aim, "rejected": rejected, "after": state, "frames": frames}


def record_targeting(controls, evidence, report, snapshot, press, units, state, cases):
    def capture(name, key, *, quake=False):
        record = report["captures"][name] = {}
        with capture_series(controls, name, record, size=(640, 400), interval_ms=8 if quake else 25,
                            max_ms=9000, frame_limit=520) as folder:
            controls.key(key)
            delivery = controls.trace[-1]["delivery"]
            assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
            time.sleep(4 if quake else 2.8)
        dest = evidence / name
        dest.mkdir()
        frames = {}
        timeline = []
        start = delivery["down_tick_ms"] if quake else delivery["up_tick_ms"] + 650
        rows = [row for row in record["frames"] if row["arrival_tick_ms"] >= start]
        if quake:
            previous = [row for row in record["frames"] if row["arrival_tick_ms"] < start]
            rows = previous[-1:] + rows
        for row in rows:
            path = folder / row["file"]
            with Image.open(path) as image:
                assert image.size == (640, 400)
                digest = sha256(image.convert("RGB").tobytes()).hexdigest()
            if digest not in frames:
                shutil.copyfile(path, dest / path.name)
                frames[digest] = name + "/" + path.name
            if quake:
                timeline.append(frames[digest])
        assert frames and record["summary"]["backend"] == "WGC-HWND-session"
        return timeline if quake else list(frames.values())

    states = {}
    for item, caster, slot, aim, acted in cases:
        name = f"ITEM{item}"
        cell = units[80*caster:80*caster+2]
        assert units[80*caster+10+2*slot:80*caster+12+2*slot] == bytes((0, item))
        press(*directions(state["cursor"], cell), "ENTER", "ENTER", "RIGHT", "ENTER", "ENTER", *(["DOWN"]*slot))
        frames = {"select": capture(name + "-select", "ENTER")}
        before, selection = snapshot(name + "-select")
        assert before == units
        first = selection["cursor"]
        if item in (34, 204):
            assert first == list(cell)
            frames["reject"] = capture(name + "-reject", "ENTER")
            before, rejected = snapshot(name + "-reject")
            assert before == units and rejected["cursor"] == first
        press(*directions(first, aim))
        before, aimed = snapshot(name + "-aim")
        assert before == units and aimed["cursor"] == list(aim)
        frames["result"] = capture(name + "-result", "ENTER", quake=item == 12)
        after, state = snapshot(name + "-result")
        expected = bytearray(units)
        if acted:
            expected[caster*80+5] |= 128
        assert state["cursor"] == list(aim)
        assert after == expected, (name, [(i,a,b) for i,(a,b) in enumerate(zip(expected, after)) if a!=b][:12])
        result_rng = state["random_state"]
        if not acted:
            frames["cancel"] = capture(name + "-cancel", "ESC")
            press("ESC", "ESC", "ESC", "ESC")
            after, state = snapshot(name + "-cancel")
            assert after == units and state["cursor"] == list(cell)
        states[name] = dict(caster=caster, slot=slot, acted=acted, cell=list(aim), first_target=first,
                            cursor_after=state["cursor"], camera=aimed["camera"], frames=frames,
                            random_at_aim=aimed["random_state"], random_at_result=result_rng)
        (evidence / (name + "-ACTORS.BIN")).write_bytes(after)
        print(name, "first", first, "aim", aim, "acted", acted, "screens", {k:len(v) for k,v in frames.items()}, flush=True)
        units = after
    return states


DAMAGE_CASES = {
    "field-damage-a": ((11,1,0,(14,17),200), (47,2,1,(10,17),30), (50,5,0,(13,16),80),
                       (53,6,0,(9,17),150), (54,8,1,(13,16),200), (88,10,2,(14,17),100)),
    "field-damage-b": ((9,1,0,(13,17),130), (10,2,1,(11,17),150), (35,5,0,(14,17),100),
                       (55,6,0,(9,17),200), (90,8,1,(13,16),100), (98,0,5,(12,17),300)),
    "field-damage-c": ((160,1,0,(12,17),200), (161,2,1,(11,17),300), (162,5,0,(14,17),500)),
    "field-damage-d": ((195,1,0,(13,17),100), (196,2,1,(11,17),100), (197,5,0,(14,17),100),
                       (200,6,0,(10,17),150), (201,8,1,(13,16),150), (202,10,2,(14,17),150)),
    "field-damage-e": ((205,1,0,(13,17),200), (206,2,1,(11,17),200), (207,5,0,(14,17),200),
                       (210,6,0,(10,17),400), (211,8,1,(13,16),400), (212,10,2,(14,17),400)),
}

QUAKE_RAY_CASES = ((198,1,0,(13,17),100), (203,2,1,(11,17),150), (190,6,0,(9,17),400),
                   (199,5,0,(13,16),300), (99,0,2,(8,18),9999))


def attack_targets(units, caster, aim, reach, area, damage):
    eligible = [i for i in range(len(units)//80) if not units[i*80+5]&1 and (units[i*80+6] == 0) == damage]
    if reach < 16:
        return [i for i in eligible if abs(aim[0]-units[i*80]) + abs(aim[1]-units[i*80+1]) <= area]
    x, y = units[80*caster:80*caster+2]
    dx, dy = aim[0]-x, aim[1]-y
    assert (dx == 0) != (dy == 0)
    dx, dy = (dx > 0)-(dx < 0), (dy > 0)-(dy < 0)
    by_cell = {tuple(units[80*i:80*i+2]): i for i in eligible}
    line = ((x+dx*n, y+dy*n) for n in range(1, reach-16+1))
    return [by_cell[cell] for cell in line if cell in by_cell]


def record_area_items(controls, evidence, report, snapshot, press, units, state, cases, install, damage):
    table = dict(iter_resources(install / "MISC.VFS", ".DAT"))["MISC.VFS/ITEM.DAT"]
    states = {}
    for item, caster, slot, aim, power in cases:
        name = f"ITEM{item}"
        row = table[23*item:23*(item+1)]
        assert row[13] in ((1, 2, 3, 4, 7, 8, 9, 30) if damage else (32,))
        assert row[21] == (0 if damage else 1) and unpack_from("<h", row, 14)[0] == power
        assert units[caster*80+11+2*slot] == item
        press(*directions(state["cursor"], units[caster*80:caster*80+2]), "ENTER", "ENTER", "RIGHT", "ENTER", "ENTER")
        press(*(["DOWN"]*slot), "ENTER")
        before, selection = snapshot(name+"-select")
        first = selection["cursor"]
        press(*directions(first, aim))
        aimed, selection = snapshot(name+"-aim")
        assert aimed == before == units and selection["cursor"] == list(aim), (name, first, aim, selection["cursor"])
        record = report["captures"][name] = {}
        with capture_series(controls, name, record, size=(640, 400), interval_ms=25, max_ms=17500, frame_limit=650) as folder:
            controls.key("ENTER")
            delivery = controls.trace[-1]["delivery"]
            assert int(delivery["hwnd"],16) == int(record["ready"]["hwnd"],16)
            time.sleep(7 if damage else 5.5)
        after, state = snapshot(name+"-result")
        assert state["cursor"] == list(aim)
        expected = bytearray(units)
        expected[caster*80+5] |= 128
        targets = attack_targets(units, caster, aim, row[16], row[18], damage)
        cx, cy = selection["camera"]
        visible = [i for i in targets if cx <= units[80*i] < cx+13 and cy-1 <= units[80*i+1] <= cy+8]
        assert targets and state["targets"][:4*len(visible)] == [i for i in visible for _ in range(4)], (name, visible, state["targets"])
        amounts = []
        for actor in targets:
            hp, maximum = unpack_from("<HH", units, actor*80+64)
            if actor in visible:
                j = visible.index(actor)
                digits = [g-(0 if damage else 39) for g in state["glyphs"][4*j:4*j+4] if g != 255]
                assert digits and all(0<=d<=9 for d in digits)
                value = int("".join(map(str,digits)))
            else:
                # sub_1F510 只登记镜头内的数字。这里的镜头外目标须幸存，才能从实测 HP 唯一确定伤害。
                remaining = unpack_from("<H", after, actor*80+64)[0]
                assert damage and 0 < remaining <= hp
                value = hp-remaining
            assert value in {9*power//10 + power*r//1000 for r in range(100)}
            amounts.append(value)
            result = max(0, hp-value) if damage else min(maximum, hp+value)
            pack_into("<H", expected, actor*80+64, result)
            if damage and not result:
                assert expected[actor*80+49] == 255
                expected[actor*80+3] = 0
                expected[actor*80+5] = 1
        if row[13] <= 4:
            at, last = caster*80+10+2*slot, caster*80+24
            expected[at:last] = expected[at+2:last+2]
            expected[last] = 128
        assert expected == after, (name, [(i,a,b) for i,(a,b) in enumerate(zip(expected,after)) if a!=b][:20])
        (evidence / (name+"-ACTORS.BIN")).write_bytes(after)
        dest = evidence / name
        dest.mkdir()
        frames = {}
        for record_frame in record["frames"]:
            if record_frame["arrival_tick_ms"] < delivery["down_tick_ms"]:
                continue
            path = folder / record_frame["file"]
            with Image.open(path) as image:
                assert image.size == (640,400)
                digest = sha256(image.convert("RGB").tobytes()).hexdigest()
            if digest not in frames:
                shutil.copyfile(path, dest / path.name)
                frames[digest] = name + "/" + path.name
        assert len(frames)>10 and record["summary"]["backend"] == "WGC-HWND-session"
        states[name] = dict(caster=caster, slot=slot, targets=targets, amounts=amounts, cell=list(aim), power=power,
                            first_target=first, camera=selection["camera"], cursor_after=state["cursor"], frames=frames,
                            effect=row[13], popup_targets=visible, random_at_aim=selection["random_state"],
                            random_at_result=state["random_state"])
        print(name, "targets", targets, "damage" if damage else "HP recovery", amounts, flush=True)
        units = after
    return states


def run(driver, emulator, install, cue, reference, output, *, case="field-mp", pose=None, popup_clocks=False,
        cycles=60000, raster=None):
    boosts = case == "field-stat-items"
    targeting = case in ("field-targeting", "field-special-aim")
    reusable = case == "field-reusable"
    damage = case in DAMAGE_CASES or case == "field-quake-rays"
    story = case in STORY_CASES
    original = reference / "round3.SAV"
    inputs = reference_entries(reference, [original, reference / "SAVE-WRITE-BUFFER.BIN",
                                            reference / "title-wgc.png", reference / "report.json"])
    assert original.read_bytes() == (reference / "SAVE-WRITE-BUFFER.BIN").read_bytes()
    plain = bytearray(decode_save(original))
    actor = 0x12a3
    assert plain[0x30c3:0x30ca] == bytes((3, 52, 27, 3, 12, 10, 18))
    player_quake = case in ("field-player-quake", "field-player-quake11")
    party_spell = next((s for s in PARTY_SPELLS if case.removesuffix("-ray") == f"field-spell{s}"), None)
    if player_quake or party_spell:
        cases = ()
    elif story:
        cases = STORY_CASES[case]
    elif damage:
        cases = QUAKE_RAY_CASES if case == "field-quake-rays" else DAMAGE_CASES[case]
    elif reusable:
        cases = ((28,1,2,(13,17),400), (36,2,0,(11,17),200), (40,10,7,(14,17),200),
                 (51,0,1,(13,18),80), (52,3,0,(12,19),120), (74,9,1,(11,19),200), (168,4,1,(12,18),120))
    elif case == "field-special-aim":
        cases = ((34, 1, 0, (14, 17), False), (12, 0, 2, (12, 16), True))
    elif targeting:
        cases = ((67, 0, 2, (12, 18), False), (204, 0, 1, (11, 17), True),
                 (208, 1, 0, (12, 16), True), (213, 2, 2, (10, 17), True), (14, 6, 0, (10, 17), True))
    elif boosts:
        cases = ((214, 0, 2, 0, 15), (215, 1, 0, 0, 15), (216, 2, 1, 0, 7),
                 (217, 3, 0, 0, 7), (218, 5, 0, 0, 7), (221, 10, 0, 10, 1))
    else:
        cases = ((183, 1, 3, 0, 40), (184, 3, 2, 3, 100), (185, 5, 0, 10, 250))
    auto_pose = None
    if pose is not None:
        base = output.parent
        receipt = json.loads((base / "report.json").read_bytes())
        assert case == receipt["case"] == "field-story-b" and receipt["passed"]
        pages = receipt["states"]["item173-543"]["frames"]["item173-543-page1"]
        assert pose.relative_to(base).as_posix() in pages.values()
        inputs.extend(reference_entries(base, [pose, base / "report.json", base / "fixture.sav"]))
        with Image.open(pose) as source:
            auto_pose = source.convert("RGB")
    changes = []
    if party_spell in (20, 21):
        caster, center = PARTY_SPELLS[party_spell]
        at = actor + caster*80
        plain[at+26+party_spell//8] |= 1 << (party_spell % 8)
        changes.append({"actor": caster, "learned_spell": party_spell})
        if party_spell == 20:
            at = actor + 6*80
            changes.extend([{"actor": 6, "cell": [list(plain[at:at+2]), list(center)]},
                            {"actor": 6, "defense_boost": [plain[at+35], 4]}])
            plain[at:at+2] = bytes(center)
            plain[at+35] = 4
    elif party_spell and party_spell not in (29,33):
        caster, center = PARTY_SPELLS[party_spell]
        at = actor + caster*80
        mask = 1 << (party_spell % 8)
        if not plain[at+26+party_spell//8] & mask:
            plain[at+26+party_spell//8] |= mask
            changes.append({"actor": caster, "learned_spell": party_spell})
        if plain[at+38]:
            changes.append({"actor": caster, "action_lock": [plain[at+38], 0]})
            plain[at+38] = 0
        if plain[at+60] >= 80:
            changes.append({"actor": caster, "experience": [plain[at+60], 0]})
            plain[at+60] = 0
        target = actor + 14*80
        if tuple(plain[target:target+2]) != center:
            changes.append({"actor": 14, "cell": [list(plain[target:target+2]), list(center)]})
            plain[target:target+2] = bytes(center)
        changes.append({"actor": 14, "hp_max": [unpack_from("<HH", plain, target+64), (2500, 32000)]})
        pack_into("<HH", plain, target+64, 2500, 32000)
        radius = duel_parameters(install, plain[actor:], caster, 14, party_spell)[3]
        for slot in range(52):
            at = actor + slot*80
            x, y = plain[at:at+2]
            if slot != 14 and plain[at+6] == 0 and not plain[at+5] & 1 and abs(x-center[0])+abs(y-center[1]) <= radius:
                plain[at+5] |= 1
                changes.append({"actor": slot, "absent": True})
        if case == "field-spell31-ray":
            # 让低槽位的敌人位于准星后，只有从近到远扫描整条射线才会得到 32、14 的顺序。
            near = actor + 32*80
            changes.extend([{"actor": 14, "cell": [list(center), [16,17]]},
                            {"actor": 32, "cell": [list(plain[near:near+2]), list(center)]},
                            {"actor": 32, "hp_max": [unpack_from("<HH",plain,near+64),(2500,32000)]}])
            plain[target:target+2] = bytes((16,17))
            plain[near:near+2] = bytes(center)
            pack_into("<HH", plain, near+64, 2500, 32000)
    if player_quake:
        # 队员 5 原本就会地震。保留地震范围内的飞行敌人和范围外的地面敌人，便于逐字节复核。
        at = actor + 5*80
        spell = 11 if case == "field-player-quake11" else 10
        table = dict(iter_resources(install / "MISC.VFS", ".DAT"))["MISC.VFS/MAGICDAT.DAT"]
        radius, cost = table[7*spell+4:7*spell+6]
        assert plain[at:at+2] == bytes((13,18)) and plain[at+26+spell//8] & (1 << (spell%8))
        changes.append({"actor": 5, "mp": [unpack_from("<H", plain, at+68)[0], cost]})
        pack_into("<H", plain, at+68, cost)
        for slot in range(52):
            at = actor + 80*slot
            x, y = plain[at:at+2]
            if (plain[at+6] == 0 and not plain[at+5] & 1 and abs(x-13)+abs(y-18) <= radius and
                    plain[at+32] not in (22,23,24,31,37)):
                changes.append({"actor": slot, "absent": True})
                plain[at+5] |= 1
    for item, caster, slot, _, _ in cases:
        at = actor + caster*80 + 10 + 2*slot
        assert plain[at] == 0 or ((reusable or damage) and plain[at] == 64 and plain[at+1] == item)
        if plain[at+1] != item:
            changes.append({"actor": caster, "slot": slot, "item": [plain[at+1], item]})
            plain[at+1] = item
    if story:
        for item, caster, _, fragment, material in cases:
            base = actor + 80 * caster
            if fragment == 542:
                at = base + 26 + 29 // 8
                assert plain[at] & 32
                plain[at] &= ~32
                changes.append({"actor": caster, "removed_known_spell": 29})
            if material is not None:
                at = base + 10 + 2 * material
                assert plain[at] == 0
                changes.append({"actor": caster, "slot": material, "item": [plain[at+1], 163]})
                plain[at+1] = 163
    elif reusable:
        for unit, missing in ((1,50),(6,12)):
            at = actor + 80*unit + 64
            hp, maximum = unpack_from("<HH", plain, at)
            changes.append({"actor":unit, "hp":[hp,maximum-missing]})
            pack_into("<H", plain, at, maximum-missing)
    elif damage:
        if any(caster == 8 for _, caster, _, _, _ in cases):
            at = actor + 8*80 + 0x26
            assert plain[at] == 2
            plain[at] = 0
            changes.append({"actor":8, "action_lock":[2,0]})
        # 第一组保留原版 HP，最后一次使用自然击倒 14 号。其余各组隔离掉落事件。
        if case != "field-damage-a":
            table = dict(iter_resources(install / "MISC.VFS", ".DAT"))["MISC.VFS/ITEM.DAT"]
            actors = plain[actor:actor+52*80]
            totals = [0]*52
            for item, caster, _, aim, power in cases:
                row = table[23*item:23*(item+1)]
                for i in attack_targets(actors, caster, aim, row[16], row[18], True):
                    totals[i] += power
            for i, total in enumerate(totals):
                base = actor + i*80
                hp, maximum = unpack_from("<HH", plain, base+64)
                if total >= hp and total:
                    pack_into("<HH", plain, base+64, total+1, max(maximum, total+1))
                    changes.append({"actor":i, "hp":[hp,total+1], "max_hp":[maximum,max(maximum,total+1)]})
    elif not boosts and not targeting and not player_quake and not party_spell:
        assert unpack_from("<HH", plain, actor + 68) == (269, 269)
        pack_into("<H", plain, actor + 68, 268)
        changes.append({"actor": 0, "mp": [269, 268]})

    def capture(controls, save, evidence, report):
        shutil.copyfile(save, evidence / "fixture.sav")
        report["fixture"]["path"] = str(output / "fixture.sav")
        report["fixture_edits"] = {"base": str(original), "changes": changes}
        with Image.open(reference / "title-wgc.png") as screen:
            title = screen.convert("RGB")
        assert controls.wait(title, startup=True, timeout=40).tobytes() == title.tobytes()

        def press(*keys):
            for key in keys:
                controls.key(key)
                time.sleep(.75)

        def snapshot(name):
            for attempt in range(5):
                try:
                    units, state = read_field_snapshot(rpc, install, controls.artifacts, f"{name.lower()}-{attempt}", 27, 52,
                                                     terrain_clock=party_spell in (20, 21), item_result=True,
                                                     item_columns=48 if reusable or damage or party_spell else 4)
                    assert state["turn"] == 3
                    return units, state
                except ValueError as error:
                    if "RPC尚未在已证32bit protected DS" not in str(error) or attempt == 4:
                        raise
                    time.sleep(.12)

        press("DOWN", "DOWN", "ENTER")
        time.sleep(5)
        units, state = snapshot("field")
        assert state["cursor"] == [10, 18] and units == plain[actor:actor+52*80]
        if player_quake or party_spell:
            states = (record_party_spell(controls, evidence, report, snapshot, press, units, state, party_spell, install, rpc, popup_clocks, raster) if party_spell else
                      record_player_quake(controls, evidence, report, snapshot, press, units, state, spell, radius))
            report["rpc"] = rpc.record
            return states
        if story:
            if auto_pose:
                assert fixture.read_bytes() == (output.parent / "fixture.sav").read_bytes()
                report["auto_page_input"] = pose.relative_to(output.parent).as_posix()
            states = record_story(controls, evidence, report, snapshot, press, units, state,
                                  cases[:1] if auto_pose else cases, install, auto_pose)
            report["rpc"] = rpc.record
            return states
        if targeting:
            states = record_targeting(controls, evidence, report, snapshot, press, units, state, cases)
            report["rpc"] = rpc.record
            return states
        if reusable or damage:
            states = record_area_items(controls, evidence, report, snapshot, press, units, state, cases, install, damage)
            report["rpc"] = rpc.record
            return states
        states = {}
        for item, caster, slot, target, power in cases:
            name = f"ITEM{item}" if boosts else f"MP{item}"
            begin = caster * 80 + 10 + 2 * slot
            assert units[begin:begin+2] == bytes((0, item))
            cell, aim = units[caster*80:caster*80+2], units[target*80:target*80+2]
            press(*directions(state["cursor"], cell), "ENTER", "ENTER", "RIGHT", "ENTER", "ENTER")
            press(*(["DOWN"] * slot), "ENTER")
            before, selection = snapshot(name + "-selection")
            assert before == units
            first_target = selection["cursor"]
            press(*directions(selection["cursor"], aim))
            before, selection = snapshot(name + "-aim")
            print(name, "target", selection["cursor"], "camera", selection["camera"], flush=True)
            assert before == units and selection["cursor"] == list(aim)
            record = report["captures"][name] = {}
            with capture_series(controls, name, record, size=(640, 400), interval_ms=25, max_ms=16000, frame_limit=600) as folder:
                controls.key("ENTER")
                delivery = controls.trace[-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                time.sleep(5)
            after, state = snapshot(name + "-after")
            print(name, "glyphs", state["glyphs"], "targets", state["targets"], "cursor", state["cursor"], flush=True)
            assert state["targets"] == [target] * 4
            current, maximum = unpack_from("<HH", units, target*80 + 68)
            if boosts or maximum:
                digits = [value - 13 for value in state["glyphs"] if value != 255]
                assert digits and all(0 <= d <= 9 for d in digits)
                amount = int("".join(map(str, digits)))
                if boosts:
                    assert amount == power
                else:
                    assert amount in {9 * power // 10 + power * r // 1000 for r in range(100)}
            else:
                assert state["glyphs"] == [52, 53, 54, 54]
                amount = 0
            expected = bytearray(units)
            expected[begin:caster*80+24] = units[begin+2:caster*80+26]
            expected[caster*80+24] = 128
            expected[caster*80+5] |= 128
            if boosts:
                # +0x3e 的基值同时影响命中与回避。本存档的受益者没有临时加成。
                fields = {214: (66,), 215: (70,), 216: (55, 72), 217: (57, 74), 218: (62, 76, 78), 221: (59,)}
                for field in fields[item]:
                    at = target*80 + field
                    fmt = "<B" if field == 59 else "<H"
                    pack_into(fmt, expected, at, unpack_from(fmt, units, at)[0] + amount)
            else:
                pack_into("<H", expected, target*80 + 68, min(maximum, current + amount))
            assert after == expected, [(i, x, y) for i, (x, y) in enumerate(zip(after, expected)) if x != y][:30]
            (evidence / (name + "-ACTORS.BIN")).write_bytes(after)
            frames = {}
            (evidence / name).mkdir()
            for frame in record["frames"]:
                if frame["arrival_tick_ms"] < delivery["up_tick_ms"]:
                    continue
                path = folder / frame["file"]
                with Image.open(path) as source:
                    assert source.size == (640, 400)
                    digest = sha256(source.convert("RGB").tobytes()).hexdigest()
                if digest not in frames:
                    dest = evidence / name / frame["file"]
                    shutil.copyfile(path, dest)
                    frames[digest] = dest.relative_to(evidence).as_posix()
            assert len(frames) > 10 and record["summary"]["backend"] == "WGC-HWND-session"
            states[name] = dict(caster=caster, slot=slot, target=target, power=power, amount=amount, cell=list(aim),
                                first_target=first_target, camera=selection["camera"], cursor_after=state["cursor"],
                                camera_after=state["camera"], glyphs=state["glyphs"], frames=frames)
            units = after
        report["rpc"] = rpc.record
        return states

    if raster:
        from fdps_spell20_raster import SpellRasterRPC
        connection = SpellRasterRPC(install / "FDPS.EXE")
    else:
        connection = OwnedRPC({})
    with tempfile.TemporaryDirectory(prefix="fdps-item-save-", dir=ROOT / "build/test-artifacts/runs") as scratch, connection as rpc:
        fixture = Path(scratch).resolve(strict=True) / "fixture.sav"
        fixture.write_bytes(crypt(checksum(plain)))
        assert decode_save(fixture) == checksum(plain)
        record_game(driver, emulator, install, cue, reference, output, fixture, inputs, disc=2, cycles=cycles,
                    case=case, capture=capture, rpc=rpc, debugger=bool(raster))


if __name__ == "__main__":
    owned_job_required()
    flags = {"--stats":"field-stat-items", "--targeting":"field-targeting", "--reusable":"field-reusable"}
    flags["--special-aim"] = "field-special-aim"
    flags.update({"--" + name.removeprefix("field-"): name for name in DAMAGE_CASES})
    flags["--quake-rays"] = "field-quake-rays"
    flags["--player-quake"] = "field-player-quake"
    flags["--player-quake11"] = "field-player-quake11"
    flags.update({f"--spell{s}": f"field-spell{s}" for s in PARTY_SPELLS})
    flags["--spell20-popup-clock"] = "field-spell20"
    flags["--spell20-render-clock"] = "field-spell20"
    flags["--spell33-clock"] = "field-spell33"
    raster_modes = {"--spell20-target-raster": "target", "--spell20-popup-raster": "popup"}
    flags.update(dict.fromkeys(raster_modes, "field-spell20"))
    flags["--spell31-ray"] = "field-spell31-ray"
    flags.update({"--" + name.removeprefix("field-"): name for name in STORY_CASES})
    if sys.argv[1] == "--auto-page":
        run(*(Path(value).resolve() for value in sys.argv[3:]), case="field-story-b", pose=Path(sys.argv[2]).resolve(strict=True))
    else:
        run(*(Path(value).resolve() for value in sys.argv[2 if sys.argv[1] in flags else 1:]),
            case=flags.get(sys.argv[1], "field-mp"), popup_clocks=sys.argv[1] in ("--spell20-popup-clock", "--spell20-render-clock"),
            cycles=20000 if sys.argv[1] == "--spell20-render-clock" or sys.argv[1] in raster_modes else 60000,
            raster=raster_modes.get(sys.argv[1]))
