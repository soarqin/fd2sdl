"""Capture original ICON00.DAT or WIN00.DAT dialogue frames at verified page changes."""
from hashlib import sha256
import json
from pathlib import Path
import shutil
from struct import unpack_from
import sys
import time

from PIL import Image, ImageChops

from fdps_dosbox_recording import record_game
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps_reference_cel import cel_frame
from fdps_window_support import capture_series, reference_entries


def fragment_pages(table, number):
    at = unpack_from("<H", table, 2 * number)[0]
    page = []
    while at + 2 <= len(table):
        word = unpack_from("<H", table, at)[0]
        at += 2
        if word in (0xffef, 0xffee, 0xfffd, 0xffff):
            if page:
                yield page
                page = []
            if word == 0xffff:
                return
            if word in (0xffef, 0xffee):
                at += 2
        else:
            page.append(word)
    raise ValueError(f"Unterminated FDPS text fragment {number}")


def glyph_masks(table, font, fragment, *, item_name=None):
    # sub_1FF60 @0x1ff60：16 像素字形，行距 18；右下角是等待箭头。
    for words in fragment_pages(table, fragment):
        if item_name is not None:
            words = [glyph for word in words for glyph in (item_name if word == 0xfffc else (word,))]
        mask = Image.new("1", (147, 52))
        x = y = 0
        for word in words:
            if word == 0xfffe:
                x, y = 0, y + 18
                continue
            glyph = Image.frombytes("1", (16, 16), font[32 * word:32 * (word + 1)])
            mask.paste(glyph, (x, y))
            x += 16
        mask.paste(0, (139, 34, mask.width, mask.height))
        yield mask.convert("L").tobytes()


def script_commands(script):
    # sub_21650 @0x21650。移动、朝向、闪烁和震屏指令在固定头之后另有计数项。
    headers = (0, 4, 3, 2, 3, 3, 2, 2, 2, 2, 5, 2, 2, 3, 2, 2, 3, 2, 4, 3, 5, 4)
    elements = {1: 2, 2: 2, 9: 1, 16: 2}
    at = 0
    while script[at]:
        op = script[at]
        size = headers[op] if op < len(headers) else {0x61: 1, 0x62: 3, 0x63: 1}[op]
        end = at + size + elements.get(op, 0) * script[at + size - 1]
        assert end <= len(script)
        yield script[at:end]
        at = end


def script_masks(install, script_name, stage):
    field = install / "FIELD.VFS"
    tables = dict(iter_resources(field, ".TXT"))
    font = dict(iter_resources(field, ".FON"))["FIELD.VFS/FDETXT.FON"]
    script = dict(iter_resources(install / "ICONANI.VFS", ".DAT"))[f"ICONANI.VFS/{script_name}"]
    pages = []
    for command in script_commands(script):
        if command[0] == 0x11:
            stage = command[1]
        if command[0] == 3:
            table = tables[f"FIELD.VFS/FDETXT{stage + 1:02d}.TXT"]
            pages.extend(glyph_masks(table, font, command[1]))
    assert pages and all(any(page) for page in pages)
    return pages


def text_mask(frame, ink):
    # Only the original glyph ink identifies the dialogue page. Keep the animated arrow outside the mask.
    text = frame.crop((138, 131, 285, 183))
    channels = [band.point([255 if i == component else 0 for i in range(256)])
                for band, component in zip(text.split(), ink, strict=True)]
    mask = ImageChops.multiply(ImageChops.multiply(channels[0], channels[1]), channels[2])
    mask.paste(0, (139, 34, mask.width, mask.height))
    return mask.tobytes()


def captured_frames(folder, index, after_ms, deadline):
    while time.monotonic() < deadline:
        pos = index.tell()
        line = index.readline()
        if not line.endswith(b"\n"):
            index.seek(pos)
            time.sleep(.02)
            continue
        row = json.loads(line)
        if row["arrival_tick_ms"] < after_ms:
            continue
        with Image.open(folder / row["file"]) as shot:
            assert shot.size == (640, 400)
            full = shot.convert("RGB")
        yield row, full, full.resize((320, 200), Image.Resampling.NEAREST)


def keep_frame(kept, folder, row, full, evidence, name):
    digest = sha256(full.tobytes()).hexdigest()
    if digest not in kept:
        dest = evidence / name / row["file"]
        dest.parent.mkdir(exist_ok=True)
        shutil.copyfile(folder / row["file"], dest)
        kept[digest] = dest.relative_to(evidence).as_posix()
    return digest


def record_key(controls, key, capture):
    controls.key(key, fast=True)
    delivery = controls.trace[-1]["delivery"]
    assert int(delivery["hwnd"], 16) == int(capture["ready"]["hwnd"], 16)
    return delivery["down_tick_ms"]


def record_response(evidence, states, name, folder, index, after, accepts, hold_ms, timeout=50, *, wait_for_close=False):
    begin = None
    for row, full, image in captured_frames(folder, index, after, time.monotonic() + timeout):
        if not accepts(image):
            wait_for_close = False
            continue
        if wait_for_close:
            continue
        if begin is None:
            begin = row["arrival_tick_ms"]
        keep_frame(states.setdefault(name, {}), folder, row, full, evidence, name)
        if row["arrival_tick_ms"] >= begin + hold_ms:
            return row["arrival_tick_ms"]
    raise AssertionError((name, "missing original response", folder))


def terrain_hud_unit(frame, terrain_label, occupied):
    # 地形栏左右换边时相差 267 像素。主角在光标下时，栏内图标有红色像素。
    for dx in (0, 267):
        if frame.crop((5 + dx, 142, 48 + dx, 154)).tobytes() == terrain_label:
            icon = frame.crop((12 + dx, 155, 35 + dx, 177))
            return any(r > 170 and g < 60 and b < 60 for r, g, b in icon.getdata()) == occupied
    return False


def unselected_no_button(install):
    # sub_17990 @0x17990：初始选中肯定项时，否定项是 SHADOW.CEL 的不透明第 13 帧。
    misc = install / "MISC.VFS"
    cells = dict(iter_resources(misc, ".CEL"))["MISC.VFS/SHADOW.CEL"]
    dac = dict(iter_resources(misc, ".PAL"))["MISC.VFS/FDE.PAL"]
    frame = cel_frame(cells, 13)
    assert frame.size == (24, 24) and frame.getextrema()[0] >= 0
    button = Image.frombytes("P", frame.size, bytes(frame.getdata()))
    button.putpalette(bytes((value << 2) | (value >> 4) for value in dac))
    return button.convert("RGB")


def record_village_chapter(controls, evidence, report, states, install, ink, masks, *, pages_per_capture=None, on_page=None,
                           manual_save=False, first_page_timeout=50):
    misc = install / "MISC.VFS"
    entry_name = "SAVE.CEL" if manual_save else "VILLAGE.CEL"
    background = cel_frame(dict(iter_resources(misc, ".CEL"))[f"MISC.VFS/{entry_name}"], 0)
    palette = dict(iter_resources(misc, ".PAL"))["MISC.VFS/FDE.PAL"]
    marks = []
    for x in range(220, 320, 7):
        for y in (7, 17, 182, 191):
            color = background.getpixel((x, y))
            if 16 <= color < 224:
                marks.append(((x, y), tuple((v << 2) | (v >> 4) for v in palette[3 * color:3 * color + 3])))
    assert len(marks) > 20
    # 长演出在原版停留于等键页时重开 WGC，使下一段完整落在 120 秒采集上限内。
    count = pages_per_capture or len(masks)
    for first in range(0, len(masks), count):
        end = min(first + count, len(masks))
        label = "chapter" if first == 0 else "chapter-next" if first == count else f"chapter-{first + 1}"
        cap = report["captures"].setdefault(label, {})
        with capture_series(controls, label, cap, size=(640, 400), max_ms=120000, interval_ms=30,
                            frame_limit=3200) as folder, (folder / "frames.jsonl").open("rb") as index:
            if first == 0:
                record_response(evidence, states, "interlude-save" if manual_save else "village", folder, index,
                                record_key(controls, "ENTER", cap),
                                lambda im: all(im.getpixel(p) == c for p, c in marks), 2200)
            for i in range(first, end):
                start = record_key(controls, "ESC" if manual_save and i == 0 else "ENTER", cap)
                settled = record_response(evidence, states, f"chapter-{i + 1}", folder, index, start,
                                          lambda im: text_mask(im, ink) == masks[i], 1200,
                                          timeout=first_page_timeout if i == 0 else 50,
                                          wait_for_close=i > 0 and masks[i] == masks[i - 1])
                if on_page:
                    on_page(i + 1, folder, start, settled)


def record_victory_script(controls, evidence, report, states, script, masks, ink, steps, *, target_phases,
                          first_page_ms=0, objective_masks=(), align_strike=None, loot_masks=None, no_button=None,
                          on_objective=None):
    """从战场选取攻击者，记录最后一击前的操作和原盘剧本的每页对白。"""
    pages = [(f"objective-{i}", i, mask, report.setdefault("objective_responses", []))
             for i, mask in enumerate(objective_masks, 1)]
    pages.extend((f"page-{i}", i, mask, report["responses"]) for i, mask in enumerate(masks, 1))
    first_name, _, first_mask, first_responses = pages[0]
    loot_seen = []
    choice_start = None
    # WIN18 先在地图 44 完成多次移动和闪烁，再打开第一页对白。
    strike_ms = 120000 if script == "WIN18.DAT" else 100000 if loot_masks else 80000
    # 第 27 关地形、小像和移动范围的循环长度不同。保留较长的选格等待区间。
    movement_hold_ms = 8000 if script == "WIN27.DAT" else 2500
    with capture_series(controls, "strike", report["captures"].setdefault("strike", {}), size=(640, 400),
                        interval_ms=40, max_ms=strike_ms, frame_limit=strike_ms // 40 + 1) as folder:
        for key in steps:
            controls.key(key, pulse_ms=65)
            time.sleep(.12)
        commands = [("actor", "ENTER"), ("movement", "ENTER"), ("attack-menu", "ENTER")]
        if target_phases:
            # sub_15D00 与选敌分别读取战场时钟。退出选敌再打开，保留各次菜单冻结的整帧。
            commands.extend([("target", "ESC"), ("attack-menu", "ENTER")] * 4)
        commands.append(("target", "ENTER"))
        presses = []
        for index, (label, key) in enumerate(commands):
            if target_phases:
                time.sleep((movement_hold_ms + 300) / 1000 if label == "movement" and movement_hold_ms > 2500
                           else 2.8 + index % 3 * .13)
            if align_strike and index == len(commands) - 1:
                report["strike_timing"] = align_strike(folder)
            controls.key(key)
            presses.append((label, controls.trace[-1]["delivery"]["down_tick_ms"]))
            time.sleep(.4)
        delivery = controls.trace[-1]["delivery"]
        assert int(delivery["hwnd"], 16) == int(report["captures"]["strike"]["ready"]["hwnd"], 16)
        with (folder / "frames.jsonl").open("rb") as index:
            markers = iter(presses)
            next_marker = next(markers)
            previous = None
            first_page = None
            for row, full, logical in captured_frames(folder, index, 0, time.monotonic() + (85 if script == "WIN18.DAT" else 46)):
                if target_phases and next_marker:
                    label = next_marker[0]
                    lead_ms = movement_hold_ms if label == "movement" else 2500
                    if next_marker[1] - lead_ms <= row["arrival_tick_ms"] < next_marker[1]:
                        digest = keep_frame(states.setdefault(label, {}), folder, row, full, evidence, label)
                        if objective_masks and 0 < delivery["down_tick_ms"] - row["arrival_tick_ms"] <= 500:
                            # 战斗中途停止地形调色。留存最后一击前的实际画面和键位时刻，供同相位重放。
                            report.setdefault("strike_input_frames", []).append(
                                {"frame": states[label][digest], "arrival_tick_ms": row["arrival_tick_ms"],
                                 "down_tick_ms": delivery["down_tick_ms"]})
                if next_marker and row["arrival_tick_ms"] >= next_marker[1]:
                    assert previous is not None
                    label = next_marker[0]
                    keep_frame(states.setdefault(label, {}), folder, *previous, evidence, label)
                    next_marker = next(markers, None)
                previous = row, full
                if row["arrival_tick_ms"] < delivery["down_tick_ms"]:
                    continue
                mask = text_mask(logical, ink)
                if loot_masks and mask in loot_masks:
                    name = loot_masks[mask]
                    if name == "loot-choice" and logical.crop((255, 103, 279, 127)).tobytes() != no_button:
                        continue
                    if not loot_seen or loot_seen[-1] != name:
                        loot_seen.append(name)
                    keep_frame(states.setdefault(name, {}), folder, row, full, evidence, name)
                    if name == "loot-choice" and "refusal" not in report["loot"]:
                        if choice_start is None:
                            choice_start = row["arrival_tick_ms"]
                        if row["arrival_tick_ms"] >= choice_start + 700:
                            controls.key("ESC", fast=True)
                            report["loot"]["refusal"] = controls.trace[-1]["delivery"]
                if mask == first_mask:
                    if loot_masks:
                        assert loot_seen == list(loot_masks.values()), loot_seen
                    assert next_marker is None
                    keep_frame(states.setdefault(first_name, {}), folder, row, full, evidence, first_name)
                    if first_page is None:
                        first_page = row["arrival_tick_ms"]
                        first_responses.append({"page": 1, "capture": "strike", "frame": row["file"]})
                    if row["arrival_tick_ms"] - first_page >= first_page_ms:
                        break
            else:
                raise AssertionError(("last strike did not reach the victory script", controls.artifacts))
    batch_pages = 4 if script == "WIN22.DAT" else 8
    for begin in range(2, len(pages) + 1, batch_pages):
        batch = f"dialogue-{begin}"
        record = report["captures"].setdefault(batch, {})
        with capture_series(controls, batch, record, size=(640, 400), interval_ms=30,
                            max_ms=120000 if (script in ("WIN18.DAT", "WIN23.DAT") and objective_masks) or script in ("WIN19.DAT", "WIN22.DAT", "WIN24.DAT") else 80000,
                            frame_limit=3000) as folder, (folder / "frames.jsonl").open("rb") as index:
            for pos in range(begin - 1, min(begin - 1 + batch_pages, len(pages))):
                name, page, mask, responses = pages[pos]
                waiting_for_close = mask == pages[pos - 1][2]
                first = None
                controls.key("ENTER", fast=True)
                delivery = controls.trace[-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                # WIN24 最后两页之间有 148 条演出指令，跨越五次换图。
                long_scene = (script, name) in (("WIN18.DAT", "page-1"), ("WIN19.DAT", "page-2"),
                                                ("WIN22.DAT", "page-5"), ("WIN23.DAT", "page-1"), ("WIN24.DAT", "page-42"))
                timeout = 85 if long_scene else 20
                for row, full, logical in captured_frames(folder, index, delivery["down_tick_ms"], time.monotonic() + timeout):
                    if text_mask(logical, ink) != mask:
                        waiting_for_close = False
                        continue
                    if waiting_for_close:
                        continue
                    if first is None:
                        first = row["arrival_tick_ms"]
                        responses.append({"page": page, "capture": batch, "frame": row["file"]})
                    keep_frame(states.setdefault(name, {}), folder, row, full, evidence, name)
                    if row["arrival_tick_ms"] - first >= (2200 if objective_masks else 800):
                        break
                else:
                    raise AssertionError((script, page, "missing original page", controls.artifacts))
                if on_objective and name == f"objective-{len(objective_masks)}":
                    on_objective()
        print(script, "verified", name, flush=True)


def run(driver, emulator, install, cue, reference, output, *, all_pages=False):
    from fdps_reference_first_victory_window import reference_frames
    baseline = json.loads((reference / "report.json").read_bytes())
    assert baseline["passed"] and baseline["first_victory"] == {"script": "WIN00.DAT", "dialogue_pages": 61, "stage": [0, 1]}
    frames = reference_frames(reference, baseline)
    fixture = reference / "fixture.sav"
    pages = range(1, 62 if all_pages else 58)
    paths = [frames[name] for name in ("title", "last-strike-field", "last-strike-target")]
    paths += [frames[f"first-win-{page}"] for page in pages]
    inputs = reference_entries(reference, [fixture, reference / "report.json", *paths])

    def capture(controls, save, evidence, report):
        palette = next(body for name, body in iter_resources(install / "MISC.VFS", ".PAL") if name == "MISC.VFS/FDE.PAL")
        ink = tuple((v << 2) | (v >> 4) for v in palette[208 * 3:209 * 3])
        masks = {}
        for page in pages:
            with Image.open(frames[f"first-win-{page}"]) as shot:
                masks[page] = text_mask(shot.convert("RGB"), ink)
        assert len(set(masks.values())) == len(pages) and all(any(mask) for mask in masks.values())

        def wait_field(name):
            with Image.open(frames[name]) as source:
                expected = source.convert("RGB")
            regions = ((10, 8, 70, 50), (8, 155, 45, 185))
            deadline = time.monotonic() + 16
            while time.monotonic() < deadline:
                frame = controls.frame()
                if all(frame.crop(box).tobytes() == expected.crop(box).tobytes() for box in regions):
                    report["responses"].append(name)
                    return
                time.sleep(.05)
            raise AssertionError((name, controls.artifacts))

        initial = save.stat().st_mtime_ns
        report["responses"] = []
        with Image.open(frames["title"]) as shot:
            title = shot.convert("RGB")
        assert controls.wait(title, startup=True, timeout=45).tobytes() == title.tobytes()
        for key in ("DOWN", "DOWN", "ENTER"):
            controls.key(key)
        # The same terrain is briefly visible before the original resume banner accepts field input.
        time.sleep(6)
        wait_field("last-strike-field")
        for _ in range(3):
            controls.key("ENTER")
            time.sleep(.45)
        wait_field("last-strike-target")
        states = {}
        groups = [(i, min(i + 7, 61)) for i in range(1, 62, 8)] if all_pages else ((1, 32), (33, 47), (48, 57))
        for begin, end in groups:
            series_name = f"win00-{begin}"
            record = report["captures"][series_name] = {}
            with capture_series(controls, series_name, record, size=(640, 400), interval_ms=50,
                                max_ms=120000, frame_limit=2500) as folder:
                with (folder / "frames.jsonl").open("rb") as index:
                    for page in range(begin, end + 1):
                        controls.key("ENTER", fast=True)
                        delivery = controls.trace[-1]["delivery"]
                        assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                        name = f"first-win-{page}"
                        kept = states.setdefault(name, {}) if all_pages or page in (48, 51, 56) else None
                        first = None
                        deadline = time.monotonic() + (50 if page == 41 else 30)
                        for row, full, logical in captured_frames(folder, index, delivery["down_tick_ms"], deadline):
                            if text_mask(logical, ink) != masks[page]:
                                continue
                            if first is None:
                                first = row
                                report["responses"].append({"page": page, "frame": row["file"], "tick_ms": row["arrival_tick_ms"]})
                            if kept is None:
                                break
                            keep_frame(kept, folder, row, full, evidence, name)
                            if row["arrival_tick_ms"] - first["arrival_tick_ms"] >= 2400:
                                break
                        else:
                            raise AssertionError((name, "missing original dialogue response", controls.artifacts))
                        if kept is not None:
                            assert len(kept) > 1
                            print(name, len(kept), "native frames", flush=True)
                        elif page % 10 == 0:
                            print("Native WIN00 page", page, flush=True)
        assert save.stat().st_mtime_ns == initial
        return states

    record_game(driver, emulator, install, cue, reference, output, fixture, inputs, disc=1, cycles=20000,
                case="first-victory-dialogue-all-pages" if all_pages else "first-victory-dialogue-phases", capture=capture)


def record_prologue(driver, emulator, install, cue, reference, output):
    receipt = reference / "recording.json"
    base = json.loads(receipt.read_bytes())
    assert base["passed"] and base["new_game"]["script"] == "ICON00.DAT" and base["new_game"]["dialogue_pages"] == 113
    targets_to_record = (1, 10, 50, 85)
    names = ["opening", *(f"prologue-page-{page}" for page in targets_to_record)]
    frames = {name: reference / base["checkpoints"][name]["wgc"] for name in names}
    inputs = reference_entries(reference, [receipt, *frames.values()])

    def capture(controls, save, evidence, report):
        misc = install / "MISC.VFS"
        palette = next(body for name, body in iter_resources(misc, ".PAL") if name == "MISC.VFS/FDE.PAL")
        rgb = [tuple((v << 2) | (v >> 4) for v in palette[i:i + 3]) for i in range(0, 768, 3)]
        command = next(body for name, body in iter_resources(misc, ".CEL") if name == "MISC.VFS/COMMAND.CEL")
        arrows = []
        for phase in range(4):
            icon = cel_frame(command, 72 + phase)
            points = [((280+x, 166+y), rgb[icon.getpixel((x, y))]) for y in range(icon.height)
                      for x in range(icon.width) if 16 <= icon.getpixel((x, y)) < 224]
            assert points
            arrows.append(points)
        masks = script_masks(install, "ICON00.DAT", 0)
        assert len(masks) == 113
        for page in targets_to_record:
            with Image.open(frames[f"prologue-page-{page}"]) as screen:
                assert masks[page - 1] == text_mask(screen.convert("RGB"), rgb[208])
        with Image.open(frames["opening"]) as screen:
            title = screen.convert("RGB")
        assert controls.wait(title, startup=True, timeout=45).tobytes() == title.tobytes()
        states = {}
        report["responses"] = []
        for begin, end in ((1, 10), (11, 25), (26, 40), (41, 50), (51, 65), (66, 75), (76, 85)):
            batch = f"prologue-{begin}"
            record = report["captures"][batch] = {}
            with capture_series(controls, batch, record, size=(640, 400), interval_ms=42,
                                max_ms=120000, frame_limit=3000) as folder, (folder / "frames.jsonl").open("rb") as index:
                for page in range(begin, end + 1):
                    mask = masks[page - 1]
                    # 第 61–64 页反复调用同一片段，要等上一页字形从窗口消失。
                    waiting_for_close = page > 1 and masks[page - 2] == mask
                    controls.key("ENTER", fast=True)
                    delivery = controls.trace[-1]["delivery"]
                    assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                    first = None
                    for row, full, logical in captured_frames(folder, index, delivery["down_tick_ms"], time.monotonic() + 35):
                        if text_mask(logical, rgb[208]) != mask:
                            waiting_for_close = False
                            continue
                        if waiting_for_close or not any(all(logical.getpixel(pos) == color for pos, color in arrow)
                                                        for arrow in arrows):
                            continue
                        if first is None:
                            first = row["arrival_tick_ms"]
                            report["responses"].append({"page": page, "capture": batch, "frame": row["file"],
                                                        "glyph_mask": sha256(mask).hexdigest()})
                        if page not in targets_to_record:
                            break
                        name = f"prologue-page-{page}"
                        keep_frame(states.setdefault(name, {}), folder, row, full, evidence, name)
                        if row["arrival_tick_ms"] - first >= 2400:
                            print(name, len(states[name]), "native frames", flush=True)
                            break
                    else:
                        raise AssertionError((page, "missing original prologue response", controls.artifacts))
        assert not save.exists() and all(len(captures) > 1 for captures in states.values())
        return states

    record_game(driver, emulator, install, cue, reference, output, None, inputs, disc=1, cycles=20000,
                case="prologue-dialogue-phases", capture=capture, receipt="recording.json")


if __name__ == "__main__":
    owned_job_required()
    if sys.argv[1:2] == ["--prologue"]:
        record_prologue(*(Path(value).resolve() for value in sys.argv[2:]))
    elif sys.argv[1:2] == ["--all-victory-pages"]:
        run(*(Path(value).resolve() for value in sys.argv[2:]), all_pages=True)
    else:
        run(*(Path(value).resolve() for value in sys.argv[1:]))
