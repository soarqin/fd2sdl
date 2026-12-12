"""在真实游戏窗口核对战场道具的选格、演出、浮字、音源和行动结果。"""
import argparse
from hashlib import sha256
from collections import Counter
from functools import lru_cache
from itertools import groupby
import json
from pathlib import Path
import re
from struct import iter_unpack, unpack_from
import tempfile
import time

from PIL import Image, ImageChops

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.check_le import read_model
from fdps.index_inputs import iter_resources
from fdps_reference_cel import cel_frame, rle_frame
from fdps_record_dialogue_pages import captured_frames, record_key
from fdps_record_field_items import DAMAGE_CASES, QUAKE_RAY_CASES, STORY_CASES, wait_story_transition
from fdps_reference_inventory_window import terrain_sample
from fdps_reference_stage1_window import played_tracks, resumed_battle
from fdps_reference_stage17_window import saf_sample_frames
from fdps_window_support import capture_series, match_recorded_frame, reference_entries
from original_resources import verify


def wait_for_terrain_color(folder, sample, color):
    # 等待下一次进入已知相位，避免在该相位最后一帧才送出按键。
    deadline = time.monotonic() + 4
    previous = None
    with (folder / "frames.jsonl").open("rb") as index:
        while time.monotonic() < deadline:
            pos = index.tell()
            row = index.readline()
            if not row.endswith(b"\n"):
                index.seek(pos)
                time.sleep(.004)
                continue
            current = sample(folder / json.loads(row)["file"])
            if previous is not None and previous != current and current == color:
                return
            previous = current
    raise AssertionError(("Target screen did not reach the recorded terrain color", folder))


def field_art(install, effect):
    archive = install / "MISC.VFS"
    numbers = dict(iter_resources(archive, ".CEL"))["MISC.VFS/NUMBER.CEL"]
    dac = dict(iter_resources(archive, ".PAL"))["MISC.VFS/FDE.PAL"]
    palette = [tuple((v << 2) | (v >> 4) for v in dac[i:i+3]) for i in range(0, 768, 3)]
    heights = read_model((install / "FDPS.EXE").read_bytes())[3][0x1c2b4:0x1c2b4+24] + bytes([15])

    def section(index):
        count, start, size = unpack_from("<HII", saf, 12 + 10 * index)
        offsets = unpack_from(f"<{count}I", saf, start)
        return [saf[left:right] for left, right in zip(offsets, (*offsets[1:], start + size))]

    def ink(frame):
        return [(i % frame.width, i // frame.width, color)
                for i, color in enumerate(frame.getdata()) if color >= 0]

    colors = list(zip(dac[::3], dac[1::3], dac[2::3]))
    @lru_cache(None)
    def nearest(mixed):
        return palette[min(range(256), key=lambda i: sum((a-b)**2 for a,b in zip(colors[i], mixed)))]

    @lru_cache(None)
    def overlay(index, weight):
        if weight is None:
            return frozenset([palette[index]])
        # sub_56A0D 的混色会读原有背景像素。敌人动作随时钟变化，逐像素检查在原调色板上可取得的颜色。
        return frozenset(nearest(tuple(4*(((a//4)*weight + (b//4)*(16-weight))//16)
                                       for a,b in zip(colors[index], background))) for background in colors)

    labels = {i: [(x,y,overlay(color,None)) for x,y,color in ink(cel_frame(numbers,i))]
              for i in (*range(10), *range(13, 23), *range(39, 49), 52, 53, 54)}
    if effect is None:
        return [], labels, heights, []
    saf = dict(iter_resources(archive, ".SAF"))[effect]
    frames, grids, tiles = (section(index) for index in range(3))
    width, height = unpack_from("<HH", saf, 7)
    decoded = [ink(rle_frame(tile, 0, len(tile), width, height)) for tile in tiles]
    effects = []
    for frame in frames:
        assert unpack_from("<H", frame, 8)[0] == 1
        grid, x, y, mode = unpack_from("<HhhB", frame, 10)
        assert mode in (0, 1)
        weight = frame[17] if mode else None
        cols, rows = unpack_from("<HH", grids[grid])
        ids = list(iter_unpack("<h", grids[grid][4:]))
        assert len(ids) == cols * rows
        # sub_26E00 的工作区原点为 (-24,-30)，拷贝到屏幕时再各减 20 像素。
        effects.append([(x-44 + j%cols*width + dx, y-50 + j//cols*height + dy, overlay(color, weight))
                        for j, (tile,) in enumerate(ids) if tile >= 0 for dx, dy, color in decoded[tile]])
    return effects, labels, heights, list(saf_sample_frames(saf))


def motion_frames(paths, state, amount, art, flash, group=None, damage=False, effect_samples=None):
    effects, glyphs, heights, _ = art
    def floating(value):
        base = 0 if damage else 39 if group is not None else 13
        digits = ([None] * (4-len(str(value))) + [base+int(d) for d in str(value)]) if value else [52, 53, 54, 54]
        offsets = (2, 8, 14, 20) if value else (1, 8, 13, 19)
        return [[(4+offsets[i]+dx, 1+heights[step+i]+dy, rgb) for i, digit in enumerate(digits) if digit is not None
                 for dx, dy, rgb in glyphs[digit]] for step in range(22)]

    # sub_2F2F0 只传送工作区中间的 312×192 像素，右侧边缘会裁掉动画图块。
    layers = {"effect": [{} for _ in effects], "popup": [{} for _ in range(22)]}
    tiles = []
    for cell, value in group if group is not None else [(state["cell"], amount)]:
        x, y = (24 * (v-c) for v,c in zip(cell,state["camera"]))
        tiles.append((x+4,y+4,x+28,y+28))
        for phase, sequence in (("effect", effects), ("popup", floating(value))):
            for layer, ink in zip(layers[phase], sequence, strict=True):
                layer.update({(x+dx,y+dy): color for dx,dy,color in ink if 4<=x+dx<316 and 4<=y+dy<196})
    patterns = {phase: [list(layer.items()) for layer in sequence] for phase, sequence in layers.items()}
    found = {"effect": {}, "popup": {}}
    if flash:
        found["flash"] = {}
    frames = []
    for path in paths:
        with Image.open(path) as source:
            assert source.size == (640, 400)
            small = source.convert("RGB").resize((320, 200), Image.Resampling.NEAREST)
        pixels = small.load()
        for phase, sequence in patterns.items():
            matched = [i for i, points in enumerate(sequence) if points and
                       all(pixels[xy] in colors for xy, colors in points)]
            for i in matched:
                found[phase].setdefault(i, path.name)
                if phase == "effect" and effect_samples is not None:
                    rgb = bytes(v for xy, _ in sequence[i] for v in pixels[xy])
                    effect_samples.setdefault(i, {}).setdefault(sha256(rgb).hexdigest(), path.name)
        # 原版 sub_1F910 将目标的不透明像素涂白，保留底层地形。以整格 RGB 对照。
        if flash:
            visible = [small.crop(box) for box in tiles]
            white = sum(count for tile in visible for count,color in tile.getcolors(576) if color==(255,255,255))
            if white >= 80 * len(visible):
                found["flash"].setdefault(sha256(b"".join(tile.tobytes() for tile in visible)).hexdigest(), path.name)
        frames.append(path.name)
    assert len(found["effect"]) >= min(10, len(effects)) and len(set(found["popup"].values())) >= 3, (state["cell"], found)
    order = {name: i for i, name in enumerate(frames)}
    phases = (["effect"] if effects else []) + (["flash"] if flash else []) + ["popup"]
    first = [min(order[f] for f in found[p].values()) for p in phases]
    assert first == sorted(set(first))
    return found


def terrain_views(paths):
    views = {}
    for path in paths:
        with Image.open(path) as image:
            assert image.size == (640, 400)
            # 战区左上方的地图包含固定地形和色带，可识别镜头是否在用药后额外移动了两格。
            rgb = image.convert("RGB").crop((24, 50, 220, 200))
            views.setdefault(sha256(rgb.tobytes()).hexdigest(), path.name)
    return views


def quake_positions(paths, atlas, box):
    positions = []
    for path in paths:
        with Image.open(path) as image:
            assert image.size == (640, 400)
            patch = image.convert("RGB").crop(box).tobytes()
        assert patch in atlas, ("Unknown earthquake camera position", path)
        positions.append(atlas[patch])
    return positions


def compare_quake_pixels(native, native_offsets, sdl, sdl_offsets):
    def battle_frames(paths, offsets):
        moved = [i for i, pos in enumerate(offsets) if pos != (0, 0)]
        for i in range(moved[0], moved[-1] + 1):
            x, y = offsets[i]
            with Image.open(paths[i]) as frame:
                # 地图四周各留足两像素位移和窗口边框，回到同一组世界坐标。
                yield frame.convert("RGB").crop((12-2*x, 12-2*y, 628-2*x, 388-2*y))

    frames = battle_frames(native, native_offsets)
    reference = next(frames)
    stable = Image.new("L", reference.size, 255)
    for frame in frames:
        r, g, b = ImageChops.difference(reference, frame).split()
        changed = ImageChops.lighter(r, ImageChops.lighter(g, b))
        stable = ImageChops.darker(stable, changed.point(lambda v: 0 if v else 255))
    pixels = stable.histogram()[255]
    assert pixels > reference.width * reference.height // 2
    stable_rgb = stable.convert("RGB")
    for frame in battle_frames(sdl, sdl_offsets):
        diff = ImageChops.difference(reference, frame)
        assert not ImageChops.multiply(diff, stable_rgb).getbbox(), "Earthquake world pixels differ"
    return pixels


def quake_advance(seed):
    return (1103515245 * seed + 12345) & 0xffffffff

def quake_draw(seed):
    x = quake_advance(seed)
    y = quake_advance(x)
    return (((x >> 16) & 3) - 2, ((y >> 16) & 3) - 2), y

def original_quake(state, native, box):
    # 固定地形块取自原版复位后的同一镜头。原版 320×200 每个位移对应 WGC 的两个像素。
    with Image.open(native[-1]) as frame:
        base = frame.convert("RGB")
    left, top, right, bottom = box
    atlas = {base.crop((left+2*x, top+2*y, right+2*x, bottom+2*y)).tobytes(): (x,y)
             for x in range(-2, 2) for y in range(-2, 2)}
    assert len(atlas) == 16
    center = (0,0)
    actual = quake_positions(native, atlas, box)
    assert actual[0] == actual[-1] == center
    candidates = []
    seen = [p for p, _ in groupby(actual)]
    seed = state["random_at_aim"]
    for _ in range(4096):
        if seed == state["random_at_result"]:
            break
        cursor = seed
        offsets = []
        for i in range(25):
            pos, cursor = quake_draw(cursor)
            offsets.append(pos)
            cursor = quake_advance(cursor)  # 原版每次绘制间还有一次 25 Hz 时钟回调。
        positions = [p for p, _ in groupby([center, *offsets, center])]
        if "amounts" in state:
            # 伤害录制按 RGB 去重。用接在第 25 帧后的整串伤害值区分相邻时钟相位。
            order = iter(positions)
            matching = all(any(p == want for p in order) for want in seen)
            power = state["power"]
            amounts = []
            for _ in state["amounts"]:
                cursor = quake_advance(cursor)
                amounts.append(9*power//10 + power*((cursor >> 16 & 32767) % 100)//1000)
            matching = matching and amounts == state["amounts"]
        else:
            matching = positions == seen
        if matching:
            candidates.append((seed, offsets))
        seed = quake_advance(seed)
    assert seed == state["random_at_result"] and len(candidates) == 1, ("Original earthquake RNG", candidates)
    return atlas, actual, candidates[0]

def compare_quake(state, controls, press, log, recording, report):
    label = "ITEM12-result"
    native = [recording / f for f in state["frames"]["result"]]
    box = (22, 36, 76, 88)
    atlas, actual, original = original_quake(state, native, box)
    center = (0,0)
    # 只使用最后一次偏移之后的完整战场画面核对复位。
    restored = native[1 + max(i for i, pos in enumerate(actual) if pos != center):]
    reference = {}
    for path in restored:
        with Image.open(path) as image:
            reference[sha256(image.convert("RGB").tobytes()).hexdigest()] = path.relative_to(recording).as_posix()
    cap = report["captures"][label] = {}
    offset = log.stat().st_size
    with capture_series(controls, label, cap, size=(640, 400), interval_ms=8, max_ms=16000, frame_limit=950) as folder:
        press("ENTER", f"FDPS field item retained id=12 center=({state['cell'][0]},{state['cell'][1]})")
        delivery = controls.trace[-1]["delivery"]
        assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
        match_recorded_frame(folder, delivery["down_tick_ms"] + 1100, reference, recording)
    assert cap["summary"]["backend"] == "WGC-HWND-session"
    rows = cap["frames"]
    files = [folder / row["file"] for row in rows]
    captured = quake_positions(files, atlas, box)
    with log.open("rb") as stream:
        stream.seek(offset)
        text = stream.read().decode("utf-8")
    motion = quake_motion(text, rows, native, actual, files, captured, original)
    matches = {}
    for path, row in zip(files, rows):
        if row["arrival_tick_ms"] < delivery["down_tick_ms"] + 1100:
            continue
        with Image.open(path) as image:
            digest = sha256(image.convert("RGB").tobytes()).hexdigest()
        if digest in reference:
            matches[digest] = path.name
    assert matches
    camera = {str(i): path.name for i, path in enumerate(files) if i == 0 or captured[i] != captured[i-1]}
    report["matches"][label] = {"sdl": {"screen": matches, "camera": camera},
                                "native": {d: reference[d] for d in matches}}
    report["earthquake"] = motion
    print(f"ITEM12-result {len(motion['verified_draws'])}/25 WGC draws, EARQU.WAV and restored full frame match", flush=True)

def quake_motion(text, rows, native, actual, files, captured, original):
    center = (0,0)
    assert text.count("FDPS field earthquake source MISC.VFS/EARQU.WAV") == 1
    draws = re.findall(r"FDPS field earthquake frame=(\d+) dx=(-?\d+) dy=(-?\d+) seed=(\d+)", text)
    assert len(draws) == 25
    expected = []
    following = None
    for i, (n, x, y, seed) in enumerate(draws, 1):
        seed = int(seed)
        assert following is None or seed == following, ("Earthquake clock between draws", i, following, seed)
        pos, end = quake_draw(seed)
        following = quake_advance(end)
        assert int(n) == i and pos == (int(x), int(y))
        expected.append(pos)
    # WGC 可能在两次桌面合成之间跳过一次已提交的帧。前后各匹配一次，只登记位置无歧义的步骤。
    groups = [(key, [i for i, _ in rows]) for key, rows in groupby(enumerate([center, *expected, center]),
                                                                  lambda row: row[1])]
    seen = [(key, next(rows)[0]) for key, rows in groupby(enumerate(captured), lambda row: row[1])]
    def align(indices, observations):
        matches = {}
        indices = iter(indices)
        for pos, file_index in observations:
            group = next((i for i in indices if groups[i][0] == pos), None)
            assert group is not None, ("Unexpected SDL earthquake movement", captured, expected)
            matches[file_index] = group
        return matches
    left = align(range(len(groups)), seen)
    right = align(reversed(range(len(groups))), reversed(seen))
    verified = {i: files[file_index].name for file_index, group in left.items() if group == right[file_index]
                for i in groups[group][1] if 1 <= i <= 25}
    if len(verified) < 25:
        assert any(b["wgc_timestamp_100ns"] - a["wgc_timestamp_100ns"] > 500000 for a, b in zip(rows, rows[1:])), (
            "Missing quake steps without a WGC timestamp gap", captured, expected)
    pixels = compare_quake_pixels(native, actual, files, captured)
    if "FDPS field item damage" in text:
        assert int(re.search(r"FDPS field item damage id=\d+ RNG=0x([\da-fA-F]+)", text)[1], 16) == following
    return {"dosbox_seed": original[0], "dosbox_offsets": original[1], "sdl_offsets": expected,
            "stable_pixels_compared": pixels, "source": "MISC.VFS/EARQU.WAV", "verified_draws": verified}


def compare_targeting(name, state, controls, press, move, recording, report, log):
    def terrain(path, inventory=False):
        if name != "ITEM34":
            return terrain_sample(path)
        # 从敌人 (14,17) 取消时镜头回到使用者。取两次绘图中可见的地形色带。
        with Image.open(path) as image:
            return image.convert("RGB").getpixel((24 if inventory else 72, 370))

    def digest(path):
        with Image.open(path) as image:
            assert image.size == (640, 400)
            return sha256(image.convert("RGB").tobytes()).hexdigest()

    def checkpoint(phase, key, response=None, *, color=None, attempt=0):
        label = name + "-" + phase + (f"-{attempt}" if attempt else "")
        reference = {digest(recording / p): p for p in state["frames"][phase]}
        cap = report["captures"][label] = {}
        with capture_series(controls, label, cap, size=(640, 400), interval_ms=12, max_ms=15000, frame_limit=950) as folder:
            if color is not None:
                # 背包会冻结取消瞬间的地图，按原版右侧地形的颜色选择按键时刻。
                wait_for_terrain_color(folder, lambda p: terrain(p, name == "ITEM34" and attempt > 0), color)
            if response:
                press(key, "FDPS field " + response)
            else:
                controls.key(key)
            delivery = controls.trace[-1]["delivery"]
            assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
            if phase == "cancel":
                # 背包底图已经冻结，留取其打开后的整帧，必要时重新选色。
                time.sleep(1)
            else:
                match_recorded_frame(folder, delivery["up_tick_ms"] + 550, reference, recording)
        assert cap["summary"]["backend"] == "WGC-HWND-session"
        matches = {}
        for row in cap["frames"]:
            if row["arrival_tick_ms"] < delivery["up_tick_ms"] + 550:
                continue
            value = digest(folder / row["file"])
            if value in reference:
                matches[value] = row["file"]
        report["matches"][label] = {"sdl": {"screen": matches},
                                    "native": {value: reference[value] for value in matches}}
        print(label, len(matches), "exact 640x400 WGC frames", flush=True)
        return label, bool(matches), terrain(folder / cap["frames"][-1]["file"], phase == "cancel")

    first, aim = state["first_target"], state["cell"]
    checkpoint("select", "ENTER", f"item target ready at ({first[0]},{first[1]})")
    if "reject" in state["frames"]:
        checkpoint("reject", "ENTER")
    move(first, aim, target=True)
    if name == "ITEM12":
        compare_quake(state, controls, press, log, recording, report)
        return
    item = int(name.removeprefix("ITEM"))
    checkpoint("result", "ENTER", f"item retained id={item} center=({aim[0]},{aim[1]})" if state["acted"] else None)
    if not state["acted"]:
        colors = list(dict.fromkeys(terrain(recording / p) for p in state["frames"]["result"]))
        desired = {terrain(recording / p, True) for p in state["frames"]["cancel"]}
        assert len(desired) == 1 and desired <= set(colors)
        target = colors.index(desired.pop())
        trigger = target
        for attempt in range(len(colors)):
            label, matched, observed = checkpoint("cancel", "ESC", f"inventory ready slot={state['slot']}",
                                                  color=colors[trigger], attempt=attempt)
            if matched:
                break
            assert observed in colors
            trigger = (trigger + target - colors.index(observed)) % len(colors)
            press("ENTER", f"FDPS field item target ready at ({first[0]},{first[1]})")
            move(first, aim, target=True)
        else:
            raise AssertionError(("Inventory did not match at its recorded palette phase", label))
        for marker in ("item menu ready", "unit menu ready", "movement withdrawn to", "movement cancelled at"):
            press("ESC", "FDPS field " + marker)


def compare_story(name, state, controls, press, wait_for, log, recording, report, checkpoints):
    cell, fragment = state["cell"], state["fragment"]
    press("ENTER", f"FDPS field item target ready at ({cell[0]},{cell[1]})")
    offset = log.stat().st_size
    cap = report["captures"][name] = {}
    matched = report["matches"][name] = {"sdl": {}, "native": {}}
    with capture_series(controls, name, cap, size=(640, 400), interval_ms=8, max_ms=45000,
                        frame_limit=2500) as folder, (folder / "frames.jsonl").open("rb") as index:
        # sub_205B0 开框后保持当前地形色带。同一块地形在镜头下移一格时向上移动 24 像素。
        y = 132 - (state["camera"][1] - 12) * 24
        def terrain_edge(path):
            with Image.open(path) as image:
                return image.convert("RGB").getpixel((622, 2 * y))
        first_page = next(iter(state["frames"][name + "-page1"].values()))
        wait_for_terrain_color(folder, terrain_edge, terrain_edge(recording / first_page))
        page_offset = log.stat().st_size
        after = record_key(controls, "ENTER", cap)
        wait_for(f"FDPS field item dialogue id={state['item']} fragment={fragment}", offset)
        for label, reference in state["frames"].items():
            field = label.endswith("-field")
            automatic = fragment == 543 and label.endswith("-page2")
            if not field:
                wait_for("FDPS opening dialogue ", page_offset)
            if checkpoints is None or label in checkpoints:
                for row, full, _ in captured_frames(folder, index, after, time.monotonic() + (32 if field else 9)):
                    pixels = full.tobytes()
                    digest = sha256(pixels).hexdigest()
                    if digest in reference:
                        with Image.open(recording / reference[digest]) as native:
                            assert native.size == full.size and native.convert("RGB").tobytes() == pixels
                        matched["sdl"][label] = {digest: row["file"]}
                        matched["native"][label] = reference[digest]
                        print(label, "exact 640x400 WGC frame", flush=True)
                        break
                else:
                    if checkpoints is None or not automatic:
                        raise AssertionError(("No complete original WGC frame for conditional item", label, folder))
                    report["missing"].append(label)
            if not field and not automatic:
                if fragment == 543:
                    # 末页自动收框，沿用原版翻页前的队员姿态，避免根据翻页后的画面倒推输入。
                    target_pose = state.get("auto_page_input", next(iter(state["frames"][name + "-page2"].values())))
                    region = (0, 0, 640, 236)
                    with Image.open(recording / target_pose) as target:
                        background = target.convert("RGB").crop(region).tobytes()
                    with controls.pulse_session():
                        index.seek(0, 2)
                        wait_story_transition(folder, index, after, region, background)
                        page_offset = log.stat().st_size
                        controls.key("ENTER", fast=True, pulse_ms=30)
                    delivery = controls.trace[-1]["delivery"]
                    assert delivery["ok"] and delivery["key_down_sent"] and delivery["key_up_sent"]
                    assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                    after = delivery["down_tick_ms"]
                else:
                    page_offset = log.stat().st_size
                    after = record_key(controls, "ENTER", cap)
        wait_for("FDPS field story item committed", offset)
    assert cap["summary"]["backend"] == "WGC-HWND-session"


def run(app, driver, artifacts, install, cd1, cd2, recording, quake_coverage, checkpoints=None):
    assert artifacts.resolve().is_relative_to((ROOT / "build/test-artifacts/runs").resolve(strict=True))
    assert all(not artifacts.is_relative_to(root) for root in (recording, install, cd1, cd2))
    fixture = recording / "fixture.sav"
    original = json.loads((recording / "report.json").read_bytes())
    story = original["case"] in STORY_CASES
    quake_rays = original["case"] == "field-quake-rays"
    damage = quake_rays or original["case"] in DAMAGE_CASES
    assert original["passed"] and (damage or story or original["case"] in ("field-mp", "field-stat-items", "field-targeting", "field-special-aim", "field-reusable"))
    assert original["fixture"]["sha256"] == fact(fixture)["sha256"]
    boosts = original["case"] == "field-stat-items"
    targeting = original["case"] in ("field-targeting", "field-special-aim")
    reusable = original["case"] == "field-reusable"
    states = original["states"]
    names = [f"ITEM{i}" for i in (214, 215, 216, 217, 218, 221)] if boosts else ["MP183", "MP184", "MP185"]
    if targeting:
        names = [f"ITEM{i}" for i in (67, 204, 208, 213, 14)]
    if original["case"] == "field-special-aim":
        names = ["ITEM34", "ITEM12"]
    if reusable:
        names = [f"ITEM{i}" for i in (28, 36, 40, 51, 52, 74, 168)]
    if damage:
        names = [f"ITEM{i}" for i, *_ in (QUAKE_RAY_CASES if quake_rays else DAMAGE_CASES[original["case"]])]
    if story:
        names = [f"item{item}-{fragment}" for item, _, _, fragment, _ in STORY_CASES[original["case"]]]
    assert list(states) == names
    if checkpoints is not None:
        assert original["case"] == "field-story-b" and checkpoints <= {label for state in states.values() for label in state["frames"]}
    paths = [recording / n for n in ("fixture.sav", "report.json", "dosbox.conf", "dosbox.log")]
    for name, state in states.items():
        paths.append(recording / (name+"-ACTORS.BIN"))
        if story:
            paths.extend(recording / p for group in state["frames"].values() for p in group.values())
        elif targeting:
            paths.extend(recording / p for group in state["frames"].values() for p in group)
        else:
            paths.extend(recording / p for p in state["frames"].values())
    assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in original["captures"].values())
    inputs = reference_entries(recording, paths)
    if original["case"] == "field-story-b":
        # 最后一页只在自动收框前出现一次。补采使用同一存档，不同步态各保留真实的整帧。
        name = "item173-543"
        label = name + "-page2"
        primary_sources = {(Path(r["path"]).name, r["sha256"]) for r in original["sources"]}
        for receipt in sorted(recording.glob("auto-page-*/report.json")):
            extra = json.loads(receipt.read_bytes())
            assert extra["passed"] and extra["case"] == original["case"]
            assert extra["fixture"]["sha256"] == original["fixture"]["sha256"]
            assert primary_sources <= {(Path(r["path"]).name, r["sha256"]) for r in extra["sources"]}
            assert extra["auto_page_input"] in states[name]["frames"][name + "-page1"].values()
            assert extra["captures"][name]["summary"]["backend"] == "WGC-HWND-session"
            result = receipt.parent / (name + "-ACTORS.BIN")
            assert result.read_bytes() == (recording / result.name).read_bytes()
            frames = extra["states"][name]["frames"][label]
            inputs.extend(reference_entries(receipt.parent, [receipt, result, *(receipt.parent / p for p in frames.values())]))
            states[name]["frames"][label].update({digest: (receipt.parent / p).relative_to(recording).as_posix()
                                                  for digest, p in frames.items()})
            if receipt.parent.name == "auto-page-frame00009":
                states[name]["auto_page_input"] = extra["auto_page_input"]
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs += [(install / n, r) for n, r in identity["installation"].items() if n.upper() != "FDE.SAV"]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1, cd2), 1)]
    verify(inputs)
    effect = "MISC.VFS/CURE.SAF" if boosts else "MISC.VFS/CUREMP.SAF"
    if reusable:
        effect = "MISC.VFS/POSION.SAF"
    art = None if targeting or story or damage else field_art(install, effect)
    damage_art = {}
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="items-", dir=artifacts)).resolve(strict=True)
    report = {"passed": False, "matches": {}, "keys": [], "processes": [], "captures": {}, "app": fact(app), "driver": fact(driver)}
    if checkpoints is not None:
        report.update(requested_checkpoints=sorted(checkpoints), missing=[], checkpoint_matches={}, focused_passed=False)
    differences = {}
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report) as (controls, press, wait_for, log, save):
            def move(start, end, target=False):
                pos = list(start)
                for axis in (0, 1):
                    while pos[axis] != end[axis]:
                        delta = 1 if pos[axis] < end[axis] else -1
                        pos[axis] += delta
                        label = "target cursor" if target else "cursor"
                        key = ("RIGHT" if delta > 0 else "LEFT") if axis == 0 else ("DOWN" if delta > 0 else "UP")
                        press(key, f"FDPS field {label} ({pos[0]},{pos[1]})")
            units = decode_save(fixture)[0x12a3:0x12a3+52*80]
            cursor = [10, 18]
            for name, state in states.items():
                item = state["item"] if story else int(name.removeprefix("MP" if name.startswith("MP") else "ITEM"))
                caster = state["caster"] * 80
                move(cursor, units[caster:caster+2])
                for key, marker in (("ENTER", "movement ready at"), ("ENTER", "unit menu ready"), ("RIGHT", "menu choice=2"),
                                    ("ENTER", "item menu ready"), ("ENTER", "inventory ready slot=0")):
                    press(key, "FDPS field " + marker)
                for slot in range(1, state["slot"] + 1):
                    press("DOWN", f"FDPS field inventory selected slot={slot} id={units[caster+11+slot*2]}")
                if story:
                    compare_story(name, state, controls, press, wait_for, log, recording, report, checkpoints)
                    cursor = state["cell"]
                    continue
                if targeting:
                    compare_targeting(name, state, controls, press, move, recording, report, log)
                    cursor = state["cursor_after"]
                    continue
                first = state.get("first_target", (12, 18))
                target = state["targets"][0] if reusable or damage else state["target"]
                if damage:
                    saf = {1:0, 2:5, 3:8, 7:0, 8:5, 9:8}.get(state["effect"])
                    effect = None if saf is None else f"MISC.VFS/EMG{saf:02}.SAF"
                    if effect not in damage_art:
                        damage_art[effect] = field_art(install, effect)
                    art = damage_art[effect]
                press("ENTER", f"FDPS field item target ready at ({first[0]},{first[1]})")
                move(first, state["cell"], target=True)
                offset = log.stat().st_size
                cap = report["captures"][name] = {}
                if reusable:
                    # sub_26E00 到 sub_1F340 期间地形色带冻结。跟踪地图左下方一块不在七次选区内的地形。
                    left = 76 - 48 * (state["camera"][0] - 3)
                    top = 370 - 48 * (state["camera"][1] - 12)
                    def terrain(path):
                        with Image.open(path) as im:
                            return im.convert("RGB").crop((left, top, left + 14, top + 12)).tobytes()
                    samples = [terrain(recording/p) for p in list(state["frames"].values())[4:24]]
                    desired = Counter(samples).most_common(1)[0][0]
                with capture_series(controls, name, cap, size=(640, 400), interval_ms=8, frame_limit=950, max_ms=15000) as folder:
                    response = f"FDPS field item effect {effect} id={item} target={target}"
                    if damage and effect is None:
                        response = f"FDPS field item {'earthquake' if state['effect'] == 4 else 'direct'} id={item} target={target}"
                    if reusable:
                        with controls.pulse_session():
                            wait_for_terrain_color(folder, terrain, desired)
                            controls.key("ENTER", fast=True, pulse_ms=12)
                        wait_for(response, offset)
                    else:
                        press("ENTER", response)
                    delivery = controls.trace[-1]["delivery"]
                    assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                    wait_for(f"FDPS field item committed id={item}", offset)
                    time.sleep(1.2)
                assert cap["summary"]["backend"] == "WGC-HWND-session"
                segment = log.read_bytes()[offset:].decode("utf-8")
                native_group = candidate_group = None
                if reusable or damage:
                    label = "item damage" if damage else "reusable HP"
                    rng = int(re.search(label + r" id=\d+ RNG=0x([\da-fA-F]+)", segment)[1], 16)
                    results = [(int(t),int(a)) for t,a in re.findall(label + r" target=(\d+) amount=(\d+)",segment)]
                    assert [t for t,_ in results] == state["targets"]
                    native_group, candidate_group = [], []
                    for (slot, value), original_value in zip(results, state["amounts"], strict=True):
                        rng = (rng * 1103515245 + 12345) & 0xffffffff
                        power = state["power"]
                        assert value == 9*power//10 + power*((rng>>16 & 32767)%100)//1000
                        cell = units[80*slot:80*slot+2]
                        if quake_rays:
                            left, top = state["camera"]
                            visible = left <= cell[0] < left + 13 and top-1 <= cell[1] <= top+8
                            assert visible == (slot in state["popup_targets"])
                            if not visible:
                                continue
                        native_group.append((cell,original_value))
                        candidate_group.append((cell,value))
                    amount = [v for _,v in results]
                elif boosts:
                    amount = state["amount"]
                    assert f"FDPS field stat increased id={item} amount={amount}" in segment
                else:
                    recovery = re.search(r"MP recovery amount=(\d+) RNG=0x([\da-fA-F]+) missed=(\d+)", segment)
                    assert recovery
                    amount, rng, missed = int(recovery[1]), int(recovery[2], 16), int(recovery[3])
                    roll = (((rng * 1103515245 + 12345) >> 16) & 32767) % 100
                    power = state["power"]
                    assert missed == (not state["amount"]) and amount == (0 if missed else 9*power//10 + power*roll//1000)
                after = (recording / (name + "-ACTORS.BIN")).read_bytes()
                mp = unpack_from("<H", after, target * 80 + 68)[0]
                if not damage:
                    assert re.search(fr"item committed id={item} slot={state['slot']} target={target} .* mp={mp}\b", segment)
                sounds = [(effect, str(i)) for i, _ in art[3]]
                if damage and any(not units[80*t+5]&1 and after[80*t+5]&1 for t in state["targets"]):
                    boom = "MISC.VFS/BASEANI.VFS/EXPLO.SAF"
                    clip = dict(iter_resources(install / "MISC.VFS", ".SAF"))[boom]
                    sounds.extend((boom,str(i)) for i,_ in saf_sample_frames(clip))
                    assert "FDPS field units removed:" in segment
                assert re.findall(r"FDPS field SFX (\S+) frame=(\d+)", segment) == sounds
                flash = not (boosts or damage)
                native_samples, candidate_samples = ({}, {}) if damage else (None, None)
                native_files = [recording / p for p in state["frames"].values()]
                rows = [f for f in cap["frames"] if f["arrival_tick_ms"] >= delivery["down_tick_ms"]]
                files = [folder / f["file"] for f in rows]
                native = motion_frames(native_files, state, state.get("amount"), art, flash, native_group, damage, native_samples)
                candidate = motion_frames(files, state, amount, art, flash, candidate_group, damage, candidate_samples)
                common = {phase: sorted(set(native[phase]) & set(candidate[phase])) for phase in native}
                if damage and state["effect"] == 4:
                    box = (376, 16, 400, 40)
                    atlas, actual, original_motion = original_quake(state, native_files, box)
                    captured = quake_positions(files, atlas, box)
                    motion = quake_motion(segment, rows, native_files, actual, files, captured, original_motion)
                    report.setdefault("damage_quakes", {})[name] = motion
                    candidate["quake"] = motion["verified_draws"]
                    assert captured[-1] == (0,0)
                    last_shake = max(i for i, pos in enumerate(captured) if pos != (0,0))
                    assert set(candidate["popup"].values()).isdisjoint(f.name for f in files[:last_shake+1])
                elif damage:
                    assert "FDPS field earthquake" not in segment
                if damage and effect:
                    # 混色帧还须取得实测 RGB 相同的样本，散列覆盖该帧所有可见目标的整个特效图案。
                    native["effect_rgb"], candidate["effect_rgb"] = {}, {}
                    for i in common["effect"]:
                        same = native_samples[i].keys() & candidate_samples[i].keys()
                        if same:
                            digest = min(same)
                            native["effect_rgb"][i] = native_samples[i][digest]
                            candidate["effect_rgb"][i] = candidate_samples[i][digest]
                    if not candidate["effect_rgb"]:
                        differences.setdefault(name, {})["effect_rgb"] = "no exact effect over the recorded terrain and actors"
                missing = sorted(native["effect"].keys() - candidate["effect"].keys())
                if missing:
                    differences.setdefault(name, {})["missing_effect_frames"] = missing
                if len(common["popup"]) < 5 or (flash and not common["flash"]):
                    differences.setdefault(name, {})["flash_or_popup"] = common
                native_terrain = terrain_views([recording / p for p in list(state["frames"].values())[-20:]])
                candidate_terrain = terrain_views([folder / f["file"] for f in cap["frames"][-20:]])
                match = next((digest for digest in candidate_terrain if digest in native_terrain), None)
                if match:
                    native["terrain"] = {match: native_terrain[match]}
                    candidate["terrain"] = {match: candidate_terrain[match]}
                else:
                    differences.setdefault(name, {})["return_camera"] = True
                report["matches"][name] = {"native": native, "sdl": candidate, "common": common, "amount": amount}
                print(name, "matched", len(common["effect"]), "effect frames,", len(common["popup"]), "popup steps", flush=True)
                cursor = state["cursor_after"]
                if damage:
                    units = after
            move(cursor, (10, 18))
            press("ENTER", "FDPS field system menu ready")
            press("ENTER", "FDPS field save menu ready choice=0 disabled=2")
            assert save.read_bytes() == fixture.read_bytes()
            tracks = played_tracks(log.read_text(encoding="utf-8"), cd1, cd2, 2)
            native_log = (recording / "dosbox.log").read_text(errors="replace")
            recorded = [int(t) for t in re.findall(r"CDROM: Playing track # (\d+)", native_log)]
            # 原版在曲终重发播放命令，SDL 在同一个音频流内循环。取证时长决定原版重播次数。
            report["music_tracks"] = {"dosbox": recorded, "sdl": tracks}
            assert tracks == [2, 5] and recorded[:2] == tracks and all(t == 5 for t in recorded[2:])
        verify(inputs)
        report["visual_differences"] = differences
        assert not differences, (differences, work)
        if targeting:
            missing = [name for name, data in report["matches"].items() if "-cancel" not in name and not data["native"]]
            assert not missing, ("Missing original targeting frames", missing, work)
        for name, matched in report["matches"].items():
            folder = (work / (name + "-series")).resolve(strict=True)
            assert folder.parent == work
            if story and checkpoints is not None and set(report["missing"]) & states[name]["frames"].keys():
                # 保留未命中对白所在的录像，便于离线核对翻页和自动收框的时序。
                continue
            keep = {f for phase in matched["sdl"].values() for f in phase.values()}
            for path in folder.glob("frame*.png"):
                if path.name not in keep and path.resolve(strict=True).parent == folder:
                    path.unlink()
        if "earthquake" in report:
            for draw, filename in report["earthquake"]["verified_draws"].items():
                quake_coverage.setdefault(draw, (work / "ITEM12-result-series" / filename).relative_to(artifacts).as_posix())
            report["earthquake"]["verified_across_runs"] = quake_coverage.copy()
            if len(quake_coverage) < 25:
                print(f"{len(quake_coverage)}/25 earthquake steps captured; replaying the same save", flush=True)
                return False
            print("25/25 earthquake steps verified in original and SDL window captures", flush=True)
        for name, motion in report.get("damage_quakes", {}).items():
            coverage = quake_coverage.setdefault(name, {})
            for draw, filename in motion["verified_draws"].items():
                coverage.setdefault(draw, (work / (name + "-series") / filename).relative_to(artifacts).as_posix())
            motion["verified_across_runs"] = coverage.copy()
            print(f"{name} {len(coverage)}/25 WGC draws, {motion['stable_pixels_compared']} stable pixels", flush=True)
        if any(len(quake_coverage[name]) < 25 for name in report.get("damage_quakes", {})):
            return False
        if checkpoints is not None:
            matches = report["checkpoint_matches"]
            for name, row in report["matches"].items():
                for point, frames in row["sdl"].items():
                    digest, = frames
                    matches[point] = dict(series=name + "-series", candidate=frames[digest],
                                          original=row["native"][point], rgb_sha256=digest)
            assert matches.keys() | set(report["missing"]) == checkpoints
            report["focused_passed"] = not report["missing"]
            assert report["focused_passed"], report["missing"]
            return True
        report["passed"] = True
        print(f"{len(states)} original field items: Windows capture and CD sources match; saving disabled after action")
        return True
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths", nargs=7, type=Path)
    parser.add_argument("--story-checkpoint", action="append")
    options = parser.parse_args()
    args = [path.resolve() for path in options.paths]
    checkpoints = set(options.story_checkpoint) if options.story_checkpoint else None
    coverage = {}
    for attempt in range(3):
        if run(*args, coverage, checkpoints):
            break
    else:
        groups = coverage if "ITEM198" in coverage else {"ITEM12": coverage}
        raise AssertionError(("Missing earthquake WGC frames after replay",
                              {name: sorted(set(range(1,26)) - draws.keys()) for name, draws in groups.items()}))
