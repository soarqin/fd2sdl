"""用第 13 回合存档在原版打出最后一击，记录第 17 关的普通或隐藏胜利对白。"""
from functools import partial
from hashlib import sha256
import json
from pathlib import Path
import re
import sys
import time

from PIL import Image

from fdps_dosbox_recording import record_game, save_from_field
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps_record_chapter_disc import glyph_pixels, swap_disc
from fdps_record_dialogue_pages import (fragment_pages, record_key, record_response, record_victory_script,
                                        record_village_chapter, script_masks)
from fdps_window_support import capture_series, reference_entries


def record_handoff(controls, save, evidence, report, states, install, ink, fixture, special):
    masks = script_masks(install, "ICON18.DAT", 18)
    assert len(masks) == 6
    field = install / "FIELD.VFS"
    common = dict(iter_resources(field, ".TXT"))["FIELD.VFS/FDETXT00.TXT"]
    font = dict(iter_resources(field, ".FON"))["FIELD.VFS/FDETXT.FON"]
    notice = glyph_pixels(font, next(fragment_pages(common, 547)), 131)
    ack = glyph_pixels(font, next(fragment_pages(common, 554)), 150)
    record_village_chapter(controls, evidence, report, states, install, ink, masks)
    collect = partial(record_response, evidence, states)
    key = partial(record_key, controls)

    def prompt(im):
        return all(im.getpixel(p) == ink for p in notice)

    def accepted(im):
        return all(im.getpixel(p) == ink for p in ack)

    cap = report["captures"].setdefault("notice", {})
    # 原版直接写出最后的文字后停在按键等待；单独收取这次显存更新。
    with capture_series(controls, "notice", cap, size=(640, 400), max_ms=45000, interval_ms=1,
                        frame_limit=2000) as folder, (folder / "frames.jsonl").open("rb") as index:
        collect("prompt", folder, index, key("ENTER", cap), lambda im: prompt(im) and not accepted(im), 0)
    # sub_30CC0 每次确认都重画战场，小像和光标在提示框后保持当时的姿态。
    for attempt in range(8):
        batch = f"wrong-disc-{attempt}"
        cap = report["captures"].setdefault(batch, {})
        with capture_series(controls, batch, cap, size=(640, 400), max_ms=55000, interval_ms=1,
                            frame_limit=2500) as folder, (folder / "frames.jsonl").open("rb") as index:
            time.sleep(.19 * attempt)
            first = collect(f"ack-{attempt}", folder, index, key("ESC", cap), accepted, 0)
            collect(f"retry-{attempt}", folder, index, first + 1, lambda im: prompt(im) and not accepted(im), 0)
        states.setdefault("ack", {}).update(states.pop(f"ack-{attempt}"))
        states.setdefault("retry", {}).update(states.pop(f"retry-{attempt}"))
    cap = report["captures"].setdefault("swap", {})
    with capture_series(controls, "swap", cap, size=(640, 400), max_ms=120000, interval_ms=1,
                        frame_limit=3200) as folder, (folder / "frames.jsonl").open("rb") as index:
        report["swap"] = swap_disc(controls.process, int(cap["ready"]["hwnd"], 16))
        first = collect("retry-ack", folder, index, key("ENTER", cap), accepted, 0)
        closed = collect("closed", folder, index, first + 1, lambda im: not accepted(im) and not prompt(im), 0)
        collect("field", folder, index, closed + 3500, lambda im: not accepted(im) and not prompt(im), 4500)
        after = key("LEFT", cap)
        collect("field-left", folder, index, after + 500, lambda im: not prompt(im), 3200)
    assert set(states["field"]).isdisjoint(states["field-left"])
    save_from_field(controls, save, fixture)
    plain = decode_save(save)
    assert plain[0x30c3:0x30ca] == bytes((1, 54, 18, 6, 5, 10, 6)) and plain[0x30cc] == 13
    assert plain[0x312b:0x59a3] == decode_save(fixture)[0x312b:0x59a3]
    assert (219 in [plain[i + 1] for i in range(0x12ad, 0x12bd, 2) if not plain[i] & 0x80]) == special
    (evidence / "stage18.SAV").write_bytes(save.read_bytes())
    trace = (controls.artifacts / "dosbox.log").read_text(encoding="utf-8", errors="replace")
    parts = trace.split("Drive I: disk 2 of 2 now active")
    report["tracks"] = [[int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", part)] for part in parts]
    assert report["tracks"] == [[2, 10, 4, 3, 4], [7]], report["tracks"]


def run(driver, emulator, install, cd1, opening, turn13, fixture, output, next_cue=None):
    source = turn13 / "dos/FDE.SAV"
    original = json.loads((turn13 / "report.json").read_bytes())
    assert original["passed"] and original["restored_cursor"]["observed"] == [26, 6]
    assert sha256(source.read_bytes()).hexdigest() == original["fixture"]["sha256"]
    checksum = sha256(fixture.read_bytes()).hexdigest()
    script, page_count = {
        "772ac8faa10244322084311a0690b317897d4ad66c4240e853dc34f24509e3a4": ("WIN17.DAT", 19),
        "c7b37c85ca73139d64a540b815859dab975d7f3af6f6bf4f035029886388d91f": ("WIN17-1.DAT", 26),
    }[checksum]
    plain = decode_save(fixture)
    assert plain[0x30c3:0x30c6] == bytes((13, 60, 17))
    actors = [plain[at:at + 80] for at in range(0x12a3, 0x12a3 + 60 * 80, 80)]
    assert [slot for slot, actor in enumerate(actors) if actor[6] == 0 and not (actor[5] & 1)] == [57]
    assert actors[9][:2] == bytes((11, 10)) and actors[57][:2] == bytes((8, 6))
    assert int.from_bytes(actors[57][64:66], "little") == 338
    title, field = (turn13 / name for name in ("title-wgc.png", "event-trigger-field-0-wgc.png"))
    inputs = reference_entries(turn13, (turn13 / "report.json", source, title, field))
    inputs.extend(((fixture, fact(fixture)), *reference_entries(opening, (opening / "recording.json",))))
    masks = script_masks(install, script, 17)
    assert len(masks) == page_count
    palette = dict(iter_resources(install / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    ink = tuple((v << 2) | (v >> 4) for v in palette[624:627])

    def capture(controls, save, evidence, report):
        states = {}
        report.update(victory_script=script, responses=[], attack={"unit": 9, "target": 57})
        with Image.open(title) as image:
            expected = image.convert("RGB")
        assert controls.wait(expected, startup=True, timeout=45).tobytes() == expected.tobytes()
        with Image.open(field) as image:
            expected = image.convert("RGB")
        # 旧取样的战场比刚恢复操作时暗一级。只用地形栏字形和石地图块辨认导航起点，保留完整原帧。
        field_marks = []
        for box, old_color in (((8, 142, 42, 154), (130, 158, 199)),
                               ((8, 182, 42, 194), (130, 158, 199)),
                               ((218, 109, 243, 142), (4, 32, 73))):
            pattern = [pixel == old_color for pixel in expected.crop(box).getdata()]
            assert pattern.count(True) >= 30
            field_marks.append((box, pattern.index(True), pattern))

        def field_ready(frame):
            for box, sample, pattern in field_marks:
                pixels = list(frame.crop(box).getdata())
                if [pixel == pixels[sample] for pixel in pixels] != pattern:
                    return False
            return True
        for key in ("DOWN", "DOWN", "ENTER"):
            controls.key(key)
        time.sleep(5)
        deadline = time.monotonic() + 22
        while time.monotonic() < deadline:
            frame = controls.frame()
            if field_ready(frame):
                break
            time.sleep(.08)
        else:
            raise AssertionError(("stage 17 field did not return", controls.artifacts))
        x, y = original["restored_cursor"]["observed"]
        actor_x, actor_y = actors[9][:2]
        steps = ["LEFT"] * (x - actor_x) + ["DOWN"] * (actor_y - y)
        record_victory_script(controls, evidence, report, states, script, masks, ink, steps, target_phases=bool(next_cue))
        assert len(report["responses"]) == page_count and save.read_bytes() == fixture.read_bytes()
        if next_cue:
            record_handoff(controls, save, evidence, report, states, install, ink, fixture, page_count == 26)
        return states

    record_game(driver, emulator, install, cd1, opening, output, fixture, inputs, disc=1, cycles=20000,
                case="stage17-handoff" if next_cue else "stage17-victory-dialogue", capture=capture, receipt="recording.json",
                next_cue=next_cue, saved_evidence="stage18.SAV" if next_cue else None)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
