"""Build independent synthetic ZIPs and exercise the native application startup path."""
from pathlib import Path
import os
import stat
import subprocess
import sys
import tempfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from package_windows_release import DOCUMENTED_RESOURCE_FILES

DAT = b"LLLLLL\x0a\x00\x00\x00\x00"
B24 = b"\x18\x00\x18\x00\x01\x00\x0a\x00\x00\x00" + b"\xd7" * 24


def resources(prefix="", skip=()):
    return [(prefix + name.lower(), B24 if name == "FDICON.B24" else DAT)
            for name in DOCUMENTED_RESOURCE_FILES if name not in skip]


def run(executable, work):
    (work / "broken.zip").write_bytes(b"bad")

    def check(entries, expected="", compression=zipfile.ZIP_STORED, corrupt=None):
        archive = work / "原版.zip"
        with zipfile.ZipFile(archive, "w", compression) as out:
            for name, data in entries:
                out.writestr(name, data)
        contents = archive.read_bytes()
        if corrupt is not None:
            # 只改本地数据，保留中央目录原 CRC。
            index = contents.index(corrupt)
            contents = contents[:index] + b"!" + contents[index + 1:]
            archive.write_bytes(contents)
        (work / "fixture.cfg").write_text(f"[paths]\ngame_dir={archive.name}\n", encoding="utf-8")
        subprocess.run([executable, expected], cwd=work, check=True)
        assert archive.read_bytes() == contents and not (work / "FD2.SAV").exists()

    check(resources() + [("FD2.SAV", b"ignored save payload")], corrupt=b"ignored save payload")
    prefix = "./原版/任意子目录/" + ("layer/" * 100)
    check(resources(prefix) + [("partial/ANI.DAT", DAT)], compression=zipfile.ZIP_DEFLATED)
    check(resources(".\\dos\\"))
    check(resources("game/") + [("backup/ANI.DAT", DAT), ("backup/ani.dat", DAT)])
    check(resources("one/", skip=("BG.DAT",)) + [("two/bg.dat", DAT)], "Missing ZIP resource: BG.DAT")
    check(resources(skip=("ANI.DAT",)) + [("ANI.DAT", b"")], "Empty ZIP resource: ANI.DAT")
    symlink = zipfile.ZipInfo("ani.dat")
    symlink.create_system = 3
    symlink.external_attr = (stat.S_IFLNK | 0o777) << 16
    check(resources(skip=("ANI.DAT",)) + [(symlink, b"target")], "Missing ZIP resource: ANI.DAT")
    check(resources("../"), "Missing ZIP resource: ANI.DAT")
    check(resources() + [("./ANI.DAT", DAT)], "Duplicate ZIP resource: ANI.DAT")
    check(resources() + resources("other/"), "multiple complete resource directories")
    check(resources(), "Unsupported ZIP compression: ANI.DAT", compression=zipfile.ZIP_BZIP2)
    check(resources() + [(f"extra/{i}", b"") for i in range(4096)], "more than 4096 entries")
    check(resources(skip=("ANI.DAT",)) + [("ani.dat", b"corrupt required entry")],
          "Cannot decompress or verify ZIP resource: ANI.DAT", corrupt=b"corrupt required entry")

    # 两个不同的包使用相同长度和修改时间，模拟在设置页停留期间替换文件。
    for path, omit in (("current.zip", False), ("replacement.zip", True)):
        with zipfile.ZipFile(work / path, "w") as out:
            for name, data in resources():
                out.writestr("xx.dat" if omit and name == "bg.dat" else name, data)
        os.utime(work / path, (1700000000, 1700000000))
    assert (work / "current.zip").stat().st_size == (work / "replacement.zip").stat().st_size
    subprocess.run([executable, "--replace-zip"], cwd=work, check=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="fd2-game-zip-") as temporary:
        run(Path(sys.argv[1]).resolve(strict=True), Path(temporary))
