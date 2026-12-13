"""同时间戳诊断的独立样本不能扩大主序列或补记一次成功。"""
from hashlib import sha256
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
try:
    from PIL import Image
except ModuleNotFoundError:
    Image = None


@unittest.skipUnless(Image, "连续 WGC 图像判据依赖 Pillow")
class DuplicateSamples(unittest.TestCase):
    def setUp(self):
        from verify_fd2_defeat_frames import duplicate_rows
        self.check = lambda: list(duplicate_rows(self.samples, self.frames, self.summary))
        common = dict(pid=31, hwnd="0x71", client_width=320, client_height=200,
                      content_width=326, content_height=240, crop_x=3, crop_y=32)
        self.frames = [dict(common, index=0, file="frame00000.png", wgc_timestamp_100ns=70,
                            poll_started_qpc=60, png_finished_qpc=80),
                       dict(common, index=1, file="frame00001.png", wgc_timestamp_100ns=170,
                            poll_started_qpc=150, png_finished_qpc=180)]
        self.samples = [dict(common, index=0, same_timestamp_as_frame=0, file="sample00000.png",
                             wgc_timestamp_100ns=70, poll_started_qpc=84, poll_finished_qpc=89,
                             arrival_qpc=90, copy_finished_qpc=93, png_finished_qpc=99)]
        self.summary = dict(duplicate_samples_saved=1, duplicate_timestamps_skipped=2)

    def test_wrong_file_or_owner(self):
        from unittest.mock import patch
        self.assertEqual(self.check(), [(self.frames[0], self.samples[0])])
        for key, value in (("hwnd", "0x99"), ("pid", 4), ("crop_y", 1), ("client_width", 321),
                           ("wgc_timestamp_100ns", 71), ("same_timestamp_as_frame", -1),
                           ("file", "../frame00000.png")):
            with self.subTest(key=key), patch.dict(self.samples[0], {key: value}):
                with self.assertRaises(ValueError):
                    self.check()

    def test_missing_or_over_budget(self):
        for count in (0, 2, 33):
            self.summary["duplicate_samples_saved"] = count
            with self.assertRaises(ValueError):
                self.check()

    def test_arrival_order(self):
        from unittest.mock import patch
        for key, value in (("poll_started_qpc", 79), ("copy_finished_qpc", 87), ("png_finished_qpc", 151)):
            with self.subTest(key=key), patch.dict(self.samples[0], {key: value}):
                with self.assertRaisesRegex(ValueError, "arrival"):
                    self.check()
        self.samples.append(dict(self.samples[0], index=1, file="sample00001.png"))
        self.summary["duplicate_samples_saved"] = 2
        with self.assertRaisesRegex(ValueError, "arrival"):
            self.check()

    def test_different_pixels_at_same_timestamp_do_not_reclassify_timeout(self):
        from verify_fd2_defeat_frames import diagnose, series_index, sha
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp).resolve()
            series = path / "finish-series"
            extra = series / "same-time"
            extra.mkdir(parents=True)
            game, driver = path / "game.bin", path / "driver.bin"
            game.write_bytes(b"game")
            driver.write_bytes(b"driver")
            log = path / "game.log"
            log.write_text("field battle: defeat")
            summary = dict(self.summary, pid=31, hwnd="0x71", ok=True, frame_limit=10, frames=2, max_ms=80, interval_ms=1,
                           backend="WGC-HWND-session", ready_published=True, session_started=True,
                           stop_reason="stop", hresult=0, color_filter=False,
                           first_wgc_timestamp_100ns=70, last_wgc_timestamp_100ns=170)
            ready = dict(hwnd="0x71", pid=31, first_index=0, wgc_timestamp_100ns=70)
            for row, color in zip(self.frames, (10, 200)):
                Image.new("RGB", (320, 200), (color, 0, 0)).save(series / row["file"])
            full = Image.new("RGB", (320, 200), (100, 0, 0))
            full.save(extra / self.samples[0]["file"])
            (extra / "samples.jsonl").write_text(json.dumps(self.samples[0]) + "\n")
            (series / "frames.jsonl").write_text("".join(json.dumps(f) + "\n" for f in self.frames))
            (series / "ready.json").write_text(json.dumps(ready))
            (series / "summary.json").write_text(json.dumps(summary))
            (path / "finish-series.stdout.json").write_text(json.dumps(summary))
            frames = series_index(series, summary, ready, 31, frame_limit=10)
            helper = dict(command=[str(driver), "run-job", "60000", str(driver), "capture-series", "31",
                                   str(series), "80", "1", "10"], summary=summary, cleaned=True, forced_cleanup=False,
                          exit_code=0, job=dict(timed_out=0, residual=0, forced=0, worker_exit=0))
            report = dict(kind="sdl", original_unchanged=True, collected=False, error="timeout", series_helper=helper,
                          source=dict(defeat_slot=17, fixture_sha256="seed"), pre_start_save="seed",
                          exe_sha256=sha(game), driver_sha256=sha(driver),
                          processes=[dict(pid=31, command=[str(game), "--no-config"], settings_identity="none",
                                          cleaned=True, forced_cleanup=False, exit_code=0, log=str(log))],
                          continuous_wgc=dict(ready=ready, summary=summary, frames=frames),
                          checkpoints=[dict(name="armed", pid=31, series_frame=frames[0])])
            (path / "report.json").write_text(json.dumps(report))
            templates = {sha256(full.tobytes()).hexdigest(): 0}, "second"
            review = diagnose(path, game, driver, templates)
            self.assertEqual(review["additional_full_brightness"], [0])
            self.assertFalse(review["collected"])
            self.assertEqual(review["checkpoints"], ["armed"])
            self.assertEqual(review["error"], "timeout")
            self.assertEqual(len((series / "frames.jsonl").read_text().splitlines()), 2)
            helper["job"]["residual"] = 1
            (path / "report.json").write_text(json.dumps(report))
            with self.assertRaisesRegex(ValueError, "helper"):
                diagnose(path, game, driver, templates)
            driver.write_bytes(b"replaced")
            with self.assertRaisesRegex(ValueError, "owned"):
                diagnose(path, game, driver, templates)

    def test_live_sample_keeps_next_frame_and_requires_its_own_receipt(self):
        from verify_fd2_defeat_frames import live_defeat_sample, verified_defeat_sample
        from run_g4_detail_check import series_checkpoint
        from unittest.mock import Mock
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp).resolve()
            series = root / "finish-series"
            extra = series / "same-time"
            extra.mkdir(parents=True)
            for row, red in zip(self.frames, (10, 200)):
                Image.new("RGB", (320, 200), (red, 0, 0)).save(series / row["file"])
            sample = self.samples[0]
            image = extra / sample["file"]
            Image.new("RGB", (320, 200), (100, 0, 0)).save(image)
            table = extra / "samples.jsonl"
            table.write_text(json.dumps(sample) + "\n")
            lines = [(json.dumps(f)+"\n").encode() for f in self.frames]
            (series / "frames.jsonl").write_bytes(b"".join(lines))
            self.assertIsNone(live_defeat_sample(series, lines, 1, lambda _: False))
            capture = Mock(artifacts=root)
            capture.process.pid = 31
            capture.process.poll.return_value = None
            ready = dict(first_index=0, wgc_timestamp_100ns=70, hwnd="0x71", pid=31)
            scope = dict(directory=series, process=capture.process, ready=ready, after=None)
            points = []
            for name, value, hook in (("defeat", 100, live_defeat_sample), ("game-over", 200, None)):
                series_checkpoint(capture, scope, name, lambda f: {"kind": name} if
                                  f.getpixel((0, 0))[0] == value else None, points, timeout=2,
                                  uniform_pixels=True, between=hook)
            self.assertEqual(scope["after"]["index"], 1)
            self.assertEqual(points[1]["series_frame"]["file"], "frame00001.png")
            source = points[0]["series_frame"]
            self.assertEqual(verified_defeat_sample(series, self.frames, self.summary, source), (0, image))
            for change in (dict(sha256="old"), dict(index=-1), dict(pid=32), dict(path=str(series))):
                with self.assertRaises(ValueError):
                    verified_defeat_sample(series, self.frames, self.summary, dict(source, **change))
            table.write_text(json.dumps(dict(sample, poll_started_qpc=75)) + "\n")
            with self.assertRaisesRegex(ValueError, "arrival"):
                live_defeat_sample(series, lines, 1, lambda _: True)
