"""Check event map references through the read-only archive tool."""
from pathlib import Path
import subprocess
import sys
import tempfile

from fdps_resume_fixture import vfs


def run(tool, build):
    original = (Path(__file__).resolve().parents[2] / "original_game").resolve()
    if build.is_relative_to(original):
        raise ValueError("artifact path inside original resources")

    # 可变长度记录的参数含同样的字节，只有命令位置上的 0x11 应计入引用。
    script = bytes.fromhex(
        "01 03 04 02 11 2e 00 ff "
        "02 07 01 11 37 "
        "09 02 11 34 "
        "10 01 01 11 ff "
        "11 2e 08 ab 11 ff 00 11 34"
    )
    scripts = vfs({"intro.DAT": script, "other.SAF": b"\x11\x2e", "win.dat": b"\x07\xff\x11\x02\x00"})
    field_blob = vfs({"MAP02.DAT": b"map", "MAP46.DAT": b"map", "map46.cod": b"cod"})
    expected = [
        "intro.DAT offset=0x16 stage=46 map=present cod=present",
        "intro.DAT offset=0x1a stage=255 map=missing cod=missing",
        "win.dat offset=0x2 stage=2 map=present cod=missing",
        "scripts=2 transfers=3 unresolved=2 trailing_bytes=2",
    ]

    with tempfile.TemporaryDirectory(prefix="fdps-events-", dir=build) as directory:
        work = Path(directory).resolve(strict=True)
        assert work.is_relative_to(build)
        archive, field = work / "fixtures.vfs", work / "field.vfs"
        field.write_bytes(field_blob)

        def check(payload, *paths, error=None, opcodes=False):
            archive.write_bytes(payload)
            options = ["--opcodes"] if opcodes else []
            result = subprocess.run([tool, *options, archive, *paths], capture_output=True, encoding="utf-8", timeout=10)
            assert archive.read_bytes() == payload and field.read_bytes() == field_blob
            if error:
                assert result.returncode == 1 and error in result.stderr, result
            else:
                assert result.returncode == 0 and not result.stderr, result
            return result.stdout.splitlines()

        assert check(scripts, field) == expected
        assert check(vfs({"iconani.vfs": scripts, "FIELD.VFS": field_blob})) == expected
        counts = {0: 2, 1: 1, 2: 1, 7: 1, 8: 1, 9: 1, 16: 1, 17: 3}
        inventory = [f"opcode=0x{op:02x} count={counts.get(op, 0)}" for op in [*range(22), 97, 98, 99]]
        assert check(scripts, field, opcodes=True) == expected + inventory
        assert check(vfs({"iconani.vfs": scripts, "FIELD.VFS": field_blob}), opcodes=True) == expected + inventory
        check(vfs({"ICONANI.VFS": scripts}), error="Cannot read FIELD.VFS directory")
        check(vfs({"ICONANI.VFS": b"VFS\x01", "FIELD.VFS": field_blob}), error="Cannot read nested ICONANI.VFS directory")
        check(vfs({"ICON0000.SAF": b"unused"}), field, error="No script DAT entries")
        for payload, error in (
            (b"", "BAD.DAT is empty"),
            (b"\x11", "offset 0x0 has truncated command 0x11"),
            (b"\x10\x01", "offset 0x0 has truncated command 0x10"),
            (b"\x63\x01\x01\x02\x02\x15\x00", "offset 0x1 has truncated command 0x01"),
            (b"\x16\x00", "offset 0x0 has unknown command 0x16"),
            (b"\xff\x00", "offset 0x0 has unknown command 0xff"),
            (b"\x03\x01", "BAD.DAT is missing its script terminator"),
        ):
            check(vfs({"BAD.DAT": payload}), field, error=error)

        usage = subprocess.run([tool], capture_output=True, encoding="utf-8", timeout=10)
        assert usage.returncode == 2 and "ICONANI.VFS FIELD.VFS" in usage.stderr, usage


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
