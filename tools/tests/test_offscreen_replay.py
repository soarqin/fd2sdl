"""回放的输入顺序、画面、原版身份与产物隔离。无需安装游戏或打开窗口。"""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/platform"))
import replay


class ReplayTest(unittest.TestCase):
    def test_numeric_response_cannot_match_a_longer_value(self):
        log = "field state: remaining=40\noffscreen video=0 window=0\n"
        with self.assertRaisesRegex(ValueError, "remaining=4"):
            replay.check_log(log, [], ["remaining=4"])
        replay.check_log(log + "field state: remaining=4 phase=2\n", [], ["remaining=4"])

    def test_queued_input_is_not_a_response(self):
        steps = ["title/0=DOWN", "title/1=END"]
        log = "frame 0 title/0\ndelivered 0 DOWN\nframe 1 title/1\ndelivered 1 END\n"
        with self.assertRaisesRegex(ValueError, "offscreen renderer"):
            replay.check_log(log, steps, ["title/0", "title/1"])
        log += "offscreen video=0 window=0\n"
        replay.check_log(log, steps, ["title/0", "title/1"])
        for wrong in (log.replace("title/1", "title/0"), log.replace("delivered 1 END", ""),
                      log + "delivered 0 DOWN\n"):
            with self.assertRaises(ValueError):
                replay.check_log(wrong, steps, [])
        with self.assertRaises(ValueError):
            replay.check_log(log, steps, ["title/1", "title/0"])

    def test_no_stale_ready_after_attack(self):
        _, steps, expected = replay.field_replay("attack")
        lines = []
        for i, step in enumerate(steps):
            point, key = step.split("=")
            lines.extend((f"frame {i} {point}", f"delivered {i} {key}"))
        log = "\n".join([*expected[:2], *lines[:22], *expected[3:7], *lines[22:], expected[-1]])
        with self.assertRaisesRegex(ValueError, "input ready"):
            replay.check_log(log, steps, expected)

    def test_frames_have_fixed_size_content_and_order(self):
        with tempfile.TemporaryDirectory() as folder:
            frame = Path(folder) / "frame.rgba"
            for raw in (bytes(4), bytes(320 * 200 * 4)):
                frame.write_bytes(raw)
                with self.assertRaises(ValueError):
                    replay.check_frame(frame, "field", None)
            frame.write_bytes(bytes(range(256)) * 1000)
            digest = replay.check_frame(frame, "field", None)
            with self.assertRaisesRegex(ValueError, "title mismatch"):
                replay.check_frame(frame, "title/0", "empty")
            frames = [dict(sha256=digest), dict(sha256="00"*32)]
            expected = replay.check_sequence("title", frames)
            with patch.dict(replay.FIELD_FRAME_HASHES, wait=expected):
                replay.check_sequence("wait", frames)
                with self.assertRaises(ValueError):
                    replay.check_sequence("wait", frames[::-1])

    def test_output_cannot_be_inside_read_only_input(self):
        with tempfile.TemporaryDirectory() as folder:
            parent = Path(folder) / "original_game"
            parent.mkdir()
            for path in (parent, parent / ".." / "original_game" / "run"):
                with self.assertRaises(ValueError):
                    replay.work_directory(path, [parent], "case-")
            self.assertFalse(list(parent.iterdir()))

    def test_saved_title_has_no_dependency_on_a_player_save(self):
        from fdps_save_fixture import title_save
        sys.path.insert(0, str(ROOT / "tools"))
        from fd2_save_checks import decode_save, META

        with tempfile.TemporaryDirectory() as folder:
            save = Path(folder) / "FDE.SAV"
            save.write_bytes(title_save())
            data = decode_save(save)
            self.assertEqual(data[META:META + 3], bytes((1, 1, 0)))
            self.assertEqual(data[META + 9], 1)
            self.assertEqual([data[i] for i in (0x3B2B, 0x4553, 0x4F7B)], [255] * 3)
            self.assertEqual(title_save(), save.read_bytes())

    def test_guest_must_match_the_title_and_checkpoint_count(self):
        for case, count in (("with-save", 10), ("empty", 9)):
            with self.assertRaisesRegex(ValueError, "wrong guest"):
                replay.run("fdps", "title", ROOT, ROOT, guest={"case": case, "rgba": [b""] * count})
        with self.assertRaisesRegex(ValueError, "title comparison"):
            replay.run("fd2", "wait", ROOT, ROOT, guest={})
        with self.assertRaisesRegex(ValueError, "invalid replay"):
            replay.run("fd2", "title-saved", ROOT, ROOT)
