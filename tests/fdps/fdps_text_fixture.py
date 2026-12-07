"""Check FDETXT offsets, token boundaries and dialogue bindings."""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from fdps_resume_fixture import text_table as text, vfs


def run(tool, dialogue_test, build):
    original = (Path(__file__).resolve().parents[2] / "original_game").resolve()
    if build.is_relative_to(original):
        raise ValueError("artifact path inside original resources")
    with tempfile.TemporaryDirectory(prefix="fdps-text-check-", dir=build) as temporary:
        work = Path(temporary).resolve(strict=True)
        assert work.is_relative_to(build)
        archive = work / "text.vfs"

        def check(entries, code=0, executable=tool):
            payload = vfs(entries)
            archive.write_bytes(payload)
            result = subprocess.run([executable, archive], capture_output=True, encoding="utf-8", timeout=10)
            assert result.returncode == code, result
            assert archive.read_bytes() == payload
            return result.stdout if code == 0 else result.stderr

        dialogue = text((1, -2, -3, -4, -5, -6, -17, 123, -18, 9, -1, -19), (0, -1))
        font = bytes(64)
        assert check({"FDETXT.FON": font, "FDETXT00.TXT": dialogue, "fdetxt01.txt": text((-1,))}).splitlines() == [
            "FDETXT.FON glyphs=2",
            "FDETXT00.TXT fragments=2 glyphs=2 controls=7 arguments=2",
            "FDETXT01.TXT fragments=1 glyphs=0 controls=0 arguments=0",
        ]
        assert "invalid FDETXT.FON" in check({"FDETXT00.TXT": dialogue}, 1)
        assert "invalid FDETXT.FON" in check({"FDETXT.FON": font[:-1], "FDETXT00.TXT": dialogue}, 1)
        assert "No FDETXT entries" in check({"FDETXT.FON": font}, 1)

        def invalid(content, message):
            assert message in check({"FDETXT.FON": font, "FDETXT04.TXT": content}, 1)

        invalid(text((-1,))[:-1], "Invalid FDETXT04.TXT offset table")
        invalid(b"\x00\x80" + bytes(0x8000), "Invalid FDETXT04.TXT offset table")
        invalid(struct.pack("<4H", 4, 4, 0xffff, 0xffff), "Invalid FDETXT04.TXT extent for fragment 0")
        invalid(struct.pack("<4H", 4, 7, 0xffff, 0xffff), "Invalid FDETXT04.TXT offset for fragment 1")
        invalid(text((2, -1)), "fragment 0 glyph 2 is out of range")
        invalid(text((-19, -1)), "fragment 0 has unknown control 0xffed")
        invalid(text((-17,), (-1,)), "fragment 0 is missing a speaker argument")
        invalid(text((-18, -1)), "fragment 0 is unterminated")

        print(check({
            "FDETXT.FON": bytes(16 * 32),
            "FDETXT00.TXT": text((-1,), (1, -5, -3, 2, -1), (-6, -2, -1), (-4, -1), (-18, 3, 4, -1)),
            "DIALOGUE.TXT": text((-4, -5, 0, -1)),
            "EMPTY.TXT": text((-4, -1)),
            "NUMBER.TXT": text((-6, -1)),
            "SPEAKER.TXT": text((*((1,) * 31), -17, -4, 2, -2, 3, -4, -3, 5, -17, 9, -1)),
            "SPKRANGE.TXT": text((-18, 4, 1, -1)),
            "SPKSHORT.TXT": text((-18,), (-1,)),
        }, executable=dialogue_test), end="")


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
