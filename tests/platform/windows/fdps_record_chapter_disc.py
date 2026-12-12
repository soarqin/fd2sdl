"""Record the stage-1 manual-slot chapter and CD2 to CD1 handoff from FDPS.EXE."""
import ctypes
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import unpack_from
import sys
import time

from PIL import Image

from fdps_dosbox_recording import record_game
from fdps_record_dialogue_pages import captured_frames, fragment_pages, keep_frame
from fdps_record_save_menu import menu_labels
from fdps_window_support import capture_series, match_recorded_frame, reference_entries
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from run_background_input_check import require_owned_window, winapi


def swap_disc(process, hwnd):
    user, w = winapi()
    require_owned_window(user, w, hwnd, process.pid)
    for name, result, args in (
        ("GetMenu", w.HMENU, [w.HWND]), ("GetSubMenu", w.HMENU, [w.HMENU, ctypes.c_int]),
        ("GetMenuItemCount", ctypes.c_int, [w.HMENU]),
        ("GetMenuStringW", ctypes.c_int, [w.HMENU, w.UINT, w.LPWSTR, ctypes.c_int, w.UINT]),
        ("GetMenuItemID", w.UINT, [w.HMENU, ctypes.c_int]), ("GetMenuState", w.UINT, [w.HMENU, w.UINT, w.UINT]),
    ):
        fn = getattr(user, name)
        fn.argtypes, fn.restype = args, result

    def commands(menu, parents):
        for i in range(user.GetMenuItemCount(menu)):
            label = ctypes.create_unicode_buffer(255)
            if not user.GetMenuStringW(menu, i, label, len(label), 0x400):
                continue
            path = [*parents, label.value.split("\t")[0].replace("&", "").strip()]
            child = user.GetSubMenu(menu, i)
            if child:
                yield from commands(child, path)
            elif path[-1].lower().startswith("swap cd") and not user.GetMenuState(menu, i, 0x400) & 3:
                yield path, user.GetMenuItemID(menu, i)

    (path, command), = commands(user.GetMenu(hwnd), [])
    assert 0 < command <= 0xffff and process.poll() is None
    require_owned_window(user, w, hwnd, process.pid)
    assert user.PostMessageW(hwnd, 0x0111, command, 0)
    return {"pid": process.pid, "hwnd": hex(hwnd), "menu": path, "command": command, "posted": True}


def glyph_pixels(font, words, y, *, x=138):
    points = []
    for i, word in enumerate(words):
        if word == 0xfffe:
            break
        for row in range(16):
            bits = unpack_from(">H", font, 32 * word + 2 * row)[0]
            points.extend((x + 16 * i + col, y + row) for col in range(16) if bits & (0x8000 >> col))
    assert len(points) > 30
    return points


def run(driver, emulator, install, cd2, cd1, saved_round, slots, output):
    fixture = saved_round / "round3.SAV"
    title = saved_round / "title-wgc.png"
    board = json.loads((slots / "report.json").read_bytes())
    assert board["passed"] and board["case"] == "title-manual-slots"
    assert sha256(fixture.read_bytes()).hexdigest() == board["fixture"]["sha256"]
    inputs = reference_entries(saved_round, (fixture, title, saved_round / "report.json"))
    inputs += reference_entries(slots, [slots / "report.json", *(slots / f for g in board["states"].values() for f in g.values())])
    misc, field = install / "MISC.VFS", install / "FIELD.VFS"
    palette = dict(iter_resources(misc, ".PAL"))["MISC.VFS/FDE.PAL"]
    command = dict(iter_resources(misc, ".CEL"))["MISC.VFS/COMMAND.CEL"]
    ink = tuple((v << 2) | (v >> 4) for v in palette[624:627])
    font = dict(iter_resources(field, ".FON"))["FIELD.VFS/FDETXT.FON"]
    texts = dict(iter_resources(field, ".TXT"))
    pages = [(fragment, page, glyph_pixels(font, words, 131)) for fragment in range(9, 14)
             for page, words in enumerate(fragment_pages(texts["FIELD.VFS/FDETXT02.TXT"], fragment), 1)]
    assert len(pages) == 12 and len({tuple(p) for _, _, p in pages}) == 12
    common = texts["FIELD.VFS/FDETXT00.TXT"]
    prompt = glyph_pixels(font, next(fragment_pages(common, 546)), 131)
    ack = glyph_pixels(font, next(fragment_pages(common, 554)), 150)

    def capture(controls, save, evidence, report):
        states = {}
        report["dialogue"] = []
        with Image.open(title) as image:
            expected = image.convert("RGB")
        assert controls.wait(expected, startup=True, timeout=45).tobytes() == expected.tobytes()
        controls.key("DOWN")

        def series(name, seconds, interval_ms=48):
            return capture_series(controls, name, report["captures"].setdefault(name, {}), size=(640, 400),
                                  interval_ms=interval_ms, max_ms=seconds * 1000, frame_limit=3000)

        def send(key, name):
            controls.key(key, fast=True)
            delivery = controls.trace[-1]["delivery"]
            assert int(delivery["hwnd"], 16) == int(report["captures"][name]["ready"]["hwnd"], 16)
            return delivery["down_tick_ms"]

        def has_ink(image, points):
            return all(image.getpixel(pos) == ink for pos in points)

        def collect(name, folder, index, after, matches, hold_ms=0, timeout=35):
            begin = None
            for row, full, logical in captured_frames(folder, index, after, time.monotonic() + timeout):
                if not matches(logical):
                    continue
                if begin is None:
                    begin = row["arrival_tick_ms"]
                keep_frame(states.setdefault(name, {}), folder, row, full, evidence, name)
                if row["arrival_tick_ms"] >= begin + hold_ms:
                    print(name, len(states[name]), flush=True)
                    return row
            raise AssertionError((name, "missing original response", controls.artifacts))

        with series("load", 45) as folder:
            for group, key in (("slot-1", "ENTER"), ("slot-3", "UP"), ("village-ready", "ENTER")):
                match_recorded_frame(folder, send(key, "load"), board["states"][group], slots)
        with series("chapter", 120) as folder, (folder / "frames.jsonl").open("rb") as index:
            for fragment, page, points in pages:
                name = f"dialogue-{fragment}-{page}"
                row = collect(name, folder, index, send("ENTER", "chapter"), lambda img: has_ink(img, points),
                              hold_ms=480)
                report["dialogue"].append({"fragment": fragment, "page": page, "frame": row["file"]})
        with series("notice", 45, 1) as folder, (folder / "frames.jsonl").open("rb") as index:
            collect("cd1-prompt", folder, index, send("ENTER", "notice"),
                    lambda img: has_ink(img, prompt) and not has_ink(img, ack))
        with series("retry", 65, 1) as folder, (folder / "frames.jsonl").open("rb") as index:
            key = send("ESC", "retry")
            first = collect("cd1-ack", folder, index, key, lambda img: has_ink(img, ack))
            collect("cd1-retry", folder, index, first["arrival_tick_ms"] + 1,
                    lambda img: has_ink(img, prompt) and not has_ink(img, ack))
        # sub_20820 freezes the actors at the time of the closing map redraw. Each retry
        # records one original combination of walking poses, shadows and the cursor.
        for retry in range(1, 9):
            series_name = f"retry-{retry}"
            with series(series_name, 45, 1) as folder, (folder / "frames.jsonl").open("rb") as index:
                first = collect(f"ack-{retry}", folder, index, send("ESC", series_name), lambda img: has_ink(img, ack))
                collect(f"notice-{retry}", folder, index, first["arrival_tick_ms"] + 1,
                        lambda img: has_ink(img, prompt) and not has_ink(img, ack))
        with series("switch", 70, 1) as folder, (folder / "frames.jsonl").open("rb") as index:
            report["swap"] = swap_disc(controls.process, int(report["captures"]["switch"]["ready"]["hwnd"], 16))
            first = collect("cd1-retry-ack", folder, index, send("ENTER", "switch"), lambda img: has_ink(img, ack))
            # sub_20820 closes the panel over the map. Sample the field after the closing slides.
            closed = collect("closed", folder, index, first["arrival_tick_ms"] + 1,
                             lambda img: not has_ink(img, ack) and not has_ink(img, prompt))
            collect("field", folder, index, closed["arrival_tick_ms"] + 1500,
                    lambda img: not has_ink(img, ack) and not has_ink(img, prompt), hold_ms=5300)
            right = send("RIGHT", "switch")
            assert len(states["field"]) > 1
            collect("field-right", folder, index, right + 450,
                    lambda img: not has_ink(img, prompt), hold_ms=5300)
            assert set(states["field"]).isdisjoint(states["field-right"])
            # The cursor moves one 24-pixel cell to the right of the leader, onto empty ground.
            field_menu = menu_labels(command, palette, (22, 11, 12, 19), origin=(148, 76))
            collect("field-menu", folder, index, send("ENTER", "switch"), field_menu, hold_ms=2600)
        for retry in range(1, 9):
            states["cd1-retry"].update(states.pop(f"notice-{retry}"))
            states["cd1-retry-ack"].update(states.pop(f"ack-{retry}"))
        trace = (controls.artifacts / "dosbox.log").read_text(encoding="utf-8", errors="replace")
        drives = trace.split("Drive I: disk 2 of 2 now active")
        assert len(drives) == 2
        report["tracks"] = [[int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", part)] for part in drives]
        assert report["tracks"] == [[2, 3, 5], [14]], report["tracks"]
        return states

    record_game(driver, emulator, install, cd2, saved_round, output, fixture, inputs, disc=2, cycles=60000,
                case="manual-chapter-disc", next_cue=cd1, capture=capture)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
