"""空档 START 回执的离线反例。"""
from copy import deepcopy
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
try:
    from PIL import Image
except ModuleNotFoundError:
    Image = None


@unittest.skipUnless(Image is not None, "WGC 画面对照需要 Pillow")
class OpeningEvidenceTest(unittest.TestCase):
    def test_recording_keys_are_bound_to_confirmed_window_and_interval(self):
        from fd2_opening_evidence import check_window_steps
        steps = [("title", None), ("restored", "ENTER"), ("focused", "Z")]
        points = [dict(kind="checkpoint", name=name, pid=7, time=4*i)
                  for i, (name, _) in enumerate(steps)]
        owner = dict(pid=7, backend="PostMessageW HWND", hwnd="0x11", ok=True, key_down_sent=True,
                     key_up_sent=True, foreground_guard_ok=True, noactivate_verified=True)
        inputs = [dict(pid=7, delivery=dict(owner), key=key, time=when) for key, when in
                  [("ENTER", 1), ("HOST_W", 5), ("Z", 6), ("HOST_W", 9)]]

        def check(events, first="restored"):
            job = dict(pid=7, cleaned=True, forced_cleanup=False, exit_code=0)
            report = dict(kind="original", checkpoints=points, inputs=events, processes=[job])
            rows = [dict(event, accepted=True, transport_ok=True) for event in events]
            return check_window_steps(report, rows, steps, native_audio_after=first)

        self.assertEqual(check(inputs), points)
        with self.assertRaises(AssertionError):
            check(inputs, None)
        for change in (lambda r: r[1].update(time=3), lambda r: r[-1].update(time=7),
                       lambda r: r[1]["delivery"].update(hwnd="0x12"), lambda r: r.pop(),
                       lambda r: r.insert(2, r[1])):
            wrong = deepcopy(inputs)
            change(wrong)
            with self.assertRaises(AssertionError):
                check(wrong)

    def test_receipt_ownership_and_input_order(self):
        from fd2_opening_evidence import check_sequence, route

        pages = [dict(stage=32, fragment=0)] * 2
        points, events, rows = [], [], []
        receipt = dict(pid=17, backend="PostMessageW HWND", hwnd="0x11", ok=True,
                       key_down_sent=True, key_up_sent=True, foreground_guard_ok=True,
                       noactivate_verified=True)
        for i, (name, key) in enumerate(route(pages)):
            points.append(dict(kind="checkpoint", name=name, pid=17, time=i*2))
            if key:
                events.append(dict(key=key, time=i*2-1, pid=17, delivery=receipt))
                rows.append(dict(**events[-1], accepted=True, transport_ok=True))
        record = dict(kind="sdl", collected=True, original_unchanged=True, pre_start_save=None,
                      title_menu_count=1, load_available=False, exe_sha256="expected",
                      processes=[dict(pid=17, cleaned=True, forced_cleanup=False, exit_code=0,
                                      settings_identity="none", command=["app", "--no-config"])],
                      checkpoints=points, inputs=events)
        self.assertEqual(check_sequence(record, pages, rows, "sdl", "expected"), points)
        for change in (
            lambda r: r.update(exe_sha256="other"),
            lambda r: r.update(pre_start_save="old"),
            lambda r: r["processes"][0].update(cleaned=False),
            lambda r: r["processes"][0].update(forced_cleanup=True),
            lambda r: r["checkpoints"].pop(2),
            lambda r: r["checkpoints"].reverse(),
            lambda r: r["checkpoints"][1].update(time=1),
            lambda r: r["inputs"][0].update(key="ESC"),
            lambda r: r["inputs"][0]["delivery"].update(pid=19),
        ):
            modified = deepcopy(record)
            change(modified)
            with self.assertRaises(AssertionError):
                check_sequence(modified, pages, rows, "sdl", "expected")
        with self.assertRaises(AssertionError):
            check_sequence(record, pages, rows[:-1], "sdl", "expected")
        for field in ("key_up_sent", "foreground_guard_ok", "noactivate_verified"):
            altered, receipts = deepcopy((record, rows))
            altered["inputs"][0]["delivery"][field] = False
            with self.assertRaisesRegex(AssertionError, "wrong input"):
                check_sequence(altered, pages, receipts, "sdl", "expected")

    def test_integer_scale_requires_every_pixel(self):
        from fd2_opening_evidence import logical_frame

        with tempfile.TemporaryDirectory() as tmp:
            frame = Path(tmp) / "screen.bmp"
            raw = Image.new("RGB", (640, 400))
            raw.save(frame)
            self.assertEqual(logical_frame(frame)[0].size, (320, 200))
            raw.putpixel((0, 0), (0, 1, 0))
            raw.save(frame)
            with self.assertRaisesRegex(AssertionError, "non-uniform"):
                logical_frame(frame)

    def test_single_pixel_and_first_save_differences(self):
        from fd2_opening_evidence import (compare_runs, DEPLOYED_UNWRITTEN, ROSTER_UNWRITTEN,
                                         TEMPLATE_UNWRITTEN)
        from fd2_opening_oracle import META, measurement

        plain = bytearray([255]) * 0x59cb
        plain[0] = 0
        plain[0x8a3 + 4*80:0x12a3] = bytes(28*80)
        for start, count, offsets in ((0x8a3, 4, ROSTER_UNWRITTEN), (0x12a3, 4, DEPLOYED_UNWRITTEN),
                                      (0x12a3 + 4*80, 8, TEMPLATE_UNWRITTEN)):
            for index in range(count):
                for offset in offsets:
                    plain[start + 80*index + offset] = 0
        plain[META:META+14] = bytes([1,12,0,0,13,6,14,6,1,4,0,0,0,0])
        state = measurement(plain, None, dict(inferred_camera=[0,13], focus_screen=[172,28]),
                            dict(first_focus_world=[7,14], actors=[]))
        a = [dict(name="title", rgb_sha256="a")], state, plain
        b = deepcopy(a)
        with tempfile.TemporaryDirectory() as tmp:
            ref, sdl = Path(tmp) / "ref", Path(tmp) / "sdl"
            ref.mkdir()
            sdl.mkdir()
            self.assertTrue(compare_runs(ref, sdl, a, b)["ok"])
            a[2][0x8a3 + 0x17] = 99
            self.assertTrue(compare_runs(ref, sdl, a, b)["ok"])
            b[2][0x8a3 + 0x17] = 99
            self.assertFalse(compare_runs(ref, sdl, a, b)["ok"])
            a[2][0x8a3 + 0x17] = b[2][0x8a3 + 0x17] = 0
            b[2][0x12a3 + 79] = 1
            b[2][0x59c6] = 2
            result = compare_runs(ref, sdl, a, b)
            self.assertFalse(result["ok"])
            self.assertEqual(result["save_differences"], [
                ["units", "0x12f2", 255, 1], ["empty_slots", "0x59c6", 255, 2]])
            self.assertEqual(result["all_save_byte_differences"], 2)
            b[2][:] = plain
            b[0][0]["rgb_sha256"] = "b"
            frame = Image.new("RGB", (320, 200))
            frame.resize((640, 400)).save(ref / "title.bmp")
            frame.putpixel((319, 199), (0, 1, 0))
            frame.resize((960, 600), Image.Resampling.NEAREST).save(sdl / "title.bmp")
            result = compare_runs(ref, sdl, a, b)
            self.assertFalse(result["ok"])
            self.assertEqual(result["frame_differences"], [
                dict(name="title", bbox=(319, 199, 320, 200), pixels=1)])

    def test_first_save_only_assumes_empty_slot_markers(self):
        from fd2_opening_oracle import META, measurement

        save = bytearray([0xa7]) * 0x59cb
        save[0] = 0
        save[META:META+14] = bytes([1,12,0,0,13,6,14,6,1,4,0,0,0,0])
        first = dict(inferred_camera=[0,13], focus_screen=[172,28])
        expected = dict(first_focus_world=[7,14], actors=[])
        for i in range(4):
            with self.assertRaisesRegex(AssertionError, "empty slots"):
                measurement(save, None, first, expected)
            save[0x312b + i*0xa28 + 0xa00] = 255
        self.assertTrue(measurement(save, None, first, expected)["first_save"])
        before = save.copy()
        save[0x312b] ^= 1
        with self.assertRaisesRegex(AssertionError, "manual slots"):
            measurement(save, before, first, expected)

    def test_reload_must_preserve_fresh_and_unknown_bytes(self):
        from run_original_load import META, UNITS, check_active_load_measurement

        def fix_checksum(record):
            record[-4:] = sum(record[:-4]).to_bytes(4, "little")
            return bytes(record)

        source = bytearray([0xa5]) * 0x59cb
        source[META:META+10] = bytes((1, 12, 0, 0, 13, 6, 14, 6, 1, 4))
        for raw, identity in enumerate([0, 9, 4, 30] + [96]*8):
            source[UNITS + raw*80 + 7] = identity
        before = fix_checksum(source)
        saved = bytearray(before)
        saved[META+5] = saved[META+7] = 5
        for raw in range(12):
            saved[UNITS + raw*80 + 2] = min(raw, 4)
        steps = [("LEFT", (124, 28))]
        result = check_active_load_measurement(before, fix_checksum(saved), steps)
        self.assertEqual(len(result["cache_class_rewrites_verified"]), 12)
        for offset in (937, 0x8a3 + 0x17, UNITS + 0x28, UNITS + 12*80, 0x30c2, META+18,
                       0x312b, 0x59c6, META+5, UNITS + 11*80 + 2):
            with self.subTest(offset=hex(offset)):
                changed = saved.copy()
                changed[offset] ^= 1
                with self.assertRaises(AssertionError):
                    check_active_load_measurement(before, fix_checksum(changed), steps)
