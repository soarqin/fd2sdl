"""不依赖游戏资料的跨平台存档判据测试。"""
from hashlib import sha256
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from fd2_save_checks import crypt
try:
    import PIL
except ModuleNotFoundError:
    PIL = None


class PlatformSave(unittest.TestCase):
    def setUp(self):
        from fd2_platform_save import validate_save_chain
        self.validate = validate_save_chain
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.files = [Path(directory.name) / f"{x}.sav" for x in (6, 5, 4)]
        self.plain = bytearray(0x59cb)
        self.plain[0x30c3:0x30cd] = bytes((1, 12, 0, 0, 13, 6, 14, 6, 1, 4))
        self.plain[0x12a3 + 2] = 7  # 读档时应重建为首个 class。
        self.write(0)
        self.plain[0x12a3 + 2] = 0
        self.write(1)
        self.write(2)

    def write(self, index):
        self.plain[0x30c8] = self.plain[0x30ca] = 6 - index
        self.plain[-4:] = sum(self.plain[:-4]).to_bytes(4, "little")
        self.files[index].write_bytes(crypt(self.plain))

    def test_two_successive_loads(self):
        chain = self.validate(*self.files)
        self.assertEqual([row["cursor"] for row in chain], [[6, 14], [5, 14], [4, 14]])
        self.assertEqual([row["sha256"] for row in chain], [sha256(f.read_bytes()).hexdigest() for f in self.files])

    def test_repeated_or_unrelated_save(self):
        with self.assertRaises(AssertionError):
            self.validate(*self.files[:2], self.files[1])
        self.plain[32] ^= 1
        self.write(2)
        with self.assertRaises(AssertionError):
            self.validate(*self.files)

    def test_invalid_start_and_occupied_cell(self):
        with self.assertRaises(ValueError):
            self.validate(*reversed(self.files))
        self.plain[0x12a3:0x12a5] = bytes((4, 14))
        self.write(0)
        with self.assertRaisesRegex(ValueError, "empty"):
            self.validate(*self.files)

    def test_reject_wrong_class_and_bad_checksum(self):
        self.plain[0x12a3 + 2] = 5
        self.write(1)
        with self.assertRaisesRegex(AssertionError, "cache class"):
            self.validate(*self.files)
        self.files[1].write_bytes(bytes(0x59cb))
        with self.assertRaisesRegex(AssertionError, "checksum"):
            self.validate(*self.files)

    def run_windows_sequence(self, launch, work):
        windows = Path(__file__).resolve().parents[2] / "tests/platform/windows"
        with patch.object(sys, "path", [str(windows), *sys.path]):
            import fd2_active_save as runner
        with (patch.object(runner, "checked_runs_root", return_value=self.files[0].parent.resolve()),
              patch.object(runner, "round_assets", return_value={}),
              patch.object(runner, "title_templates", return_value={3: []}),
              patch.object(runner, "launch", side_effect=launch)):
            return runner.run(self.files[0], self.files[1], self.files, work)

    @unittest.skipUnless(PIL is not None, "Windows 窗口存档脚本依赖 Pillow")
    def test_windows_same_file_across_launches(self):
        work = self.files[0].parent.resolve() / "run"
        calls = []

        def launch(game, driver, directory, save, source, x, assets, titles):
            index = len(calls)
            self.assertEqual(save, work / "FD2.SAV")
            self.assertEqual(x, 6-index)
            self.assertEqual(source, self.files[0] if not index else work / "1/measured.SAV")
            self.assertEqual(save.read_bytes(), self.files[index].read_bytes())
            directory.mkdir()
            data = self.files[index+1].read_bytes()
            save.write_bytes(data)
            (directory / "measured.SAV").write_bytes(data)
            calls.append(x)
            return dict(output_sha256=sha256(data).hexdigest())

        self.assertTrue(self.run_windows_sequence(launch, work)["passed"])
        self.assertEqual(calls, [6, 5])
        with self.assertRaises(ValueError):
            self.run_windows_sequence(launch, work)
        self.assertEqual(calls, [6, 5])

    @unittest.skipUnless(PIL is not None, "Windows 窗口存档脚本依赖 Pillow")
    def test_windows_missing_write_stops_before_next_launch(self):
        work = self.files[0].parent.resolve() / "run"
        # 回执声称成功，实际没有写盘。
        def no_write(*args):
            return dict(output_sha256=sha256(self.files[1].read_bytes()).hexdigest())

        with self.assertRaisesRegex(AssertionError, "save 1"):
            self.run_windows_sequence(no_write, work)
        report = json.loads((work / "active-save.json").read_bytes())
        self.assertFalse(report["passed"])
        self.assertEqual(len(report["attempts"]), 1)

    def test_pure_logic_tools_import_without_pillow(self):
        import subprocess
        code = (
            "import sys; sys.modules['PIL'] = None; "
            "sys.path.insert(0, 'tools'); "
            "import audit_fd2_checkpoints, audit_fd2_event_series, audit_fd2_flow_trace, "
            "fd2_manual_interop, fd2_platform_save, summarize_fd2_story_frames"
        )
        subprocess.run([sys.executable, "-B", "-c", code],
                       cwd=Path(__file__).resolve().parents[2], check=True)
