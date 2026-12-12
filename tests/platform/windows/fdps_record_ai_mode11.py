"""记录原版第 11、26、29 关首领的施法、追击和复活行动。"""
from pathlib import Path
from functools import partial
import json
import sys

from fdps_record_ai_round import record_round
from fdps_dosbox_recording import DuplicateOriginalOutcome
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required


def run(driver, emulator, install, cue, reference, output, *, right_room=False):
    stage_entry = "stage10-handoff-room3" if right_room else "stage10-handoff"
    origin = output.parent / stage_entry / "stage11.SAV"
    plain = bytearray(decode_save(origin))
    assert plain[0x30c3:0x30c6] == bytes((1, 10, 11))
    units = memoryview(plain)[0x12a3:0x12a3 + 800].cast("B")
    boss = units[9*80:10*80]
    icon, spell, cost = (115, 9, 20) if right_room else (113, 1, 15)
    assert boss[7] == icon and boss[0x34] == 11 and int.from_bytes(boss[26:31], "little") == 1 << spell
    # 低生命值队员成为法术目标，主角留在另一格，供结算后重新寻路。
    units[0:2] = bytes((7, 10))
    units[80:82] = bytes((6, 7))
    units[80+64:80+68] = bytes((1, 0, 1, 0))
    for i in range(2, 9):
        units[80*i+5] |= 1
    plain[0x30d1] = 0

    def check(before, after, first, second):
        caster = after[9*80:10*80]
        mp = int.from_bytes(caster[68:70], "little")
        initial_mp = int.from_bytes(boss[68:70], "little")
        assert mp == initial_mp - cost and caster[:2] != bytes(boss[:2]), (mp, caster.hex())
        if right_room and not after[80+5] & 1 and after[80+64:80+66] == b"\x01\x00":
            raise DuplicateOriginalOutcome()
        assert after[80+5] & 1 and after[80+64:80+66] == bytes(2) and not after[5] & 1, after[80:160].hex()
        return {"actor": 9, "spell": spell, "target": 1, "landing": list(caster[:2]), "mp": mp}

    case = "field-ai-mode11-right" if right_room else "field-ai-mode11"
    for _ in range(5 if right_room else 1):
        try:
            record_round(driver, emulator, install, cue, reference, output, origin, plain, 1, case, check)
            return
        except DuplicateOriginalOutcome:
            print("Original right-room spell missed. Retrying the lethal branch.", flush=True)
    raise AssertionError("Original right-room spell did not produce a lethal hit")


def record_quake(driver, emulator, install, cue, reference, output):
    origin = output.parent / "stage10-handoff-room2/stage11.SAV"
    plain = bytearray(decode_save(origin))
    assert plain[0x30c3:0x30c6] == bytes((1, 10, 11))
    units = memoryview(plain)[0x12a3:0x12a3 + 800]
    boss = units[9*80:10*80]
    assert boss[7] == 114 and boss[0x34] == 11 and boss[26:31] == bytes((0, 4, 0, 0, 0))
    units[:2] = bytes((3, 11))
    units[80:82] = bytes((6, 7))
    units[80+64:80+68] = bytes((1, 0, 1, 0))
    for i in (2, 3, 4, 5, 7, 8):
        units[80*i+5] |= 1
    previous = None
    if output.name.endswith("-alternate"):
        first = output.with_name(output.name.removesuffix("-alternate"))
        prior = json.loads((first / "report.json").read_bytes())
        assert prior["passed"] and prior["case"] == "field-ai-quake"
        assert decode_save(first / "fixture.sav")[0x12a3:0x12a3+800] == units
        previous = prior["states"]["fallen"]

    def check(before, after, first, second):
        caster = after[9*80:10*80]
        mp = int.from_bytes(caster[68:70], "little")
        assert mp == int.from_bytes(boss[68:70], "little") - 45, mp
        fallen = bool(after[80+5] & 1)
        assert int.from_bytes(after[80+64:80+66], "little") == (0 if fallen else 1)
        immune = 6*80
        assert after[immune+64:immune+66] == before[immune+64:immune+66] and not after[immune+5] & 1
        assert not after[5] & 1
        if fallen == previous:
            raise DuplicateOriginalOutcome()
        return {"actor": 9, "spell": 10, "target": 1, "fallen": fallen, "immune": 6,
                "landing": list(caster[:2]), "mp": mp}

    for attempt in range(20):
        try:
            record_round(driver, emulator, install, cue, reference, output, origin, plain, 1, "field-ai-quake", check)
            return
        except DuplicateOriginalOutcome:
            print(f"Original spell repeated its recorded outcome on attempt {attempt+1}.", flush=True)
    raise AssertionError("Original earthquake did not produce the alternate outcome in 20 attempts")


def record_spell13(driver, emulator, install, cue, reference, output):
    assert output.name in ("field-ai-spell13-map", "field-ai-spell13-duel")
    origin = output.parent / "player-spell/fixture.sav"
    plain = bytearray(decode_save(origin))
    assert plain[0x30c3:0x30c6] == bytes((12, 67, 26))
    at = 0x12a3
    units = memoryview(plain)[at:at+67*80]
    boss = units[12*80:13*80]
    assert boss[7] == 63 and boss[26:31] == bytes((0, 32, 0, 0, 0)) and boss[0x34] == 11
    # 保留实际会 13 号法术的首领和两名队员。给首领一次施法的 MP，两个目标均能承受一击。
    for i in range(67):
        if i not in (0, 1, 12):
            units[80*i+5] |= 1
    boss[68:70] = (100).to_bytes(2, "little")
    units[80:82] = bytes((12, 16))
    for slot in (0, 1):
        unit = units[slot*80:(slot+1)*80]
        unit[64:68] = (1600).to_bytes(2, "little") * 2
        unit[37:40] = bytes(3)
    plain[0x30c8:0x30ca] = bytes((10, 16))
    plain[0x30d1] = int(output.name.endswith("-duel"))

    def check(before, after, first, second):
        assert after[12*80+68:12*80+70] == bytes(2)
        targets = (after[:80], after[80:160])
        hp = [int.from_bytes(unit[64:66], "little") for unit in targets]
        assert all(0 < value <= 1600 for value in hp) and min(hp) < 1600, hp
        return {"actor": 12, "spell": 13, "animation": plain[0x30d1], "mp": 0, "hp": hp,
                "status": [list(unit[37:40]) for unit in targets]}

    record_round(driver, emulator, install, cue, reference, output, origin, plain, 2, output.name, check)


def record_revival(driver, emulator, install, cue, reference, output, *, combo=False):
    origin = output.parent / "final-field/fixture.sav"
    plain = bytearray(decode_save(origin))
    assert plain[0x30c3:0x30c6] == bytes((10, 19, 29))
    # 保留最终形态和四名已退场敌人。首领无 MP，本轮可以单独核对救援和落点。
    units = memoryview(plain)[0x12a3:0x12a3 + 19*80]
    for i in range(1, 12):
        if not combo or i != 4:
            units[80*i+5] |= 1
    boss = units[18*80:19*80]
    assert boss[7] == 62 and boss[0x34] == 11
    if combo:
        # 保留首领相邻的队员，供复活后的同回合施法和追击使用。
        assert bytes(boss[:2]) == bytes((10, 3)) and int.from_bytes(boss[26:31], "little") == 1 << 13
        assert int.from_bytes(boss[64:66], "little") == 1 and int.from_bytes(boss[66:68], "little") == 24000
        boss[64:66] = boss[66:68]
        target = units[4*80:5*80]
        assert bytes(target[:2]) == bytes((9, 3)) and not target[5] & 1
        target[64:68] = (1600).to_bytes(2, "little") * 2
    else:
        boss[68:70] = bytes(2)
    plain[0x30c8:0x30ca] = bytes((9, 4))

    def check(before, after, first, second):
        landings = []
        for i, icon in enumerate((85, 85, 106, 106), 13):
            old = before[80*i:80*(i+1)]
            unit = after[80*i:80*(i+1)]
            assert old[7] == icon and old[5] & 1 and unit[5] == 0 and unit[64:66] == unit[66:68], unit.hex()
            landings.append(list(unit[:2]))
        assert len(set(map(tuple, landings))) == 4
        result = {"actor": 18, "revived": [13, 14, 15, 16], "landings": landings}
        if combo:
            mp = int.from_bytes(after[18*80+68:18*80+70], "little")
            hp = int.from_bytes(after[4*80+64:4*80+66], "little")
            boss_hp = int.from_bytes(after[18*80+64:18*80+66], "little")
            assert mp == int.from_bytes(boss[68:70], "little") - 100, mp
            assert 0 < hp < 1600 and 0 < boss_hp <= 24000, (hp, boss_hp)
            result.update(spell=13, target=4, hp=hp, boss_hp=boss_hp, mp=mp, status=list(after[4*80+37:4*80+40]))
        return result

    case = "field-ai-revival-combo" if combo else "field-ai-revival"
    record_round(driver, emulator, install, cue, reference, output, origin, plain, 2, case, check,
                 settle_timeout=65 if combo else 28)


if __name__ == "__main__":
    owned_job_required()
    args = sys.argv[1:]
    cases = {"--quake": record_quake, "--revival": record_revival, "--spell13": record_spell13,
             "--revival-combo": partial(record_revival, combo=True),
             "--right-room": partial(run, right_room=True)}
    record = cases[args.pop(0)] if args[0] in cases else run
    record(*(Path(arg).resolve() for arg in args))
