"""Exercise the same prepared ZIP layout as the disc tool through the native media reader."""
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
from zipfile import ZIP_DEFLATED, ZIP_STORED, ZipFile

from disc_fixture import HDD_ASSETS, pack


def members(track1=b"audio 1", track2=b"audio 2"):
    files = dict.fromkeys((*HDD_ASSETS, "FDPS.EXE"), b"installed")
    for disc, last, audio in ((1, 22, track1), (2, 16, track2)):
        root = f"cd{disc}/"
        files[root + "PACK.VFS"] = pack(str(disc).encode())
        for clip in ("FD1", "FD2", "END"):
            for extension in ("VID", "AUD"):
                files[root + clip + "." + extension] = b"cutscene"
        for n in range(2, last + 1):
            files[root + f"audio/track{n:02}.ogg"] = audio
    return files


def write_zip(path, files, method=ZIP_DEFLATED):
    with ZipFile(path, "w", method) as archive:
        for name, content in files.items():
            archive.writestr(name, content)


def run(executable, artifacts):
    artifacts.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(prefix="fdps-zip-", dir=artifacts) as temporary:
        directory = Path(temporary)
        path = directory / "双盘.zip"

        def check(status, message):
            result = subprocess.run([executable, "--no-config", path], cwd=directory, capture_output=True)
            assert result.returncode == status and message in result.stdout + result.stderr, result

        files = {"backup/原版/" + name.swapcase(): content for name, content in members().items()}
        files["backup/原版/cd2/PACK1.VFS"] = b"ignored PACK1 payload"
        files["backup/原版/original.bin"] = b"irrelevant disc image"
        for method in (ZIP_DEFLATED, ZIP_STORED):
            write_zip(path, files, method)
            check(0, b"CD2: 15/15 audio tracks present")
        raw = path.read_bytes()
        path.write_bytes(raw.replace(b"ignored PACK1 payload", b"invalid PACK1 payload", 1))
        check(0, b"CD1: 21/21 audio tracks present")
        path.write_bytes(raw.replace(b"cutscene", b"bad data", 1))
        check(2, b"verify ZIP resource")

        valid = members()
        write_zip(path, {**valid, **{"copy/" + name: value for name, value in valid.items()}})
        check(2, b"multiple complete")
        valid["elsewhere/cd2/PACK.VFS"] = valid.pop("cd2/PACK.VFS")
        write_zip(path, valid)
        check(2, b"Missing ZIP resource")
        write_zip(path, {"disc1.cue": b"cue", "disc1.bin": b"bin"})
        check(2, b"Missing ZIP resource")

        # 只改所需成员的中央目录大小，无需分配 512 MiB 的测试数据。
        write_zip(path, members())
        raw = bytearray(path.read_bytes())
        central = raw.index(b"PK\x01\x02")
        struct.pack_into("<I", raw, central + 24, 512 * 1024 * 1024)
        path.write_bytes(raw)
        check(2, b"Uncompressed ZIP resources exceed 512 MiB")
        with path.open("ab") as stream:
            stream.truncate(512 * 1024 * 1024 + 1)
        check(2, b"ZIP exceeds 512 MiB")
        assert list(directory.iterdir()) == [path]


if __name__ == "__main__":
    run(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
