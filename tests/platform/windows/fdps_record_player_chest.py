"""Record cancellation, saving and reloading the third-battle chest in DOSBox-X."""

import argparse
from pathlib import Path
import shutil
import time

from PIL import Image

import launcher_windows_test  # 项目测试工具的导入路径。
from fd2_dosbox_snapshot import OwnedRPC
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_dosbox_recording import FieldSnapshotUnavailable, read_field_snapshot, record_game, save_from_field
from fdps_record_dialogue_pages import text_mask
from fdps_record_stage1_victory import first_turn_hud
from fdps_window_support import reference_entries
from fdps.index_inputs import iter_resources
from run_original_comparison import driver_call


ACTORS = 0x12a3
CHEST_ACTOR = 2
MOVER_START = (7, 10)
LEADER_START = (25, 16)
LEADER_WAIT = (24, 19)
END_TURN_CELL = (25, 19)
CHEST_CELL = (7, 15)
SAVE_CELL = (8, 15)
CHOICE = (462, 208, 556, 250)
REPLY = (274, 260, 492, 295)
ANSWERS = {"yes": ("LEFT", "ENTER"), "no": ("RIGHT", "ENTER"), "escape": ("LEFT", "ESC")}


def cursor_steps(current, destination):
    x, y = current
    to_x, to_y = destination
    while x != to_x:
        dx = 1 if x < to_x else -1
        x += dx
        yield ("RIGHT" if dx > 0 else "LEFT"), (x, y)
    while y != to_y:
        dy = 1 if y < to_y else -1
        y += dy
        yield ("DOWN" if dy > 0 else "UP"), (x, y)


def occupied_items(actors):
    bag = actors[80 * CHEST_ACTOR + 10:80 * CHEST_ACTOR + 26]
    return [(flags, item) for flags, item in zip(bag[::2], bag[1::2], strict=True) if not flags & 0x80]


def check_chest(before, actors, map_state, *, awarded, acted):
    actor = actors[80 * CHEST_ACTOR:80 * (CHEST_ACTOR + 1)]
    assert tuple(actor[:2]) == CHEST_CELL and actor[7] == 4 and not actor[5] & 1, actor.hex()
    assert bool(actor[5] & 0x80) == acted, actor.hex()
    expected = occupied_items(before[ACTORS:ACTORS + 400])
    if awarded:
        expected.append((0, 198))
    assert occupied_items(actors) == expected, occupied_items(actors)
    # 敌军回合也会写剧本状态。索引 4 独立对应队员所处的普通宝箱。
    assert len(map_state) == 32 and map_state[4] == int(awarded), map_state
    return {"items": [list(entry) for entry in expected], "chest": map_state[4], "acted": acted}


def check_saved(fixture, save, answer):
    before, after = (decode_save(path) for path in (fixture, save))
    assert after[0x30c3:0x30c6] == bytes((2, 10, 2)), after[0x30c3:0x30c6]
    assert after[0x30a3 + 16] == 1
    assert tuple(after[0x30c8:0x30ca]) == SAVE_CELL, after[0x30c8:0x30ca]
    assert before[0x312b:0x4fa3] == after[0x312b:0x4fa3]
    return check_chest(before, after[ACTORS:ACTORS + 400], after[0x30a3:0x30c3], awarded=answer == "yes", acted=False)


def read_crop(path, box):
    with Image.open(path) as frame:
        assert frame.size == (640, 400), (path, frame.size)
        return frame.convert("RGB").crop(box).tobytes()


def run(driver, emulator, install, cue, root, answer):
    opening = root / "empty-new-game"
    title_path = root / "stage-two-event/title-wgc.png"
    fixture = root / "stage1-handoff/stage2.SAV"
    before = decode_save(fixture)
    assert before[0x30c3:0x30c6] == bytes((1, 5, 2))
    assert tuple(before[ACTORS + 160:ACTORS + 162]) == MOVER_START
    yes = root / "stage2-player-chest-yes"
    no = root / "stage2-player-chest-refuse"
    selected = (yes / "yes-selected.png") if answer != "no" else (no / "selected.png")
    reward = yes / "result.png"
    reply = reward if answer == "yes" else (no / "result.png")
    prompt = yes / "wait-result.png"
    selected_pixels = read_crop(selected, CHOICE)
    reply_pixels = read_crop(reply, REPLY)
    prompt_pixels = read_crop(prompt, REPLY)
    arrival = root / "turn-event-0/turn3/arrival"
    ambush = [arrival / f"cell-fragment-18-page-{page}-1-wgc.png" for page in range(1, 4)]
    dac = dict(iter_resources(install / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    ink = tuple((color << 2) | (color >> 4) for color in dac[3 * 208:3 * 209])
    masks = []
    for path in ambush:
        with Image.open(path) as frame:
            assert frame.size == (320, 200)
            masks.append(text_mask(frame.convert("RGB"), ink))
    assert len(set(masks)) == 3 and all(any(mask) for mask in masks)
    suffix = "refuse" if answer == "no" else answer
    case = f"stage2-player-chest-save-{suffix}"
    output = root / case
    inputs = reference_entries(opening, [opening / "recording.json"])
    inputs += reference_entries(title_path.parent, [title_path])
    inputs += reference_entries(fixture.parent, [fixture])
    inputs += reference_entries(arrival, ambush)
    for path in dict.fromkeys((selected, reply, prompt, reward)):
        inputs += reference_entries(path.parent, [path])

    def capture(controls, save, evidence, report):
        states = {}
        pages = report["ambush_pages"] = []
        retreat = report["retreat_checkpoints"] = {}

        def shot(name, match=lambda frame: True):
            bmp = controls.artifacts / "chest-current.bmp"
            path = evidence / f"{name}.png"
            deadline = time.monotonic() + 8
            try:
                while time.monotonic() < deadline:
                    driver_call(controls.driver, "capture", controls.process, bmp)
                    with Image.open(bmp) as captured:
                        assert captured.size == (640, 400), captured.size
                        frame = captured.convert("RGB")
                    if match(frame):
                        frame.save(path)
                        states[name] = path.name
                        print(name, flush=True)
                        return frame
                    time.sleep(.1)
                frame.save(path)
                raise AssertionError((name, path))
            finally:
                if bmp.is_file():
                    bmp.unlink()

        def keys(*names):
            for key in names:
                controls.key(key)
                time.sleep(.45)

        def snapshot(name, count=5):
            return read_field_snapshot(rpc, install, controls.artifacts, name, 2, count, item_result=True)

        def observe_retreat(name):
            frame = shot(name).resize((320, 200), Image.Resampling.NEAREST)
            try:
                units, state = snapshot(name)
            except FieldSnapshotUnavailable:
                units, state = snapshot(name + "-reinforced", 10)
            mask = text_mask(frame, ink)
            page = masks.index(mask) + 1 if mask in masks else None
            retreat[name] = {key: state[key] for key in ("turn", "result", "camera", "cursor")}
            retreat[name].update(actors=len(units) // 80, leader=list(units[:6]), trigger=state["map_state"][16],
                                 ambush_page=page, field_hud=first_turn_hud(frame))
            return units

        def acknowledge_ambush(frame):
            page = len(pages)
            if page >= len(masks) or text_mask(frame, ink) != masks[page]:
                return False
            name = f"ambush-page-{page + 1}"
            shot(name, lambda full: text_mask(full.resize((320, 200), Image.Resampling.NEAREST), ink) == masks[page])
            pages.append({"page": page + 1, "reference": ambush[page].name})
            keys("ENTER")
            return True

        def await_field(turn, cell=None):
            deadline = time.monotonic() + 55
            index = 0
            last_state = None
            while time.monotonic() < deadline:
                frame = controls.frame()
                page = len(pages)
                if acknowledge_ambush(frame):
                    continue
                if first_turn_hud(frame) and page in (0, len(masks)):
                    index += 1
                    try:
                        count = 10 if page else 5
                        units, state = snapshot(f"ready{turn}-{index}", count)
                        last_state = {key: state[key] for key in ("turn", "result", "cursor", "camera")}
                        if state["turn"] == turn and state["result"] == 0 and (cell is None or state["cursor"] == list(cell)):
                            return units, state
                    except FieldSnapshotUnavailable:
                        # 剧本仍在切换场上单位表。保留失败快照，继续等可操作战场。
                        pass
                time.sleep(.12)
            raise AssertionError(("Original did not return to the third battle", turn, cell, last_state, pages, controls.artifacts))

        with Image.open(title_path) as frame:
            title = frame.convert("RGB")
        controls.wait(title, startup=True, timeout=45)
        keys("DOWN", "DOWN", "ENTER")
        shot("battlefield", lambda frame: first_turn_hud(frame.resize((320, 200), Image.Resampling.NEAREST)))
        keys("Z", "Z", "Z")
        units, state = snapshot("first-mover")
        mover = units[80 * CHEST_ACTOR:80 * (CHEST_ACTOR + 1)]
        assert tuple(mover[:2]) == MOVER_START and mover[7] == 4 and not mover[5] & 0x81, mover.hex()
        assert tuple(state["cursor"]) == MOVER_START, state["cursor"]
        keys("ENTER", *("DOWN",) * 5, "ENTER")
        time.sleep(2)
        keys("DOWN", "ENTER")
        shot("wait-result", lambda frame: frame.crop(REPLY).tobytes() == prompt_pixels)
        direction, response = ANSWERS[answer]
        keys(direction)
        shot("selected", lambda frame: frame.crop(CHOICE).tobytes() == selected_pixels)
        keys(response)
        shot("result", lambda frame: frame.crop(REPLY).tobytes() == reply_pixels)
        keys("ENTER")
        units, state = await_field(1, CHEST_CELL)
        report["answer"] = answer
        report["first_choice"] = check_chest(before, units, state["map_state"], awarded=answer == "yes", acted=True)
        keys("RIGHT")
        _, state = snapshot("first-choice", len(units) // 80)
        assert state["cursor"] == list(SAVE_CELL)
        assert save.read_bytes() == fixture.read_bytes()
        # 完成已核对的开箱后让主角向南撤退。只在确认三页伏兵对白时逐页应答。
        keys(*(key for key, _ in cursor_steps(SAVE_CELL, LEADER_START)), "ENTER",
             *(key for key, _ in cursor_steps(LEADER_START, LEADER_WAIT)), "ENTER")
        time.sleep(1.5)
        units = observe_retreat("retreat-before-wait")
        if acknowledge_ambush(controls.frame()):
            units, _ = await_field(1)
        if not units[5] & 0x80:
            keys("DOWN", "ENTER")
            time.sleep(1.5)
            observe_retreat("retreat-after-wait")
        units, state = await_field(1)
        assert tuple(units[:2]) == LEADER_WAIT and units[5] & 0x80, units[:80].hex()
        report["post_retreat"] = {"cursor": state["cursor"], "camera": state["camera"], "turn": state["turn"],
                                  "actors": len(units) // 80, "leader": list(units[:6])}
        assert not any(tuple(unit[:2]) == END_TURN_CELL and not unit[5] & 1
                       for unit in (units[i:i+80] for i in range(0, len(units), 80)))
        keys(*(key for key, _ in cursor_steps(state["cursor"], END_TURN_CELL)))
        _, end = snapshot("before-end-turn", len(units) // 80)
        assert end["cursor"] == list(END_TURN_CELL), end["cursor"]
        keys("ENTER", "DOWN", "ENTER", "ENTER")
        units, state = await_field(2)
        assert len(pages) == 3 and len(units) == 800 and state["map_state"][16] == 1
        check_chest(before, units, state["map_state"], awarded=answer == "yes", acted=False)
        # 结束回合可能将镜头留在最后一名行动的单位；按实读的光标位置移至保存格。
        keys(*(key for key, _ in cursor_steps(state["cursor"], SAVE_CELL)))
        pending, state = snapshot("before-save", 10)
        assert state["cursor"] == list(SAVE_CELL)
        assert not any(tuple(row[:2]) == SAVE_CELL and not row[5] & 1
                       for row in (pending[i:i+80] for i in range(0, len(pending), 80)))
        save_from_field(controls, save, fixture)
        report["chest_save"] = check_saved(fixture, save, answer)
        saved = decode_save(save)
        shutil.copyfile(save, evidence / "round2.SAV")
        shot("saved-field", lambda frame: first_turn_hud(frame.resize((320, 200), Image.Resampling.NEAREST)))
        keys("RIGHT")
        _, state = snapshot("moved-before-load", 10)
        assert state["cursor"] == [9, 15]
        keys("ENTER", "ENTER", "RIGHT", "ENTER", "ENTER")
        time.sleep(3)
        units, state = snapshot("reloaded", 10)
        assert state["turn"] == 2 and state["cursor"] == list(SAVE_CELL), state
        assert units == saved[ACTORS:ACTORS + 800] and state["map_state"] == list(saved[0x30a3:0x30c3])
        shot("reloaded-field", lambda frame: first_turn_hud(frame.resize((320, 200), Image.Resampling.NEAREST)))
        keys("LEFT", "ENTER", "ENTER", "DOWN", "ENTER")
        if answer != "yes":
            shot("reopened", lambda frame: frame.crop(REPLY).tobytes() == prompt_pixels)
            keys("LEFT", "ENTER")
            awarded = read_crop(reward, REPLY)
            shot("reopen-result", lambda frame: frame.crop(REPLY).tobytes() == awarded)
            keys("ENTER")
        else:
            shot("already-open", lambda frame: first_turn_hud(frame.resize((320, 200), Image.Resampling.NEAREST)))
        units, state = snapshot("last-choice", 10)
        report["last_choice"] = check_chest(before, units, state["map_state"], awarded=True, acted=True)
        report["rpc"] = rpc.record
        return states

    with OwnedRPC({}) as rpc:
        record_game(driver, emulator, install, cue, opening, output, fixture, inputs, disc=1, cycles=20000,
                    case=case, capture=capture, receipt="recording.json", saved_evidence="round2.SAV", rpc=rpc)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("driver", "emulator", "install", "cue", "root"):
        parser.add_argument(name, type=lambda path: Path(path).resolve(strict=True))
    parser.add_argument("answer", choices=ANSWERS)
    args = parser.parse_args()
    owned_job_required()
    run(**vars(args))
