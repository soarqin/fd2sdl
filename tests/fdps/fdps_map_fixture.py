"""Check MAP/COD pairing and decoding through the read-only archive tool."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

from fdps_resume_fixture import vfs


def metadata(deployment, templates):
    return bytes((0xA5, deployment, templates)) + bytes(128 + 26 * templates)


def coordinates(revision, rows):
    return struct.pack("<4sBHH", b"COD\0", revision, 9, len(rows)) + b"".join(
        struct.pack("<Hhh", *row) for row in rows
    )


def run(tool, build):
    original = (Path(__file__).resolve().parents[2] / "original_game").resolve()
    if build.is_relative_to(original):
        raise ValueError("artifact path inside original resources")
    rows = [(0xFACE, -32768, 32767), (0x9090, 13, -1)]
    dat, cod = metadata(1, 1), coordinates(1, rows)
    digest = zlib.crc32(b"".join(struct.pack("<Iii", *row) for row in rows))

    with tempfile.TemporaryDirectory(prefix="fdps-map-check-", dir=build) as temporary:
        work = Path(temporary).resolve(strict=True)
        assert work.is_relative_to(build)
        archive = work / "maps.vfs"

        def check(entries, code=0):
            payload = vfs(entries)
            archive.write_bytes(payload)
            result = subprocess.run([tool, archive], capture_output=True, encoding="utf-8", timeout=10)
            assert result.returncode == code, result
            assert archive.read_bytes() == payload
            return result.stdout if code == 0 else result.stderr

        assert check({
            "MAP02.DAT": dat,
            "MAP02.COD": cod,
            "MAP31.DAT": dat + b"\xA1" * 26,
            "MAP31.COD": coordinates(16, rows),
            "OTHER.DAT": b"unrelated",
        }).splitlines() == [
            f"MAP02 templates=1 deployment=1 positions=2 revision=01 crc32={digest:08x}",
            f"MAP31 templates=1 deployment=1 positions=2 revision=10 crc32={digest:08x}",
        ]
        assert "invalid MAP02.DAT" in check({"MAP02.DAT": dat[:-1], "MAP02.COD": cod}, 1)
        assert "invalid MAP02.DAT" in check({"MAP02.COD": cod}, 1)
        assert "invalid MAP02.COD" in check({"MAP02.DAT": dat}, 1)
        assert "invalid MAP02.COD" in check({"MAP02.DAT": dat, "MAP02.COD": cod[:-1]}, 1)
        unsupported = coordinates(2, rows)
        assert "invalid MAP02.COD" in check({"MAP02.DAT": dat, "MAP02.COD": unsupported}, 1)
        short = coordinates(16, rows[:1])
        assert "has 1 positions, needs 2" in check({"MAP02.DAT": dat, "MAP02.COD": short}, 1)
        assert "No MAP/COD pairs" in check({"OTHER.DAT": b"unrelated"}, 1)


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
