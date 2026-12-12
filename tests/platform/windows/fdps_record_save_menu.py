"""Record the field save menus or title manual slots from FDPS.EXE under DOSBox-X."""
from contextlib import nullcontext
from hashlib import sha256
import json
from pathlib import Path
import shutil
import sys
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fdps_dosbox_recording import read_field_snapshot, record_game
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import archived_entries
from fdps_reference_cel import cel_frame
from fdps_window_support import capture_series, reference_entries


def menu_labels(command, palette, labels, origin=(172, 148), minimum_pixels=401):
    # sub_15860 draws four opaque command labels over the rotating selection border.
    samples = []
    for (dx, dy), label in zip(((0, -23), (-23, 0), (23, 0), (0, 23)), labels, strict=True):
        left, top = origin[0] + dx, origin[1] + dy
        icon = cel_frame(command, label)
        for y in range(icon.height):
            for x in range(icon.width):
                index = icon.getpixel((x, y))
                if 16 <= index < 240:
                    rgb = tuple((c << 2) | (c >> 4) for c in palette[3 * index:3 * index + 3])
                    samples.append(((left + x, top + y), rgb))
    assert len(samples) >= minimum_pixels
    return lambda frame: all(frame.getpixel(point) == color for point, color in samples)


def record_title_slots(collect, install, *, tavern=None, wanted_slots=None, title=None):
    misc = (install / "MISC.VFS").read_bytes()
    images = dict(archived_entries(misc, "MISC", ".CEL"))
    palette = dict(archived_entries(misc, "MISC", ".PAL"))["MISC/FDE.PAL"]

    def rgb(index):
        return tuple((c << 2) | (c >> 4) for c in palette[3 * index:3 * index + 3])

    def samples(art, points, left=0, top=0):
        return [((x + left, y + top), rgb(art.getpixel((x, y)))) for x, y in points if art.getpixel((x, y)) >= 0]

    def matches(image, points):
        return all(image.getpixel(point) == color for point, color in points)

    def picker(selection, kind="LOAD"):
        board = cel_frame(images[f"MISC/{kind}.CEL"], 0)
        header = samples(board, [(x, y) for x in range(5, 316, 11) for y in (5, 12, 18)
                                 if 16 <= board.getpixel((x, y)) < 240])
        assert len(header) > 30
        borders = []
        for phase in range(3):
            art = cel_frame(images["MISC/LOADKON.CEL"], phase)
            border = samples(art, [(x, y) for x in range(0, art.width, 7) for y in (0, 1, 2, 46, 47, 48)],
                             10, 25 + 52 * selection)
            assert len(border) > 20
            borders.append(border)
        return lambda image: matches(image, header) and any(matches(image, border) for border in borders)

    if tavern and tavern.endswith("-load-picker"):
        # 返回标题后重新打开同一个 LOAD.CEL，保留边框、头像与色带同时换相的组合。
        region = (0, 0, 320, 90)
        heading = title.resize((320,200), Image.Resampling.NEAREST).crop(region).tobytes()
        selected, wanted = wanted_slots
        for visit in range(12):
            if visit:
                collect(f"title-{visit}", "ESC", 1.1 + .113 * visit, lambda s: s.crop(region).tobytes() == heading)
            rows = collect(f"slot-1-visit-{visit}", "ENTER", 2, picker(0))
            if selected == "slot-3":
                rows = collect(f"slot-3-visit-{visit}", "UP", 2, picker(2))
            if wanted.intersection(rows):
                return
        return
    short = tavern == "bonus-stop"
    collect("slot-1", "ENTER", 1.5 if short else 4, picker(0))
    collect("slot-3", "UP", 1 if short else 4, picker(2))
    village = cel_frame(images["MISC/VILLAGE.CEL"], 0)
    landscape = samples(village, [(x, y) for x in range(220, 320, 7) for y in (7, 17, 182, 191)
                                 if 16 <= village.getpixel((x, y)) < 224])
    assert len(landscape) > 20
    sign = cel_frame(images["MISC/CANBAN.CEL"], 0)
    label = samples(sign, [(x, y) for x in range(0, sign.width, 2) for y in range(0, sign.height, 3)
                           if 16 <= sign.getpixel((x, y)) < 224], 3, 174)
    assert len(label) > 10
    collect("village-ready", "ENTER", 2.5 if short else 6, lambda image: matches(image, landscape) and matches(image, label))
    if not tavern:
        return
    from fdps_record_dialogue_pages import fragment_pages

    tavern_sign = cel_frame(images["MISC/CANBAN.CEL"], 1)
    points = samples(tavern_sign, [(x, y) for x in range(0, 72, 2) for y in range(0, 24, 3)
                                   if 16 <= tavern_sign.getpixel((x, y)) < 224], 3, 174)
    village_tavern = lambda image: matches(image, landscape) and matches(image, points)
    collect("tavern-sign", "RIGHT", 1 if short else 3, village_tavern)
    backdrop = cel_frame(images["MISC/BARSHOP.CEL"], 0)
    walls = samples(backdrop, [(x, y) for x in range(5, 316, 11) for y in (7, 24, 53, 76)
                               if 16 <= backdrop.getpixel((x, y)) < 224])
    assert len(walls) >= 40
    archive = (install / "FIELD.VFS").read_bytes()
    font = dict(archived_entries(archive, "FIELD", ".FON"))["FIELD/FDETXT.FON"]
    tables = dict(archived_entries(archive, "FIELD", ".TXT"))

    def page(words, *, backdrop=True, top=131):
        ink = []
        x, y = 20, top
        for word in words:
            if word == 0xfffe:
                x, y = 20, y + 18
                continue
            assert word < len(font) // 32
            bits = Image.frombytes("1", (16, 16), bytes(font[32*word:32*(word+1)]))
            ink.extend(((x+dx, y+dy), rgb(208)) for dy in range(0,16,2) for dx in range(0,16,2)
                       if bits.getpixel((dx,dy)))
            x += 16
        assert len(ink) > 15
        return lambda image: (not backdrop or matches(image, walls)) and matches(image, ink)

    common = tables["FIELD/FDETXT00.TXT"]
    greeting = page(next(fragment_pages(common, 512)))
    returning = page(next(fragment_pages(common, 513)))
    if tavern == "trade":
        from fdps_reference_shop_trade import record_trade
        return record_trade(collect, images, rgb, landscape, matches, greeting, returning, picker, page, common)
    if tavern in ("equip","secret"):
        from fdps_reference_shop_equip import record_shop_route, ROUTE, HIDDEN_KEYS
        name = next(fragment_pages(common, 7))
        words = [g for w in next(fragment_pages(common, 507)) for g in (name if w == 0xfffc else (w,))]
        return record_shop_route(collect, images, rgb, landscape, matches, greeting, returning, picker,
                                 ROUTE if tavern == "equip" else HIDDEN_KEYS, page(words, backdrop=False))
    from fdps_reference_church_services import PROMOTIONS
    if tavern in ("church", "ranks", "decline") or tavern in PROMOTIONS:
        from fdps_reference_church_services import record_church, ROUTE, NO_RANKS
        fragment = {"church":509, "ranks":532}.get(tavern, 533)
        route = NO_RANKS if tavern == "ranks" else ROUTE
        named = 381
        if tavern in PROMOTIONS or tavern == "decline":
            from fdps_reference_church_growth import ROUTE as growth_route, DECLINE, promotion_values
            route = DECLINE if tavern == "decline" else growth_route
            named = 161 + promotion_values(install, PROMOTIONS.get(tavern, (0, ()))[0])[1]
        words = next(fragment_pages(common, fragment))
        names = {0xfffc: next(fragment_pages(common, 1)), 0xfffb: next(fragment_pages(common, named))}
        prompt = page([glyph for word in words for glyph in names.get(word, [word])], backdrop=False)
        return record_church(collect, images, rgb, landscape, matches, village_tavern, greeting, returning, picker, prompt,
                             route)
    if tavern in ("bonus", "bonus-stop"):
        from fdps_record_tavern_bonus import record_event
        return record_event(collect, page, common, greeting, returning, picker, village_tavern, short=short)
    collect("tavern-greeting", "ENTER", 4, greeting)
    if tavern and tavern.endswith("-picker"):
        seen = set()
        for visit in range(12):
            if visit:
                collect(f"close-{visit}", "ESC", .6, returning)
                collect(f"leave-{visit}", "ESC", 1.3 + .113 * visit, village_tavern)
                collect(f"enter-{visit}", "ENTER", 1.3, greeting)
            collect(f"command-{visit}", "RIGHT", .4, greeting)
            seen.update(collect(f"save-visit-{visit}", "ENTER", 2, picker(0, "SAVE")))
            if seen.intersection(wanted_slots):
                return
        return
    if tavern in ("slot-phases", "saved-slot-phases"):
        # LOADKON 边框随全局时钟变化，菜单色带只在选单里前进。在村庄停留后再打开同一份档。
        slot_frames = [set(), set()]
        for visit in range(8):
            if visit:
                collect(f"return-{visit}", "ESC", .7, returning)
                collect(f"village-{visit}", "ESC", 1.2 + .093 * visit, village_tavern)
                collect(f"greeting-{visit}", "ENTER", 1.2, greeting)
            collect(f"save-command-{visit}", "RIGHT", .4, greeting)
            if wanted_slots:
                frames = collect(f"save-visit-{visit}", "ENTER", 2, picker(0, "SAVE"))
                slot_frames[1].update(frames)
                collect(f"close-save-{visit}", "ESC", .8, returning)
            collect(f"load-command-{visit}", "RIGHT", .4, returning if wanted_slots else greeting)
            for slot, key in enumerate(("ENTER",) if wanted_slots else ("ENTER", "DOWN")):
                frames = collect(f"slot-{slot+1}-visit-{visit}", key, 2, picker(slot))
                slot_frames[slot].update(frames)
            # 一轮色带有 16 相，采到超过两轮不同的组合后结束补录。
            if wanted_slots:
                if all(slot_frames[index] & digests for index, digests in wanted_slots):
                    break
            elif all(len(frames) > 32 for frames in slot_frames):
                break
        assert slot_frames[0].isdisjoint(slot_frames[1])
        return
    if tavern == "late":
        from fdps_record_chapter_disc import glyph_pixels
        collect("save-command", "RIGHT", 2, greeting)
        collect("late-load-command", "RIGHT", 2, greeting)
        collect("late-load-slots", "ENTER", 3, picker(0))
        collect("late-slot-2", "DOWN", 2, picker(1))
        # ICON27.DAT +0x108 调用 FDETXT28 片段 9，正文位置与战场对白相同。
        ink = glyph_pixels(font, next(fragment_pages(tables["FIELD/FDETXT28.TXT"], 9)), 131)
        collect("late-chapter", "ENTER", 22, lambda image: all(image.getpixel(xy) == rgb(208) for xy in ink),
                until_visible=True)
        return
    if tavern == "saved-slots":
        collect("save-command", "RIGHT", 2, greeting)
        collect("save-slots", "ENTER", 3, picker(0, "SAVE"))
        return
    if tavern == "services":
        collect("save-command", "RIGHT", 2, greeting)
        collect("save-slots", "ENTER", 3, picker(0, "SAVE"))
        collect("slot-1-written", "ENTER", 3, picker(0, "SAVE"))
        collect("return-from-save", "ESC", 3, returning)
        collect("load-command", "RIGHT", 2, returning)
        collect("load-slots", "ENTER", 3, picker(0))
        collect("cancel-load", "ESC", 3, returning)
        collect("quit-command", "RIGHT", 2, returning)
        collect("quit-question", "ENTER", 3, page(next(fragment_pages(common, 496))))
        collect("cancel-quit", "ESC", 3, returning)
        collect("back-to-load", "LEFT", 2, returning)
        collect("reopen-load", "ENTER", 3, picker(0))
        collect("loaded-in-village", "ENTER", 5, village_tavern)
        return
    # sub_35CC0 的谈话取本关 FDETXT 的第 6 段，三个等待符各由一次按键翻过。
    pages = list(fragment_pages(tables["FIELD/FDETXT02.TXT"], 6))
    assert len(pages) == 3
    if tavern == "quit":
        from fdps_record_chapter_disc import glyph_pixels
        collect("auto-talk-1", "ENTER", 1, page(pages[0]))
        for index in (1, 2):
            collect(f"auto-talk-{index+1}", None, 4, page(pages[index]))
        collect("auto-return", None, 4, returning)
        collect("quit-command", "LEFT", 2, returning)
        collect("quit-question", "ENTER", 2, page(next(fragment_pages(common, 496))))
        collect("quit-accepted", "ENTER", 2, page(next(fragment_pages(common, 497))))
        prompt = glyph_pixels(font, next(fragment_pages(common, 546)), 131)
        ack = glyph_pixels(font, next(fragment_pages(common, 554)), 150)
        def has_text(image, points):
            return all(image.getpixel(xy) == rgb(208) for xy in points)
        collect("quit-disc", None, 2, lambda image: has_text(image, prompt) and not has_text(image, ack))
        collect("quit-disc-ack", "SWAP+ENTER", 1, lambda image: has_text(image, ack))
        return
    for index, words in enumerate(pages, 1):
        collect(f"tavern-talk-{index}", "ENTER", 3, page(words))
    collect("tavern-returning", "ENTER", 4, returning)
    collect("tavern-leave", "ESC", 4, village_tavern)
    collect("tavern-reenter", "ENTER", 4, greeting)


def record_field_give(press, collect, snapshot, inventory, before, table, evidence, report):
    from struct import pack_into, unpack_from

    expected = bytearray(before)

    def remove(actor, slot):
        base = 80 * actor
        start, end = base + 10 + 2*slot, base + 26
        flags, item = expected[start:start+2]
        expected[start:end-2] = expected[start+2:end]
        expected[end-2] = 128
        if flags & 64:
            for at, bonus in zip((72, 76, 74, 78), unpack_from("<4h", table, 23*item+1), strict=True):
                pack_into("<H", expected, base + at, unpack_from("<H", expected, base + at)[0] - bonus)
        return item

    def append(actor, item):
        start = 80 * actor + 10
        slot = next(pos for pos in range(start, start+16, 2) if expected[pos] & 128)
        expected[slot:slot+2] = bytes((0, item))

    def check(name):
        actual = snapshot(name)
        if actual != expected:
            (evidence / (name + "-actual.bin")).write_bytes(actual)
            raise AssertionError((name, [(i // 80, i % 80, a, b) for i, (a, b) in enumerate(zip(actual, expected)) if a != b][:24]))

    assert before[80:82] == bytes((12, 17)) and before[160:162] == bytes((11, 18))
    assert before[92:94] == bytes((64, 137)) and not any(flags & 128 for flags in before[90:106:2])
    assert before[184] & 128
    press("ENTER")
    collect("recipient", "ENTER", 3, inventory)
    press("ESC", "LEFT")
    collect("cancelled", "ENTER", 3, inventory)
    assert snapshot("give-cancelled") == before
    press("ENTER")
    collect("recipient-again", "ENTER", 3, inventory)
    collect("recipient-selected", "DOWN", 2, inventory)
    press("ENTER", "LEFT")
    collect("exchanged", "ENTER", 3, inventory)
    offered, returned = remove(0, 0), remove(1, 1)
    assert (offered, returned) == (125, 137)
    append(1, offered)
    append(0, returned)
    check("give-exchange")
    (evidence / "EXCHANGE-ACTORS.BIN").write_bytes(expected)
    press("ENTER", "LEFT", "DOWN", "ENTER", "LEFT")
    collect("given", "ENTER", 3, inventory)
    offered = remove(0, 0)
    assert offered == 11
    append(2, offered)
    check("give-free-slot")
    (evidence / "GIVEN-ACTORS.BIN").write_bytes(expected)
    press("ESC", "ESC", "ESC")
    expected[5] |= 128
    check("give-action")
    (evidence / "AFTER-ACTORS.BIN").write_bytes(expected)
    report["give"] = {"sender": 0, "exchange": {"recipient": 1, "given": 125, "received": 137},
                      "transfer": {"recipient": 2, "given": 11}, "acted": True}


def record_field_inventory(controls, collect, install, fixture, evidence, report, rpc, palette, command):
    from struct import pack_into, unpack_from

    misc = (install / "MISC.VFS").read_bytes()
    board = cel_frame(dict(archived_entries(misc, "MISC", ".CEL"))["MISC/STATUS.CEL"], 0)
    points = [(x, y) for x in range(20, 300, 7) for y in (0, 1, 3, 199)]
    sample = [(xy, tuple((c << 2) | (c >> 4) for c in palette[3*i:3*i+3]))
              for xy in points if 16 <= (i := board.getpixel(xy)) < 240]
    assert len(sample) > 100
    inventory = lambda frame: all(frame.getpixel(xy) == rgb for xy, rgb in sample)

    def press(*keys):
        for key in keys:
            controls.key(key)
            time.sleep(.75)

    source = decode_save(fixture)
    if command == "overview":
        from fdps_reference_unit_inspect import record_overview
        record_overview(controls, collect, press, install, evidence, report, rpc, palette, inventory)
        return
    if command == "unit-exclusions":
        from fdps_reference_unit_inspect import record_exclusions
        assert source[0x30c3:0x30ca] == bytes((1, 43, 22, 5, 12, 11, 14))
        record_exclusions(controls, collect, press, install, evidence, report, rpc, inventory)
        return
    assert source[0x30c3:0x30ca] == bytes((3, 52, 27, 3, 12, 10, 18))
    assert source[0x12a3:0x12a5] == bytes((12, 18))
    if command == "unit-inspect":
        from fdps_reference_unit_inspect import record_inspections
        record_inspections(controls, collect, press, install, evidence, report, rpc, palette, inventory)
        return
    press("RIGHT", "RIGHT", "ENTER", "ENTER", "RIGHT", "ENTER", {"discard": "DOWN", "equip": "RIGHT", "give": "LEFT"}[command])
    collect("inventory", "ENTER", 3, inventory)
    before, _ = read_field_snapshot(rpc, install, controls.artifacts, command + "-before", 27, 52)
    assert before[10:26] == source[0x12ad:0x12bd] and before[10:12] == bytes((64, 125))
    tables = dict(archived_entries(misc, "MISC", ".DAT"))
    table = tables["MISC/ITEM.DAT"]
    if command == "give":
        def snapshot(name):
            units, state = read_field_snapshot(rpc, install, controls.artifacts, name, 27, 52)
            assert state["turn"] == 3
            return units

        record_field_give(press, collect, snapshot, inventory, before, table, evidence, report)
        report["rpc"] = rpc.record
        return
    expected = bytearray(before)
    if command == "equip":
        assert before[12:16] == bytes((0, 11, 0, 194)) and before[20:22] == bytes((64, 98))
        categories = tables["MISC/PROEQU.DAT"][6*before[32]:6*(before[32]+1)]
        assert table[23*11] == table[23*98] == 1 and 1 in categories and table[23*194] not in categories
        collect("selected", "DOWN", 2, inventory)
        collect("equipped", "ENTER", 2, inventory)
        expected[12], expected[20] = 64, 0
        for at, old, new in zip((72, 76, 74, 78), unpack_from("<4h", table, 23*98+1),
                                unpack_from("<4h", table, 23*11+1), strict=True):
            pack_into("<H", expected, at, unpack_from("<H", before, at)[0] - old + new)
        changed, _ = read_field_snapshot(rpc, install, controls.artifacts, "equipped", 27, 52)
        assert changed == expected
        collect("reselected", "ENTER", 2, inventory)
        collect("ineligible", "DOWN", 2, inventory)
        collect("rejected", "ENTER", 2, inventory)
        slot, item = 1, 11
    else:
        press("ESC", "DOWN")
        collect("cancelled", "ENTER", 3, inventory)
        cancelled, _ = read_field_snapshot(rpc, install, controls.artifacts, "discard-cancelled", 27, 52)
        assert cancelled == before
        press("ENTER", "DOWN")
        collect("discarded", "ENTER", 3, inventory)
        expected[10:24] = before[12:26]
        expected[24] = 128
        for at, bonus in zip((72, 76, 74, 78), unpack_from("<4h", table, 23*125 + 1), strict=True):
            pack_into("<H", expected, at, unpack_from("<H", before, at)[0] - bonus)
        slot, item = 0, 125
    after, state = read_field_snapshot(rpc, install, controls.artifacts, command + "-after", 27, 52)
    assert after == expected and not after[5] & 128 and state["turn"] == 3
    if command == "equip":
        press("ESC")
    (evidence / "AFTER-ACTORS.BIN").write_bytes(after)
    report["rpc"] = rpc.record
    report[command] = {"actor": 0, "slot": slot, "item": item, "before": list(unpack_from("<4H", before, 72)),
                         "after": list(unpack_from("<4H", after, 72))}


def record_field_settings(controls, collect, command, palette, fixture, save, evidence, report):
    # sub_183D0 菜单按上、左、右、下映射到活动槽头的四种设置。
    icons = (13, 14, 15, 24)
    enabled = [1, 1, 1, 1]
    source = decode_save(fixture)
    assert source[0x30d1:0x30d5] == bytes(enabled)
    controls.key("RIGHT")
    collect("settings-open", "ENTER", 3, menu_labels(command, palette, icons, minimum_pixels=373))
    for name, direction, index in (("music-off", None, 0), ("sound-off", "LEFT", 1),
                                   ("animations-off", "RIGHT", 2), ("terrain-off", "DOWN", 3),
                                   ("music-on", "UP", 0)):
        if direction:
            controls.key(direction)
            time.sleep(.35)
        enabled[index] ^= 1
        labels = [frame + (0 if on else 36) for frame, on in zip(icons, enabled)]
        collect(name, "ENTER", 3, menu_labels(command, palette, labels, minimum_pixels=373))
    collect("settings-back", "ESC", 3, menu_labels(command, palette, (22,11,12,19)))
    controls.key("UP")
    collect("save-menu", "ENTER", 3, menu_labels(command, palette, (23,9,10,8)))
    for key in ("LEFT", "ENTER", "ENTER"):
        controls.key(key)
        time.sleep(.8)
    after = decode_save(save)
    assert after[0x30d1:0x30d5] == bytes((enabled[2], enabled[3], enabled[0], enabled[1]))
    assert after[0x12a3:0x12a3+52*80] == source[0x12a3:0x12a3+52*80]
    assert after[0x30c3:0x30ca] == source[0x30c3:0x30ca]
    shutil.copyfile(save, evidence / "settings.SAV")
    report["saved_options"] = list(after[0x30d1:0x30d5])


def record_field_information(collect, install, palette, command, terrain_label):
    # sub_17CA0 @0x180aa 起将 WINFAIL.CEL 的四块内容复制到可见地图。顶部边框不受文字和数字覆盖。
    art = dict(archived_entries((install / "MISC.VFS").read_bytes(), "MISC", ".CEL"))
    board = cel_frame(art["MISC/WINFAIL.CEL"], 0)
    assert board.size == (209, 133)
    samples = []
    for left, top, width, y in ((55, 0, 99, 39), (0, 17, 209, 56), (0, 100, 209, 139), (69, 117, 71, 156)):
        piece = []
        for dx in range(0, width, 2):
            for dy in range(4):
                index = board.getpixel((left + dx, top + dy))
                if 16 <= index < 240:
                    rgb = tuple((c << 2) | (c >> 4) for c in palette[3*index:3*index+3])
                    piece.append(((56 + left + dx, y + dy), rgb))
        assert len(piece) >= width // 2
        samples.extend(piece)
    def visible(frame):
        return all(frame.getpixel(point) == color for point, color in samples)
    def field(frame):
        return frame.crop((5,142,46,154)).tobytes() == terrain_label and not visible(frame)
    for open_name, close_name, key in (("information", "escape", "ESC"), ("reopened", "space", "SPACE")):
        if open_name == "reopened":
            collect("battle-again", "ENTER", 3, menu_labels(command, palette, (22,11,12,19)))
            collect("system-again", "ENTER", 3, menu_labels(command, palette, (23,9,10,8)))
        collect(open_name, "ENTER", 3, visible, motion=True)
        collect(close_name, key, 3, field, motion=True)


def run(driver, emulator, install, cue, reference, output, *, title_slots=False, tavern=None, prepared=None, next_cue=None,
        inventory_command=None, settings=False, information=False, known_stops=(), wanted_slots=None):
    base = json.loads((reference / "report.json").read_bytes())
    assert base["saved"]["camera"] == [3, 12] and base["saved"]["cursor"] == [10, 18]
    fixture = reference / "round3.SAV"
    assert fixture.read_bytes() == (reference / "SAVE-WRITE-BUFFER.BIN").read_bytes()
    inputs = reference_entries(reference, [fixture, reference / "report.json", reference / "title-wgc.png",
                                reference / "save-in-field-0-wgc.png", reference / "save-confirm-1-wgc.png",
                                reference / "save-confirm-1.vga", reference / "SAVE-WRITE-BUFFER.BIN"])
    initial_field = reference / "save-in-field-0-wgc.png"
    if inventory_command in ("unit-exclusions", "overview"):
        chapter = reference.parent / "stage21-handoff"
        fixture = chapter / "stage22.SAV"
        chapter_report = chapter / "report.json"
        initial_field = chapter / next(iter(json.loads(chapter_report.read_bytes())["states"]["field"].values()))
        inputs += reference_entries(chapter, [fixture, chapter_report, initial_field])
    from fdps_reference_church_services import VILLAGE_CASES, WRITTEN_CASES, PROMOTIONS, village_fixture
    kind = tavern.split("-")[0] if tavern else None
    guest_date = None
    if tavern in ("bonus", "bonus-stop"):
        from fdps_record_tavern_bonus import BONUS_DATE, bonus_fixture
        assert prepared.read_bytes() == bonus_fixture(fixture)
        guest_date = BONUS_DATE
    elif kind in VILLAGE_CASES:
        from datetime import date
        if prepared.read_bytes() != village_fixture(fixture, kind):
            assert tavern == kind+"-picker"
            archive = reference.parent / VILLAGE_CASES[kind]
            saved = archive / (kind+"-slot1.SAV")
            inputs += reference_entries(archive, [saved])
            assert prepared.read_bytes() == saved.read_bytes()
        guest_date = date(1998, 1, 27)
    elif prepared is not None:
        assert tavern in ("saved-slots", "saved-slot-phases")
        original, actual = decode_save(fixture), decode_save(prepared)
        slot, stamp = 0x312b, 0x312b + 2560 - 16
        expected = bytearray(original[:-4])
        expected[slot:slot+2570] = original[slot+5200:slot+5200+2570]
        expected[stamp:stamp+16] = actual[stamp:stamp+16]
        assert actual[:-4] == expected
    if prepared is not None:
        assert prepared.resolve(strict=True).is_relative_to((ROOT / "build/test-artifacts/runs").resolve(strict=True))
        fixture = prepared
        inputs.append((fixture, fact(fixture)))

    def capture(controls, save, evidence, report):
        first_write = save.stat().st_mtime_ns
        work = controls.artifacts
        states = {}
        with Image.open(reference / "title-wgc.png") as screen:
            title = screen.convert("RGB")
        with Image.open(initial_field) as screen:
            terrain_label = screen.convert("RGB").resize((320, 200), Image.Resampling.NEAREST).crop((5, 142, 46, 154)).tobytes()
        with Image.open(reference / "save-confirm-1-wgc.png") as screen:
            question = screen.convert("RGB")
        command = dict(archived_entries((install / "MISC.VFS").read_bytes(), "MISC.VFS", ".CEL"))["MISC.VFS/COMMAND.CEL"]
        palette = (reference / "save-confirm-1.vga").read_bytes()[:768]
        assert controls.wait(title, startup=True, timeout=40).tobytes() == title.tobytes()
        controls.key("DOWN")

        def collect(name, key, seconds, check, *, motion=False, until_visible=False, pulse_ms=None):
            record = report["captures"][name] = {}
            with capture_series(controls, name, record, size=(640, 400), interval_ms=25,
                                max_ms=max(26000, int(seconds*1000)+3000), frame_limit=1400) as folder:
                after = 0
                if key is not None:
                    if key == "SWAP+ENTER":
                        from fdps_record_chapter_disc import swap_disc
                        report["swap"] = swap_disc(controls.process, int(record["ready"]["hwnd"], 16))
                        key = "ENTER"
                    controls.key(key, fast=name == "quit-accepted", pulse_ms=pulse_ms)
                    delivery = controls.trace[-1]["delivery"]
                    assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                    # 换盘后第二行文字在按下时已经写入显存，松开后画面可持续静止到退场。
                    after = delivery["down_tick_ms" if motion or name == "quit-disc-ack" else "up_tick_ms"]
                if until_visible:
                    from fdps_record_dialogue_pages import captured_frames
                    with (folder / "frames.jsonl").open("rb") as index:
                        assert any(check(frame) for _, _, frame in captured_frames(
                            folder, index, after, time.monotonic() + seconds)), (name, "chapter page timed out")
                    time.sleep(1)
                else:
                    time.sleep(seconds)
            kept = states[name] = {}
            if motion:
                timeline = report.setdefault("motion_frames", {})[name] = {}
            for row in record["frames"]:
                if row["arrival_tick_ms"] < after:
                    continue
                with Image.open(folder / row["file"]) as img:
                    assert img.size == (640, 400)
                    full = img.convert("RGB")
                    stable = check(full.resize((320, 200), Image.Resampling.NEAREST))
                    if not stable and not motion:
                        continue
                    digest = sha256(full.tobytes()).hexdigest()
                stored = timeline if motion else kept
                if digest not in stored:
                    path = evidence / name / row["file"]
                    path.parent.mkdir(exist_ok=True)
                    shutil.copyfile(folder / row["file"], path)
                    stored[digest] = path.relative_to(evidence).as_posix()
                if stable:
                    kept[digest] = stored[digest]
            assert kept, (name, "no matching native game response", work)
            if name == "growth-return":
                from fdps_reference_church_growth import growth_capture
                report["growth_pages"] = growth_capture(folder, record, install, PROMOTIONS[tavern][0], evidence=evidence)
            print(name, len(kept), flush=True)
            return kept

        if title_slots or tavern:
            choices = record_title_slots(collect, install, tavern=tavern, wanted_slots=wanted_slots, title=title)
            if tavern == "quit":
                report["game_exit"] = controls.process.wait(timeout=35)
                assert report["game_exit"] == 0
            if tavern in ("bonus", "bonus-stop"):
                from fdps_record_tavern_bonus import check_award, stop_pose
                pose = stop_pose(evidence, states)
                if tavern == "bonus-stop":
                    from fdps_dosbox_recording import DuplicateOriginalOutcome
                    assert save.read_bytes() == fixture.read_bytes()
                    if pose in known_stops:
                        raise DuplicateOriginalOutcome(pose)
                    report["bonus"] = {}
                else:
                    shutil.copyfile(fixture, evidence / "BONUS.SAV")
                    shutil.copyfile(save, evidence / "tavern-slot1.SAV")
                    report["bonus"] = check_award(fixture, save)
                    assert save.stat().st_mtime_ns != first_write
                choices_seen = set()
                for path in states["bonus-reward"].values():
                    with Image.open(evidence / path) as frame:
                        rgb = frame.convert("RGB").resize((320, 200), Image.Resampling.NEAREST)
                        choices_seen.update(549 + i for i, check in enumerate(choices) if check(rgb))
                fragment, = choices_seen
                report["bonus"].update(displayed_fragment=fragment, date=guest_date.isoformat(), pose=pose)
            elif tavern in ("secret","ranks"):
                assert save.stat().st_mtime_ns == first_write
                shutil.copyfile(fixture, evidence / (tavern.upper()+".SAV"))
            elif tavern in ("equip","trade","decline") or tavern in PROMOTIONS:
                from fdps_reference_shop_equip import check_equipment
                from fdps_reference_shop_trade import check_trade
                assert save.stat().st_mtime_ns != first_write
                shutil.copyfile(fixture, evidence / (tavern.upper()+".SAV"))
                shutil.copyfile(save, evidence / (tavern+"-slot1.SAV"))
                if tavern == "trade":
                    report["trade"] = check_trade(fixture, save, install)
                elif tavern in PROMOTIONS:
                    from fdps_reference_church_growth import check_saved_growth
                    report["growth"] = check_saved_growth(fixture, save, install, PROMOTIONS[tavern][0])
                elif tavern == "decline":
                    from fdps_reference_church_growth import check_decline
                    report["decline"] = check_decline(fixture, save)
                else:
                    report["equipment"] = check_equipment(fixture, save, install)
            elif tavern == "church":
                from fdps_reference_church_services import check_transfer
                assert save.stat().st_mtime_ns != first_write
                report["transfer"] = check_transfer(fixture, save)
                shutil.copyfile(fixture, evidence / "CHURCH.SAV")
                shutil.copyfile(save, evidence / "church-slot1.SAV")
            elif tavern == "services":
                from struct import unpack_from
                initial, actual = decode_save(fixture), decode_save(save)
                slot, size, roster = 0x312b, 2600, 2560
                expected = bytearray(initial[:-4])
                expected[slot:slot+roster+10] = initial[slot+2*size:slot+2*size+roster+10]
                stamp = slot+roster-16
                minute, hour, day, month = unpack_from("<4I", actual, stamp)
                assert minute < 60 and hour < 24 and 1 <= day <= 31 and 1 <= month <= 12
                expected[stamp:stamp+16] = actual[stamp:stamp+16]
                assert actual[:-4] == expected and save.stat().st_mtime_ns != first_write
                shutil.copyfile(save, evidence / "tavern-slot1.SAV")
                report["manual_slot"] = {"slot": 1, "stage": actual[slot+roster], "roster": actual[slot+roster+1],
                                         "funds": unpack_from("<I", actual, slot+roster+2)[0], "timestamp": [month, day, hour, minute]}
            else:
                assert save.stat().st_mtime_ns == first_write
                if tavern in ("saved-slots", "saved-slot-phases"):
                    shutil.copyfile(save, evidence / "slot1.SAV")
        else:
            controls.key("DOWN")
            collect("field", "ENTER", 8, lambda frame: any(
                frame.crop((5+x,142,46+x,154)).tobytes() == terrain_label for x in (0, 267)))
            if inventory_command:
                record_field_inventory(controls, collect, install, fixture, evidence, report, rpc, palette, inventory_command)
                assert save.stat().st_mtime_ns == first_write
                return states
            collect("battle-menu", "ENTER", 7, menu_labels(command, palette, (22,11,12,19)))
            if settings:
                record_field_settings(controls, collect, command, palette, fixture, save, evidence, report)
                return states
            collect("system-menu", "ENTER", 7, menu_labels(command, palette, (23,9,10,8)))
            if information:
                record_field_information(collect, install, palette, command, terrain_label)
                assert save.stat().st_mtime_ns == first_write
                return states
            controls.key("LEFT")
            portrait_text, no_button = (12,132,304,186), (255,103,279,127)
            text_pixels, no_pixels = question.crop(portrait_text).tobytes(), question.crop(no_button).tobytes()
            collect("save-question", "ENTER", 12, lambda frame:
                    frame.crop(portrait_text).tobytes() == text_pixels and frame.crop(no_button).tobytes() == no_pixels)
            controls.key("ENTER")
            deadline = time.monotonic() + 5
            while save.stat().st_mtime_ns == first_write and time.monotonic() < deadline:
                time.sleep(.05)
            assert save.stat().st_mtime_ns != first_write
        return states

    if inventory_command:
        from fd2_dosbox_snapshot import OwnedRPC
    village_case = VILLAGE_CASES.get(tavern, "village-"+tavern if kind in VILLAGE_CASES else
                                     "village-tavern" if tavern == "talk" else f"village-tavern-{tavern}")
    with (OwnedRPC({}) if inventory_command else nullcontext()) as rpc:
        record_game(driver, emulator, install, cue, reference, output, fixture, inputs, disc=2, cycles=60000,
                    case=f"field-{inventory_command}" if inventory_command else village_case if tavern else
                         "title-manual-slots" if title_slots else
                         "field-settings" if settings else "field-information" if information else "field-save-menu",
                    capture=capture, next_cue=next_cue,
                    saved_evidence=f"{tavern}-slot1.SAV" if tavern in WRITTEN_CASES else "tavern-slot1.SAV" if tavern in ("services", "bonus") else "settings.SAV" if settings else None,
                    rpc=rpc, guest_date=guest_date)


if __name__ == "__main__":
    owned_job_required()
    title_slots = sys.argv[1:2] == ["--title-slots"]
    tavern = {"--tavern": "talk", "--tavern-services": "services", "--tavern-quit": "quit",
              "--tavern-late": "late", "--tavern-slot-phases": "slot-phases"}.get(sys.argv[1])
    settings = sys.argv[1:2] == ["--settings"]
    information = sys.argv[1:2] == ["--information"]
    inventory_command = sys.argv[1][2:] if sys.argv[1] in ("--discard", "--equip", "--give", "--unit-inspect", "--unit-exclusions", "--overview") else None
    arguments = sys.argv[2 if title_slots or tavern or inventory_command or settings or information else 1:]
    next_cue = Path(arguments.pop()).resolve(strict=True) if tavern == "quit" else None
    run(*(Path(value).resolve() for value in arguments), title_slots=title_slots, tavern=tavern, next_cue=next_cue,
        inventory_command=inventory_command, settings=settings, information=information)
