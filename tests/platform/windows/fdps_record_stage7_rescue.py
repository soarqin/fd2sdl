"""记录第 7 关最后一名友军撤离、赠送物品、胜利对白和第 8 关首回合。"""
import argparse
import json
from pathlib import Path
import re
import time

from PIL import Image

from fdps_dosbox_recording import read_field_snapshot, record_game, save_from_field
from fd2_app_mix_capture import fact
from fd2_dosbox_snapshot import OwnedRPC
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps.index_inputs import iter_resources
from fdps_record_dialogue_pages import (glyph_masks, record_key, record_response, record_village_chapter,
                                        captured_frames, keep_frame, script_masks, terrain_hud_unit, text_mask)
from fdps_reference_first_victory_window import reference_frames
from fdps_window_support import capture_series, reference_entries


def run(driver, emulator, install, cue, reference, fixture, output, scene_actors=False):
    arrival = reference / "arrival-event-13"
    native = json.loads((arrival / "report.json").read_bytes())
    assert native["passed"] and native["event"]["code"] == 13 and native["fixture"]["mover"] == 15
    frames = reference_frames(arrival, native)
    restored = arrival / "map07-arrival-field-0-wgc.png"
    sources = reference_entries(arrival, [arrival / "report.json", arrival / "dos/FDE.SAV", restored, *frames.values()])
    assert [r["key"] for r in native["inputs"]][5:10] == ["RIGHT", "ENTER", "LEFT", "ENTER", "ENTER"]
    seed = decode_save(fixture)
    fixture_id = fact(fixture)
    assert fixture_id["sha256"] == "b7d9b53708d7d9842493ac5036f3e1f1d239885c94d6b5ce5883811a7934e98c"
    assert seed[0x30c3:0x30c6] == bytes((3, 20, 7)) and seed[0x30a3 + 17] == 3
    sources.append((fixture, fixture_id))
    opening = reference / "empty-new-game"
    sources.extend(reference_entries(opening, [opening / "recording.json"]))
    next_field = reference / "turn-event-14/trigger-field-1-wgc.png"
    sources.extend(reference_entries(next_field.parent, [next_field]))
    with Image.open(frames["title"]) as image:
        title = image.convert("RGB")
    with Image.open(restored) as image:
        initial_terrain = image.convert("RGB").crop((5, 142, 48, 154)).tobytes()
        rock = image.convert("RGB").crop((62, 37, 100, 74)).tobytes()
    with Image.open(frames["map07-arrival-field"]) as image:
        terrain = image.convert("RGB").crop((5, 142, 48, 154)).tobytes()
    assert terrain != initial_terrain
    with Image.open(frames["map07-arrival-confirm"]) as image:
        question = image.convert("RGB").crop((136, 129, 257, 150)).tobytes()
    with Image.open(next_field) as image:
        hud = image.convert("RGB")
    field_label = hud.crop((5, 142, 48, 154)).tobytes()
    assert terrain_hud_unit(hud, field_label, False)
    palette = dict(iter_resources(install / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    ink = tuple((v << 2) | (v >> 4) for v in palette[624:627])
    font = dict(iter_resources(install / "FIELD.VFS", ".FON"))["FIELD.VFS/FDETXT.FON"]
    table = dict(iter_resources(install / "FIELD.VFS", ".TXT"))["FIELD.VFS/FDETXT08.TXT"]
    event = {n: list(glyph_masks(table, font, n)) for n in (28, 32, 35)}
    assert [len(pages) for pages in event.values()] == [1, 1, 2]
    with Image.open(frames["arrival-first-page"]) as image:
        assert text_mask(image.convert("RGB"), ink) == event[28][0]
    victory = script_masks(install, "WIN07.DAT", 7)
    chapter = script_masks(install, "ICON08.DAT", 8)
    assert (len(victory), len(chapter)) == (11, 29)

    def capture(controls, save, evidence, report):
        states = {}
        assert controls.wait(title, startup=True, timeout=45).tobytes() == title.tobytes()
        cap = report["captures"].setdefault("march", {})
        with capture_series(controls, "march", cap, size=(640, 400), max_ms=90000, interval_ms=30,
                            frame_limit=2900) as folder, (folder / "frames.jsonl").open("rb") as index:
            for key in ("DOWN", "DOWN"):
                controls.key(key)
            start = record_key(controls, "ENTER", cap)
            record_response(evidence, states, "restored", folder, index, start + 1500,
                            lambda im: im.crop((62, 37, 100, 74)).tobytes() == rock
                            and im.crop((5, 142, 48, 154)).tobytes() == initial_terrain, 1100)
            record_response(evidence, states, "field", folder, index, record_key(controls, "RIGHT", cap) + 400,
                            lambda im: im.crop((5, 142, 48, 154)).tobytes() == terrain, 1500)
            for key in ("ENTER", "LEFT"):
                controls.key(key)
                time.sleep(.25)
            record_response(evidence, states, "march-question", folder, index, record_key(controls, "ENTER", cap),
                            lambda im: im.crop((136, 129, 257, 150)).tobytes() == question, 1300)
            for fragment, pages in event.items():
                for page, mask in enumerate(pages, 1):
                    record_response(evidence, states, f"event-{fragment}-{page}", folder, index,
                                    record_key(controls, "ENTER", cap), lambda im: text_mask(im, ink) == mask, 1200)
                if fragment == 35:
                    actors, state = read_field_snapshot(rpc, install, controls.artifacts, "rescue", 7, 20)
                    assert state["map_state"][17] == 4 and state["result"] == 0
                    mover, recipient = actors[15 * 80:16 * 80], actors[19 * 80:20 * 80]
                    assert mover[:2] == bytes((23, 5)) and mover[5] & 1 and recipient[8] == 2
                    bag = seed[0x12a3 + 19 * 80 + 10:0x12a3 + 19 * 80 + 26]
                    assert bag[4:6] == bytes((0x80, 255)) and recipient[10:26] == bag[:4] + bytes((0, 221)) + bag[6:]
                    (evidence / "RESCUE-ACTORS.BIN").write_bytes(actors)
                    report["rescue"] = dict(state, mover=15, recipient=19, item=221, units="RESCUE-ACTORS.BIN")
                print(f"stage 7 original fragment {fragment} verified", flush=True)
        cap = report["captures"].setdefault("victory", {})
        with capture_series(controls, "victory", cap, size=(640, 400), max_ms=90000, interval_ms=30,
                            frame_limit=2900) as folder, (folder / "frames.jsonl").open("rb") as index:
            for page, mask in enumerate(victory, 1):
                start = record_key(controls, "ENTER", cap)
                record_response(evidence, states, f"victory-{page}", folder, index, start, lambda im: text_mask(im, ink) == mask, 1200)
                if page == 1:
                    transition = report["victory_transition"] = {}
                    with (folder / "frames.jsonl").open("rb") as timeline:
                        for row, full, image in captured_frames(folder, timeline, start, time.monotonic() + 15):
                            if text_mask(image, ink) == mask:
                                break
                            keep_frame(transition, folder, row, full, evidence, "before-victory")
                    assert transition
        report["victory_script"] = "WIN07.DAT"
        if scene_actors:
            # ICON08 第 11 页是 MAP55 第一段对白，当前仅部署模板 0 和 2。
            record_village_chapter(controls, evidence, report, states, install, ink, chapter[:11])
            actors, state = read_field_snapshot(rpc, install, controls.artifacts, "map55", 55, 2)
            assert list(actors[8::80]) == [8, 155]
            path = evidence / "MAP55-ACTORS.BIN"
            path.write_bytes(actors)
            report["scene_actors"] = dict(state, map=55, page=11, fragment=9, capture=path.name, sha256=fact(path)["sha256"])
            return states
        record_village_chapter(controls, evidence, report, states, install, ink, chapter, pages_per_capture=20)
        cap = report["captures"].setdefault("stage8", {})
        with capture_series(controls, "stage8", cap, size=(640, 400), max_ms=60000, interval_ms=30,
                            frame_limit=1900) as folder, (folder / "frames.jsonl").open("rb") as index:
            record_response(evidence, states, "next-field", folder, index, record_key(controls, "ENTER", cap) + 6000,
                            lambda im: terrain_hud_unit(im, field_label, True), 2300)
            record_response(evidence, states, "next-field-right", folder, index, record_key(controls, "RIGHT", cap) + 500,
                            lambda im: terrain_hud_unit(im, field_label, False), 2300)
        assert set(states["next-field"]).isdisjoint(states["next-field-right"])
        save_from_field(controls, save, fixture)
        result = decode_save(save)
        assert (result[0x30c3], result[0x30c5], result[0x30cc]) == (1, 8, seed[0x30cc] + 2)
        assert [result[0x8a3 + 80 * i + 8] for i in range(seed[0x30cc], result[0x30cc])] == [8, 9]
        assert result[0x30c8:0x30ca] == bytes((4, 18)) and result[0x312b:0x59a3] == seed[0x312b:0x59a3]
        report["next_field"] = {"stage": 8, "turn": 1, "units": result[0x30c4], "roster": result[0x30cc],
                                "cursor": list(result[0x30c8:0x30ca]), "funds": int.from_bytes(result[0x30cd:0x30d1], "little")}
        (evidence / "stage8.SAV").write_bytes(save.read_bytes())
        log = (controls.artifacts / "dosbox.log").read_text(encoding="utf-8", errors="replace")
        report["all_tracks"] = [int(n) for n in re.findall(r"CDROM: Playing track # (\d+)", log)]
        assert report["all_tracks"][:2] == [2, 15]
        return states

    with OwnedRPC({}) as rpc:
        record_game(driver, emulator, install, cue, opening, output, fixture, sources, disc=1, cycles=20000,
                    case="stage7-scene55" if scene_actors else "stage7-rescue", capture=capture, receipt="recording.json",
                    saved_evidence=None if scene_actors else "stage8.SAV", rpc=rpc)


if __name__ == "__main__":
    owned_job_required()
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("driver", "emulator", "install", "cue", "reference", "fixture", "output"):
        parser.add_argument(name, type=lambda value: Path(value).resolve())
    parser.add_argument("--scene-actors", action="store_true", help="在 ICON08 第 11 页读取地图 55 的过场单位")
    run(**vars(parser.parse_args()))
