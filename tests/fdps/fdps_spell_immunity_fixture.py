"""Check custom status immunity with a synthetic battlefield and isolated saves."""
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from disc_fixture import HDD_ASSETS, pack
from fdps_resume_fixture import make_target_install, target_plain
from fdps_save_fixture import encrypted_save


def make_fixture(work):
    install = work / "target-install"
    for number in (1, 2):
        disc = install / f"cd{number}"
        disc.mkdir(parents=True)
        (disc / "PACK.VFS").write_bytes(pack(str(number).encode("ascii")))
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"immunity fixture")
    make_target_install(install)

    config = work / "immunity.cfg"
    config.write_text(
        f"[paths]\ngame_dir = {install.as_posix()}\n"
        "\n[battle.17]\nspell_immunity.1 = class 11, icon 9\n"
        "spell.1 = -1, 0, hinder 4, 4, 2\n",
        encoding="utf-8",
    )
    plain = target_plain()
    plain[0x12F3 + 0x20] = 11
    plain[0x1393 + 6] = 0
    struct.pack_into("<2H", plain, 0x12A3 + 0x44, 6, 8)
    save = work / "immunity.sav"
    save.write_bytes(encrypted_save(plain)[0])
    return config, save, plain


def run(native, artifacts):
    original = (Path(__file__).resolve().parents[2] / "original_game").resolve()
    if artifacts.is_relative_to(original):
        raise ValueError("artifact path inside original resources")
    with TemporaryDirectory(prefix="fdps-spell-immunity-", dir=artifacts) as directory:
        work = Path(directory).resolve(strict=True)
        _, save, plain = make_fixture(work)
        initial = save.read_bytes()
        output = work / "immunity-committed.sav"
        output.write_bytes(initial)
        env = {key: value for key, value in os.environ.items() if key not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}
        subprocess.run([str(native), "--spell-immunity"], cwd=work, env=env, check=True, timeout=10)

        plain[0x30C3] = 6
        plain[0x12A3:0x12A5] = plain[0x30C8:0x30CA] = bytes((0, 1))
        struct.pack_into("<H", plain, 0x12A3 + 0x44, 2)
        assert output.read_bytes() == encrypted_save(plain)[0]
        assert save.read_bytes() == initial
        print(f"fdps single immune target: {len(initial)} saved bytes match the independent encoding")


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
