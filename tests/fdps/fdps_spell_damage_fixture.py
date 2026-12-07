"""Exercise table-based custom damage and independently compare the saved bytes."""
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from disc_fixture import HDD_ASSETS, pack
from fdps_resume_fixture import make_target_install, target_plain
from fdps_save_fixture import encrypted_save


CASTER = 0x12A3
FIRST_ENEMY = CASTER + 0x50
SECOND_ENEMY = FIRST_ENEMY + 0x50


def make_fixture(work):
    install = work / "target-install"
    for number in (1, 2):
        disc = install / f"cd{number}"
        disc.mkdir(parents=True)
        (disc / "PACK.VFS").write_bytes(pack(str(number).encode("ascii")))
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"damage fixture")
    costs = bytearray(bytes((1,) * 8 + (10, 90)) * 41)
    costs[19] = 85
    costs[409] = 225
    magic = bytearray(40 * 7)
    for row, (power, reach, area, cost) in enumerate(((200, 4, 2, 4), (-50, 4, 0, 3), (-32768, 18, 0, 1), (0, 0, 4, 1))):
        struct.pack_into("<h5B", magic, row * 7, power, 100, reach, area, cost, 0)
    make_target_install(install, extra_misc={"PROMAP.DAT": costs, "MAGICDAT.DAT": magic})

    config = work / "damage.cfg"
    config.write_text(
        f"[paths]\ngame_dir = {install.as_posix()}\n"
        "\n[battle.17]\nspell.1 = -1, 0, table, table, table, table\nspell_hit_chance.1 = table\n"
        "spell.2 = -1, 0, drain table, 4, table, 3\n"
        "spell.3 = -1, 0, table, table, table\n"
        "spell.4 = -1, 0, table, table, table\n"
        "spell.5 = -1, 0, 1, 4, 20\n",
        encoding="utf-8",
    )
    plain = target_plain()
    struct.pack_into("<3H", plain, CASTER + 0x42, 650, 6, 8)
    struct.pack_into("<H", plain, FIRST_ENEMY + 0x44, 5)
    struct.pack_into("<h", plain, FIRST_ENEMY + 0x4A, 88)
    plain[SECOND_ENEMY + 0x20] = 39
    struct.pack_into("<h", plain, SECOND_ENEMY + 0x4A, -41)
    save = work / "damage.sav"
    save.write_bytes(encrypted_save(plain)[0])
    return config, save, plain


def run(native, artifacts):
    if artifacts.is_relative_to((Path(__file__).resolve().parents[2] / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    with TemporaryDirectory(prefix="fdps-spell-damage-", dir=artifacts) as directory:
        work = Path(directory).resolve(strict=True)
        _, save, plain = make_fixture(work)
        initial = save.read_bytes()
        output = work / "damage-committed.sav"
        output.write_bytes(initial)
        env = {key: value for key, value in os.environ.items() if key not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}
        subprocess.run([str(native), "--spell-damage"], cwd=work, env=env, check=True, timeout=10)

        plain[0x30C3] = 6
        plain[CASTER:CASTER + 2] = plain[0x30C8:0x30CA] = bytes((0, 1))
        struct.pack_into("<H", plain, CASTER + 0x44, 5)
        plain[FIRST_ENEMY + 5] |= 1
        struct.pack_into("<H", plain, FIRST_ENEMY + 0x40, 0)
        assert output.read_bytes() == encrypted_save(plain)[0]
        assert save.read_bytes() == initial
        print(f"fdps spell damage: {len(initial)} saved bytes match the independent encoding")


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
