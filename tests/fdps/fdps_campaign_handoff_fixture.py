"""Check that a campaign handoff keeps settled progress and the next stage layout."""
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from disc_fixture import HDD_ASSETS, pack
from fdps_campaign_fixture import PRESET, make_movie
from fdps_resume_fixture import active_bytes, make_target_install
from fdps_save_fixture import encrypted_save

START, NEXT, PLAYED = "start.sav", "next.sav", "played.sav"
ACTORS, ROSTER, UNIT_SIZE = 0x12A3, 0x08A3, 0x50
FUNDS = 0x30CD
FINAL_FUNDS = 125 + 42


def unit(character, side, cell, *, icon, hp, mark):
    record = bytearray(UNIT_SIZE)
    record[:9] = bytes((*cell, 230, mark, 91, 0x10, side, icon, character))
    record[9] = mark
    record[0x0A:0x1A] = bytes((0x80, mark)) * 8
    record[0x1F] = 94
    record[0x21] = 1
    record[0x3B] = 3
    struct.pack_into("<4H", record, 0x40, hp, 502, 0, 48)
    return record


def stage_image(stage, turn, cursor, actors, roster, funds):
    plain = active_bytes(stage, len(actors), len(roster))
    plain[:3] = bytes(3)
    plain[0x30A3:0x30C3] = bytes(32)
    plain[0x30C3] = turn
    plain[0x30C6:0x30CA] = bytes((0, 0, *cursor))
    plain[ROSTER:ROSTER + len(roster) * UNIT_SIZE] = b"".join(roster)
    plain[ACTORS:ACTORS + len(actors) * UNIT_SIZE] = b"".join(actors)
    struct.pack_into("<I", plain, FUNDS, funds)
    return plain


def make_handoff_fixture(work):
    install = work / "install"
    cd2 = install / "cd2"
    for number in (1, 2):
        directory = install / f"cd{number}"
        directory.mkdir(parents=True)
        (directory / "PACK.VFS").write_bytes(pack(str(number).encode()))
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"campaign handoff fixture")
    make_target_install(install, with_round_events=True)
    make_movie(cd2 / "END.VID", cd2 / "END.AUD", ((63, 0, 0), (0, 63, 0)), 144)

    lead = unit(7, 2, (0, 0), icon=7, hp=357, mark=11)
    lead[0x0A:0x0E] = bytes((0x40, 1, 0, 5))
    lead[0x1A:0x1F] = bytes((8, 16, 32, 64, 128))
    lead[0x20:0x26] = bytes((6, 9, 1, 1, 0, 3))
    struct.pack_into("<hhBBxh4H4h", lead, 0x37, 65, 33, 3, 35, 29, 357, 502, 21, 48, 100, 34, 25, 35)
    stale = unit(7, 2, (0, 0), icon=8, hp=50, mark=12)
    reserve = unit(9, 2, (0, 0), icon=9, hp=220, mark=13)
    reserve[0x20:0x22] = bytes((8, 4))
    struct.pack_into("<2h", reserve, 0x37, 20, 15)
    struct.pack_into("<3H", reserve, 0x3E, 18, 220, 350)
    struct.pack_into("<2H", reserve, 0x44, 10, 30)
    fallen = unit(11, 2, (1, 0), icon=11, hp=0, mark=14)
    fallen[5] |= 1
    standby = unit(11, 2, (1, 0), icon=11, hp=220, mark=15)
    enemy = unit(7, 0, (2, 0), icon=8, hp=250, mark=16)
    source = stage_image(17, 3, (0, 0), (lead, enemy, fallen), (stale, reserve, standby), 125)

    new = unit(10, 2, (1, 2), icon=10, hp=151, mark=76)
    arrival = unit(7, 2, (2, 2), icon=8, hp=48, mark=77)
    arrival[5] = 0x20
    arrival[0x23:0x27] = bytes((6, 4, 0, 0))
    returnee = unit(11, 2, (0, 2), icon=8, hp=325, mark=78)
    relief = unit(9, 2, (1, 1), icon=8, hp=48, mark=79)
    target = stage_image(18, 1, (2, 2), (enemy, new, arrival, returnee, relief),
                         (new, returnee, arrival, relief), 800)
    actor_end = ACTORS + 5 * UNIT_SIZE
    base = bytearray(target)
    base[0x30C5] = 17
    base[actor_end] = 199
    base[0x312B] = 201

    expected = bytearray(target)
    for offset, record, combat in (
        (ROSTER + UNIT_SIZE, fallen, (0, 0, 0, 0)),
        (ACTORS + 3 * UNIT_SIZE, fallen, (0, 0, 0, 0)),
        (ROSTER + 2 * UNIT_SIZE, lead, (87, 34, 40, 50)),
        (ACTORS + 2 * UNIT_SIZE, lead, (87, 34, 40, 50)),
        (ROSTER + 3 * UNIT_SIZE, reserve, (20, 15, 18, 18)),
        (ACTORS + 4 * UNIT_SIZE, reserve, (20, 15, 18, 18)),
    ):
        for first, end in ((7, 8), (0x0A, 0x1F), (0x20, 0x22), (0x37, 0x3D), (0x3E, 0x48)):
            expected[offset + first:offset + end] = record[first:end]
        if record is fallen:
            expected[offset + 5] |= 1
        struct.pack_into("<4h", expected, offset + 0x48, *combat)
    expected[actor_end] = base[actor_end]
    expected[0x312B] = base[0x312B]
    struct.pack_into("<I", expected, FUNDS, FINAL_FUNDS)
    for name, data in ((START, source), (NEXT, target), (PLAYED, base)):
        (work / name).write_bytes(encrypted_save(data)[0])

    config = work / "campaign.cfg"
    config.write_text(f"[paths]\ngame_dir = {install.as_posix()}\nsave_path = {PLAYED}\n"
                      f"\n[campaign]\npreset = {PRESET}\n", encoding="utf-8")
    preset = work / PRESET
    preset.parent.mkdir()
    preset.write_text(f"[campaign]\nstart_save = ../{START}\n"
                      f"\n[battle.17]\nvictory = reach 0,1\nnext_save = ../{NEXT}\ncarry = party\n"
                      "\n[cell.17.0.1.1]\nfunds_delta = 42\n"
                      "\n[battle.18]\nvictory = turn 4\nexperience = 20\nheal_service = 10, 2, 3\nending = END\n",
                      encoding="utf-8")
    return config, work / PLAYED, encrypted_save(expected)[0]


def run(app, native, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    with TemporaryDirectory(prefix="fdps-handoff-", dir=artifacts) as folder:
        work = Path(folder)
        config, save, expected = make_handoff_fixture(work)
        env = {key: val for key, val in os.environ.items() if key not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}
        start, target, preset = work / START, work / NEXT, work / PRESET
        sources = {path: path.read_bytes() for path in (start, target, preset)}

        def check(*args, error=None):
            result = subprocess.run([str(app), "--config", str(config), *args], cwd=work, env=env,
                                    capture_output=True, encoding="utf-8", timeout=10)
            if error is not None:
                assert result.returncode == 1 and error in result.stderr, result
                assert "campaign stages=" not in result.stdout
            else:
                assert result.returncode == 0, result
            return result.stdout.splitlines()

        assert check("--check-campaign") == ["stage=17 disc=CD1", "stage=18 disc=CD2 ending=END", "campaign stages=2"]
        rules = sources[preset].decode()
        for edit, message in (
            (rules.replace("carry = party", "carry = units"), "Invalid [battle.17] carry"),
            (rules.replace("carry = party", "carry = party\ncarry = party"), "Invalid [battle.17] carry"),
            (rules.replace("ending = END", "ending = END\ncarry = party"), "carry requires next_save"),
        ):
            preset.write_text(edit, encoding="utf-8")
            check("--check-campaign", error=message)
        preset.write_bytes(sources[preset])

        template = bytearray(encrypted_save(sources[target])[0])
        template[ROSTER + UNIT_SIZE + 8] = 10
        target.write_bytes(encrypted_save(template)[0])
        check("--check-campaign", error="Duplicate roster character 10 in stage 18")
        template[ROSTER + UNIT_SIZE + 8] = 11
        template[ACTORS + UNIT_SIZE + 8] = 7
        target.write_bytes(encrypted_save(template)[0])
        check("--check-campaign", error="Duplicate deployed character 7 in stage 18")
        target.write_bytes(sources[target])
        start_plain = bytearray(encrypted_save(sources[start])[0])
        struct.pack_into("<H", start_plain, ACTORS + 0x40, 503)
        start.write_bytes(encrypted_save(start_plain)[0])
        check("--check-campaign", error="Invalid HP or MP for campaign character 7")
        start.write_bytes(sources[start])

        subprocess.run([str(native), "--campaign-handoff", START, NEXT, PLAYED], cwd=work, env=env,
                       check=True, timeout=15)
        assert save.read_bytes() == expected
        assert check("--check-resume", PLAYED) == ["stage=18 turn=1 units=5 roster=4 disc=CD2"]
        assert all(path.read_bytes() == data for path, data in sources.items())
        print(f"fdps campaign handoff: {len(expected)} save bytes match; stage 18 CD2; funds {FINAL_FUNDS}")


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
