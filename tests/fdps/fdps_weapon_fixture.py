"""Check weapon effects and their saved state with a synthetic battle."""
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from fdps_physical_fixture import ARCHER, GUARD, PLAYER, make_fixture
from fdps_resume_fixture import make_phase_saf
from fdps_save_fixture import encrypted_save


def make_weapon_fixture(work):
    weapons = ((7, 21, 2, 0, 1, 3), (8, 1, 2, 0, 1, 2), (9, 1, 1, 100, 1, 2), (10, 1, 4, 100, 1, 2),
               (11, 1, 1, 50, 1, 2), (12, 1, 99, 0, 1, 2), (13, 21, 4, 100, 1, 3))
    config, save, plain = make_fixture(work, extra_weapons=weapons, clip=make_phase_saf(half_frames=10))
    with config.open("a", encoding="utf-8") as output:
        output.write("weapon_effects = table\nweapon_immunity = class 35, icon 11\n")

    # Each physical hit deals a fixed 8 or 6 HP. Max HP drives the poison tick.
    struct.pack_into("<H", plain, PLAYER + 0x48, 9)
    struct.pack_into("<H", plain, GUARD + 0x4A, 0)
    for index in range(plain[0x30C4]):
        actor = PLAYER + index * 0x50
        plain[actor + 0x25] = 0
        hp, = struct.unpack_from("<H", plain, actor + 0x40)
        struct.pack_into("<H", plain, actor + 0x42, hp)
    plain[PLAYER + 0x0F] = 8
    plain[PLAYER + 0x25] = 2
    plain[ARCHER + 0x26] = 2
    save.write_bytes(encrypted_save(plain)[0])
    return config, save, plain


def completed_weapon_save(plain):
    plain = bytearray(plain)
    plain[0x30C3] = 6
    plain[PLAYER:PLAYER + 2] = plain[0x30C8:0x30CA] = bytes((1, 1))
    struct.pack_into("<H", plain, PLAYER + 0x40, 516)
    struct.pack_into("<H", plain, GUARD + 0x40, 328)
    plain[PLAYER + 0x25] = 1
    plain[ARCHER + 0x26] = 1
    return encrypted_save(plain)[0]


def run(native, artifacts):
    if artifacts.is_relative_to((Path(__file__).resolve().parents[2] / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    with TemporaryDirectory(prefix="fdps-weapon-", dir=artifacts) as folder:
        work = Path(folder).resolve(strict=True)
        _, save, plain = make_weapon_fixture(work)
        initial = save.read_bytes()
        output = work / "weapons-committed.sav"
        output.write_bytes(initial)
        env = {name: value for name, value in os.environ.items() if name not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}
        subprocess.run([str(native), "--weapon-effects"], cwd=work, env=env, check=True, timeout=10)

        assert output.read_bytes() == completed_weapon_save(plain)
        assert save.read_bytes() == initial
        print(f"fdps weapon effects: {len(initial)} saved bytes match the independent encoding")


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
