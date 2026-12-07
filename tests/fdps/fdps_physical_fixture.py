"""Exercise configurable physical attacks on a synthetic two-sided battlefield."""
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from disc_fixture import HDD_ASSETS, pack
from fdps_resume_fixture import make_phase_saf, make_target_install, target_plain, vfs
from fdps_save_fixture import encrypted_save


PLAYER = 0x12A3
GUARD = PLAYER + 0x50
ARCHER = GUARD + 0x50


def make_fixture(work, *, extra_weapons=(), clip=None):
    install = work / "target-install"
    for number in (1, 2):
        disc = install / f"cd{number}"
        disc.mkdir(parents=True)
        (disc / "PACK.VFS").write_bytes(pack(str(number).encode("ascii")))
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"physical fixture")
    costs = bytearray(bytes((1,) * 8 + (0, 100)) * 41)
    costs[18] = 20  # Player profession +1, base critical threshold.
    items = bytearray(251 * 23)
    items[0] = 22
    weapons = ((1, 1, 3, 80, 1, 2), (2, 21, 0, 0, 2, 2), (7, 21, 0, 0, 1, 3))
    for item, kind, effect, bonus, low, high in (*weapons, *extra_weapons):
        items[item * 23] = kind
        items[item * 23 + 9:item * 23 + 13] = bytes((effect, bonus, low, high))
    make_target_install(install, extra_misc={"PROMAP.DAT": costs, "ITEM.DAT": items})
    if clip is None:
        clip = make_phase_saf()
    (install / "FIGACT.VFS").write_bytes(vfs({"ACT007.SAF": clip, "ACT008.SAF": clip}))

    config = work / "physical.cfg"
    config.write_text(f"[paths]\ngame_dir = {install.as_posix()}\n\n[battle.17]\nstrike = stats\nenemy = guard\n",
                      encoding="utf-8")
    plain = target_plain()
    struct.pack_into("<4H", plain, PLAYER + 0x48, 100, 50, 160, 20)
    struct.pack_into("<4H", plain, GUARD + 0x48, 57, 192, 150, 10)
    struct.pack_into("<4H", plain, ARCHER + 0x48, 30, 300, 110, 200)
    plain[PLAYER + 0x21] = 7
    plain[PLAYER + 0x3C] = 99
    plain[GUARD + 0x0B] = 7
    plain[GUARD + 0x20] = 11
    plain[ARCHER + 0x20] = 22
    plain[ARCHER + 0x50 + 5] |= 1
    save = work / "physical.sav"
    save.write_bytes(encrypted_save(plain)[0])
    return config, save, plain


def completed_save(plain):
    plain = bytearray(plain)
    plain[0x30C3] = 6
    plain[PLAYER:PLAYER + 2] = plain[0x30C8:0x30CA] = bytes((1, 1))
    struct.pack_into("<H", plain, PLAYER + 0x40, 588)
    struct.pack_into("<H", plain, GUARD + 0x40, 344)
    return encrypted_save(plain)[0]


def run(native, artifacts):
    if artifacts.is_relative_to((Path(__file__).resolve().parents[2] / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    with TemporaryDirectory(prefix="fdps-physical-", dir=artifacts) as folder:
        work = Path(folder).resolve(strict=True)
        _, save, plain = make_fixture(work)
        initial = save.read_bytes()
        output = work / "physical-committed.sav"
        output.write_bytes(initial)
        env = {name: value for name, value in os.environ.items() if name not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}
        subprocess.run([str(native), "--physical"], cwd=work, env=env, check=True, timeout=10)

        assert output.read_bytes() == completed_save(plain)
        assert save.read_bytes() == initial
        print(f"fdps physical attack: {len(initial)} saved bytes match the independent encoding")


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
