"""原版酒馆 1998-01-28 特殊事件的存档、转盘与奖励。"""
from datetime import date
from hashlib import sha256
import json
from pathlib import Path
from struct import pack_into, unpack_from
from tempfile import TemporaryDirectory
import sys
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_g2_battle_oracle import crypt
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required

BONUS_DATE = date(1998, 1, 28)
SLOT = 0x312b
STRIDE = 0xa28
META = 0xa00


def bonus_fixture(source):
    plain = bytearray(decode_save(source))
    third = SLOT + 2 * STRIDE
    assert plain[third+META:third+META+2] == bytes((1, 1))
    assert plain[third+22:third+26] == bytes((0, 180, 0, 180))
    # 释放背包末两格，区分一次发物和多次发物，并保留这两格的原物品字节。
    plain[third+22] = plain[third+24] = 0x80
    pack_into("<I", plain, third + META - 20, 0)
    pack_into("<I", plain, len(plain) - 4, sum(plain[:-4]))
    return crypt(plain)


def record_event(collect, page, common, greeting, returning, picker, sign, *, short):
    from fdps_record_dialogue_pages import fragment_pages
    intro = list(fragment_pages(common, 548))
    assert len(intro) == 2
    collect("bonus-welcome", "ENTER", 6, page(intro[0]), until_visible=True)
    collect("bonus-instructions", "ENTER", 2, page(intro[1]), until_visible=True)
    spin = collect("bonus-start", "ENTER", 18, lambda image: True, motion=True)
    wheel = collect("bonus-wheel", None, 1 + time.monotonic() % 1 if short else 2, lambda image: True)
    # WGC 可能额外采到换帧途中的扫描线。两段录制须共有十张完整画面。
    assert len(wheel.keys() & spin.keys()) >= 10, "wheel did not reach its repeating input phase"
    choices = [page(next(fragment_pages(common, n)), backdrop=False) for n in range(549, 553)]
    collect("bonus-reward", "SPACE", 12, lambda image: any(check(image) for check in choices), until_visible=True)
    collect("bonus-farewell", "ENTER", 4, page(next(fragment_pages(common, 553)), backdrop=False), until_visible=True)
    if short:
        return choices
    collect("tavern-greeting", "ENTER", 4, greeting, until_visible=True)
    collect("save-command", "RIGHT", 1, greeting)
    collect("save-slots", "ENTER", 2, picker(0, "SAVE"))
    collect("slot-1-written", "ENTER", 2, picker(0, "SAVE"))
    collect("return-from-save", "ESC", 2, returning)
    collect("leave", "ESC", 3, sign)
    collect("reenter", "ENTER", 2, greeting, until_visible=True)
    return choices


def wheel_pose(path):
    with Image.open(path) as frame:
        assert frame.size == (640, 400)
        return sha256(frame.convert("RGB").crop((0, 0, 640, 240)).tobytes()).hexdigest()


def stop_pose(directory, states):
    # 上半屏可识别转盘停在哪一格，整窗的领奖和告别两页另行保留、逐像素比对。
    result, = {wheel_pose(directory / p) for state in ("bonus-reward", "bonus-farewell") for p in states[state].values()}
    return result


def complete_stops(driver, emulator, install, cue, reference, output, fixture):
    from fdps_dosbox_recording import DuplicateOriginalOutcome
    from fdps_record_save_menu import run
    from fdps_window_support import reference_entries
    from original_resources import verify

    known = set()
    def register(directory):
        verify(reference_entries(directory, [directory / "report.json"]))
        take = json.loads((directory / "report.json").read_bytes())
        assert take["passed"] and take["guest_date"] == BONUS_DATE.isoformat()
        assert take["fixture"]["sha256"] == sha256(fixture.read_bytes()).hexdigest()
        paths = [directory / p for state in ("bonus-reward", "bonus-farewell") for p in take["states"][state].values()]
        verify(reference_entries(directory, paths))
        known.add(stop_pose(directory, take["states"]))

    for directory in (output, *sorted(output.glob("take-*"))):
        register(directory)
    for i in range(1, 81):
        if len(known) == 10:
            break
        directory = output / f"take-{i}"
        if directory.exists():
            continue
        try:
            run(driver, emulator, install, cue, reference, directory, tavern="bonus-stop",
                prepared=fixture, known_stops=known)
        except DuplicateOriginalOutcome:
            print(f"Already recorded this stop ({len(known)}/10).", flush=True)
        else:
            register(directory)
            print(f"Recorded {len(known)}/10 original stop poses.", flush=True)
    if len(known) != 10:
        raise RuntimeError(f"Obtained {len(known)}/10 original stop poses; run --all-stops again to resume")
    print("10/10 original BONUS-1.SAF stop poses recorded.", flush=True)


def check_award(fixture, saved):
    before, after = decode_save(fixture), decode_save(saved)
    expected = bytearray(before)
    expected[SLOT:SLOT+META+10] = before[SLOT+2*STRIDE:SLOT+2*STRIDE+META+10]
    expected[SLOT+22:SLOT+24] = bytes((0, 180))
    pack_into("<I", expected, SLOT + META - 20, 1)
    stamp = SLOT + META - 16
    minute, hour, day, month = unpack_from("<4I", after, stamp)
    assert (month, day) == (BONUS_DATE.month, BONUS_DATE.day) and hour < 24 and minute < 60
    expected[stamp:stamp+16] = after[stamp:stamp+16]
    pack_into("<I", expected, len(expected)-4, sum(expected[:-4]))
    assert after == expected, [(i, a, b) for i, (a,b) in enumerate(zip(after, expected)) if a != b][:32]
    return {"stage": 1, "member": 0, "item": after[SLOT+23], "slot": 6, "funds": unpack_from("<I", after, SLOT+META+2)[0],
            "event_flag": unpack_from("<I", after, stamp-4)[0], "timestamp": [month, day, hour, minute]}


if __name__ == "__main__":
    owned_job_required()
    from fdps_record_save_menu import run
    all_stops = sys.argv[1:2] == ["--all-stops"]
    driver, emulator, install, cue, reference, output = (Path(s).resolve() for s in sys.argv[2 if all_stops else 1:])
    with TemporaryDirectory(prefix="tavern-bonus-", dir=ROOT / "build/test-artifacts/runs") as work:
        fixture = Path(work) / "BONUS.SAV"
        fixture.write_bytes(bonus_fixture(reference / "round3.SAV"))
        if not all_stops or not (output / "SHA256SUMS").is_file():
            run(driver, emulator, install, cue, reference, output, tavern="bonus", prepared=fixture)
        if all_stops:
            complete_stops(driver, emulator, install, cue, reference, output, fixture)
