"""用同一个手工槽实跑教堂的队员资料和物品转交。"""
from pathlib import Path
from struct import pack_into, unpack_from
from tempfile import TemporaryDirectory
from hashlib import sha256
import json
import sys
import time

from PIL import Image
from launcher_windows_test import ROOT
from fd2_g2_battle_oracle import crypt
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_reference_cel import cel_frame

SLOT, STRIDE, META = 0x312b, 2600, 2560
# 同一名领队的四个 RANKUP 槽。把低优先级道具放前面，重复的高优先级道具中间保留药草。
PROMOTIONS = {"growth": (0, ()), "rank219": (3, (225,224,219,180,219)),
              "rank224": (1, (225,224)), "rank225": (2, (225,180,225)),
              "rankgap": (2, (180,225,180,225,180,219))}
VILLAGE_CASES = {"church":"village-church-services", "equip":"village-shop-equip",
                 "secret":"village-hidden-keys", "trade":"village-shop-trade", "ranks":"village-church-no-ranks",
                 "decline":"village-church-decline", **{kind:"village-church-"+kind for kind in PROMOTIONS}}
WRITTEN_CASES = {"church", "equip", "trade", "decline", *PROMOTIONS}


def village_fixture(source, kind):
    if kind == "ranks":
        return source.read_bytes()
    if kind == "secret":
        from fdps_reference_shop_equip import secret_fixture
        return secret_fixture(source)
    raw = bytearray(decode_save(source))
    third = SLOT + 2 * STRIDE
    assert raw[third+META:third+META+2] == bytes((1, 1))
    if kind in PROMOTIONS or kind == "decline":
        assert raw[third+33] == 4
        raw[third+33] = 20
        for i, item in enumerate(PROMOTIONS.get(kind, (0, ()))[1]):
            offset = third + 14 + 2*i
            assert raw[offset:offset+2] == bytes((0,180))
            raw[offset+1] = item
        if kind == "rankgap":
            raw[third+14] = 128
        pack_into("<I", raw, len(raw)-4, sum(raw[:-4]))
        return crypt(raw)
    raw[third+80:third+160] = raw[SLOT+80:SLOT+160]
    raw[third+META+1] = 2
    if kind == "equip":
        raw[third+14:third+26] = bytes((0,3, 0,26, 0,116, 0,180, 128,180, 128,180))
    elif kind == "church":
        raw[third+26:third+31] = bytes((255, 1, 0, 0, 0))
        raw[third+106:third+111] = bytes(5)
    else:
        assert kind == "trade"
        pack_into("<I", raw, third+META+2, 29)
    for offset in range(third+90, third+106, 2):
        raw[offset] = 128
    pack_into("<I", raw, len(raw)-4, sum(raw[:-4]))
    return crypt(raw)


def check_transfer(fixture, written):
    old, new = decode_save(fixture), decode_save(written)
    third = SLOT + 2 * STRIDE
    def items(data, unit):
        return [data[p+1] for p in range(unit+10, unit+26, 2) if not data[p] & 128]
    sender, recipient = items(old, third), items(old, third+80)
    assert sender[-1] == 180 and not recipient
    assert items(new, SLOT) == sender[:-1] and items(new, SLOT+80) == [180]
    assert new[SLOT+META:SLOT+META+10] == old[third+META:third+META+10]
    assert new[:SLOT] == old[:SLOT] and new[SLOT+2570:-4] == old[SLOT+2570:-4]
    return {"item": 180, "sender": 0, "recipient": 1, "funds": unpack_from("<I", new, SLOT+META+2)[0]}


def check_growth_pages(controls, recording, install, report, old_icon):
    from fdps.index_inputs import iter_resources
    from fdps_record_chapter_disc import glyph_pixels
    from fdps_record_dialogue_pages import captured_frames, fragment_pages
    from fdps_window_support import capture_series, reference_entries
    from original_resources import verify

    records = [recording / ("PROMOTION-" + part + "-MEMBERS.BIN") for part in ("AFTER-FILM", "DONE")]
    verify(reference_entries(recording, records))
    before, after = [p.read_bytes() for p in records]
    def gain(offset):
        return unpack_from("<h", after, offset)[0] - unpack_from("<h", before, offset)[0]
    gains = [0, after[59]-before[59], gain(55), gain(57), gain(62), gain(66), gain(70)]
    font = dict(iter_resources(install / "FIELD.VFS", ".FON"))["FIELD.VFS/FDETXT.FON"]
    table = dict(iter_resources(install / "FIELD.VFS", ".TXT"))["FIELD.VFS/FDETXT00.TXT"]
    dac = dict(iter_resources(install / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    ink = tuple(v << 2 | v >> 4 for v in dac[624:627])
    names = {0xfffc: next(fragment_pages(table, old_icon+1)), 0xfffb: next(fragment_pages(table, after[32]+161))}
    for page, fragments in enumerate(((534,535), (536,537,538), (539,540))):
        points = []
        for row, fragment in enumerate(fragments):
            digits = [int(digit) for digit in str(gains[fragment-534])]
            words = [g for word in next(fragment_pages(table, fragment)) for g in
                     (digits if word == 0xfffa else names.get(word, (word,)))]
            points.extend(glyph_pixels(font, words, 131 + 19 * row, x=20))
        name = f"growth-{page+1}"
        receipt = report.setdefault("growth_pages", {})[name] = {}
        with capture_series(controls, name, receipt, size=(640,400), interval_ms=30, max_ms=9000, frame_limit=320) as folder:
            start = 0
            if page:
                controls.key("A" if page == 1 else "SPACE", fast=True)
                start = controls.trace[-1]["delivery"]["down_tick_ms"]
            found = None
            with (folder / "frames.jsonl").open("rb") as index:
                for frame, _, screen in captured_frames(folder, index, start, time.monotonic()+6):
                    if all(screen.getpixel(xy) == ink for xy in points):
                        found = frame["file"]
                        break
            assert found, (name, fragments, gains)
            receipt["matched"] = found
        for frame in folder.glob("frame*.png"):
            if frame.name != found and frame.resolve(strict=True).parent == folder:
                frame.unlink()
    report["promotion_gains"] = gains[1:]


# 各次按键在独立的原版及 SDL 进程里执行。最后到酒馆写盘，核对整份存档。
ROUTE = [
    ("church-sign", "RIGHT", "FDPS village selection=2", "sign"),
    ("church-greeting", "ENTER", "FDPS church CHURCH.CEL selection=0", "commands"),
    ("inspect-command", "LEFT", "FDPS shop command selection=3", "commands"),
    ("inspect-roster", "ENTER", "FDPS shop inspect roster", "roster"),
    ("inspect-items", "ENTER", "FDPS shop inspect inventory member=0", "items"),
    ("inspect-first-spells", "RIGHT", "FDPS shop inspect spells member=0 first=0", "spells"),
    ("inspect-last-spell", "ESC", "FDPS shop inspect spells member=0 first=8", "last-spell"),
    ("inspect-back", "SPACE", "FDPS shop inspect roster", "roster"),
    ("inspect-second", "RIGHT", "FDPS shop member selection=1", "roster"),
    ("inspect-empty", "ENTER", "FDPS shop inspect inventory member=1", "empty"),
    ("no-spells-back", "ESC", "FDPS shop inspect roster", "roster"),
    ("inspect-done", "ESC", "FDPS shop commands restored selection=3", "commands"),
    ("transfer-command", "LEFT", "FDPS shop command selection=2", "commands"),
    ("transfer-roster", "ENTER", "FDPS shop transfer roster", "roster"),
    ("transfer-sender", "LEFT", "FDPS shop member selection=0", "roster"),
    ("transfer-items", "ENTER", "FDPS shop transfer inventory member=0 slot=0", "items"),
    ("transfer-cancel", "ESC", "FDPS shop transfer roster", "roster"),
    ("reopen-items", "ENTER", "FDPS shop transfer inventory member=0 slot=0", "items"),
    ("last-item", "UP", "FDPS shop transfer inventory member=0 slot=7", "items"),
    ("give-question", "ENTER", "FDPS shop transfer question", "prompt"),
    ("choose-recipient", None, "FDPS shop transfer recipient=0", "roster"),
    ("second-recipient", "RIGHT", "FDPS shop transfer recipient=1", "roster"),
    ("transferred", "ENTER", "FDPS shop transferred item=180 from=0 to=1", "roster"),
    ("transfer-done", "ESC", "FDPS shop returned selection=2", "commands"),
    ("church-exit", "ESC", "FDPS village VILLAGE.CEL selection=2", "sign"),
    ("tavern-return", "LEFT", "FDPS village selection=1", "tavern"),
    ("tavern-greeting", "ENTER", "FDPS tavern BARSHOP.CEL selection=0", "greeting"),
    ("save-command", "RIGHT", "FDPS shop command selection=1", "greeting"),
    ("save-slots", "ENTER", "FDPS interlude SAVE.CEL stage=1 selection=0", "save"),
    ("slot-1-written", "ENTER", "FDPS interlude saved stage=1 slot=1", "save"),
    ("return-from-save", "ESC", "FDPS shop commands restored selection=1", "returning"),
]

NO_RANKS = [
    ("church-sign", "RIGHT", "FDPS village selection=2", "sign", "BEEP"),
    ("church-greeting", "ENTER", "FDPS church CHURCH.CEL selection=0", "commands", None),
    ("promotion-command", "RIGHT", "FDPS shop command selection=1", "commands", "BEEP"),
    ("nobody-ready", "ENTER", "FDPS shop notice fragment=532", "prompt", None),
    ("promotion-timeout", None, "FDPS shop commands restored selection=1", "commands", None),
    ("ask-again", "ENTER", "FDPS shop notice fragment=532", "prompt", None),
    ("promotion-key-return", "A", "FDPS shop commands restored selection=1", "commands", None),
    ("church-exit", "ESC", "FDPS village VILLAGE.CEL selection=2", "sign", None),
]


def shop_art(images, rgb, matches):
    def art(name, frame, origin, coords):
        img = cel_frame(images["MISC/" + name + ".CEL"], frame)
        pts = [((origin[0]+x, origin[1]+y), rgb(img.getpixel((x, y)))) for x, y in coords
               if x < img.width and y < img.height and 16 <= img.getpixel((x, y)) < 224]
        assert len(pts) >= 4, (name, frame)
        return lambda screen: matches(screen, pts)

    return art


def grid(width, height, dx, dy):
    return [(x, y) for x in range(0, width, dx) for y in range(0, height, dy)]


def record_church(collect, images, rgb, landscape, matches, village_tavern, greeting, returning, picker, prompt, route=ROUTE):
    art = shop_art(images, rgb, matches)

    sign = art("CANBAN", 2, (3, 174), grid(72, 24, 3, 3))
    church = art("CHURCH", 0, (0, 0), grid(320, 96, 11, 13))
    roster = art("COMMAND", 42, (12, 147), [(x,y) for x in range(0,25,2) for y in (9,10,11,12)])
    command = art("COMMAND", 36, (195, 106), grid(24, 24, 2, 2))
    status = art("STATUS", 0, (0, 0), [(x,y) for x in (16,17,146,149,150,303,304) for y in range(46,194,3)])
    item = art("COMMAND", 33, (155, 56), grid(24, 24, 2, 2))
    spell = art("COMMAND", 32, (155, 56), grid(24, 24, 2, 2))
    next_spell = art("COMMAND", 32, (155, 73), grid(24, 24, 2, 2))
    tests = {"sign": lambda s: matches(s, landscape) and sign(s), "prompt": lambda s: church(s) and prompt(s),
             "commands": lambda s: church(s) and command(s), "roster": lambda s: church(s) and roster(s),
             "items": lambda s: status(s) and item(s), "spells": lambda s: status(s) and spell(s) and next_spell(s),
             "last-spell": lambda s: status(s) and spell(s) and not next_spell(s),
             "empty": lambda s: status(s) and not spell(s) and not item(s),
             "tavern": village_tavern, "greeting": greeting, "returning": returning, "save": picker(0, "SAVE")}
    if any(step[3] == "refusal" for step in route):
        no = art("SHADOW", 8, (229,103), grid(24,24,2,2))
        tests["refusal"] = lambda s: church(s) and prompt(s) and no(s)
    for name, key, _, screen, *_ in route:
        seconds = 6 if key is None else 3 if screen in ("sign", "tavern", "greeting", "save") else 1 if screen == "prompt" else 2
        if name == "growth-return":
            seconds = 30
        collect(name, key, seconds, tests[screen])


def check_save_windows(driver, install, saved_round, recording, native, report):
    from fdps_reference_tavern_window import ensure_tavern_recording
    from fdps_window_support import match_recorded_frame, reference_entries
    from original_resources import verify

    kind, = [key for key, case in VILLAGE_CASES.items() if case == native["case"]]
    for name, item in report["saved_slot_windows"].items():
        title_load = name in ("slot-1", "slot-3")
        picker = kind + ("-load-picker" if title_load else "-picker")
        source = recording / (kind+"-slot1.SAV" if name == "slot-1-written" else kind.upper()+".SAV")
        source_bytes = source.read_bytes()
        digest = sha256(source_bytes).hexdigest()
        folder = Path(item["series"])
        phases = recording / ("load-phases" if title_load else "save-phases") / digest

        def match(take_dir):
            verify(reference_entries(take_dir, [take_dir / "report.json", take_dir / "dosbox.conf"]))
            take = json.loads((take_dir / "report.json").read_bytes())
            assert take["passed"] and take["case"] == "village-"+picker
            assert take["saved"]["sha256"] == take["fixture"]["sha256"] == digest
            assert take["guest_date"] == native["guest_date"]
            def media(t):
                return {(Path(row["path"]).name.lower(), row["sha256"]) for row in t["sources"]
                        if Path(row["path"]).suffix.lower() in (".cue", ".bin", ".exe", ".vfs")
                        and Path(row["path"]).name.lower() != "fd2_field_play_input_driver.exe"}
            assert media(take) == media(native)
            assert (take_dir / "dosbox.conf").read_bytes().split(b"[autoexec]")[0] == (
                recording / "dosbox.conf").read_bytes().split(b"[autoexec]")[0]
            assert all(c["summary"]["backend"] == "WGC-HWND-session" for c in take["captures"].values())
            prefix = (name if title_load else "save")+"-visit-"
            refs = {h:p for state,frames in take["states"].items() if state.startswith(prefix)
                    for h,p in frames.items()}
            verify(reference_entries(take_dir, [take_dir / p for p in refs.values()]))
            found = match_recorded_frame(folder, item["after_ms"], refs, take_dir, finished=True)
            if found:
                report["matches"][name] = dict(reference=str(take_dir), **found)
            return found

        if any(match(take) for take in sorted(phases.glob("take-*")) if (take / "SHA256SUMS").is_file()):
            continue
        wanted = set()
        for line in (folder / "frames.jsonl").read_bytes().splitlines():
            row = json.loads(line)
            if row["arrival_tick_ms"] >= item["after_ms"]:
                with Image.open(folder / row["file"]) as frame:
                    wanted.add(sha256(frame.convert("RGB").tobytes()).hexdigest())
        assert wanted
        phases.mkdir(parents=True, exist_ok=True)
        extra = phases / ("take-" + sha256("".join(sorted(wanted)).encode()).hexdigest())
        with TemporaryDirectory(prefix=kind+"-picker-", dir=ROOT / "build/test-artifacts/runs") as work:
            prepared = Path(work) / "FDE.SAV"
            prepared.write_bytes(source_bytes)
            ensure_tavern_recording(driver, install, saved_round, native, extra, picker,
                                   prepared=prepared, wanted_slots=(name, wanted) if title_load else wanted)
        assert match(extra), (name, extra)


if __name__ == "__main__":
    from fdps_record_save_menu import run
    owned_job_required()
    kind = {"--shop-equip":"equip", "--hidden-keys":"secret", "--shop-trade":"trade", "--no-ranks":"ranks",
            "--promotion":"growth", "--decline":"decline",
            **{"--"+name:name for name in PROMOTIONS if name != "growth"}}.get(sys.argv[1], "church")
    driver, emulator, install, cue, reference, output = (Path(arg).resolve() for arg in sys.argv[1 if kind == "church" else 2:])
    runs = (ROOT / "build/test-artifacts/runs").resolve(strict=True)
    with TemporaryDirectory(prefix=kind+"-fixture-", dir=runs) as directory:
        fixture = Path(directory) / (kind.upper()+".SAV")
        source = reference / "round3.SAV"
        fixture.write_bytes(village_fixture(source, kind))
        run(driver, emulator, install, cue, reference, output, tavern=kind, prepared=fixture)
