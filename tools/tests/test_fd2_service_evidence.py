"""用合成提示、名册和回执验证教会与商店判据，不读游戏资源。"""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
try:
    import PIL
except ModuleNotFoundError:
    PIL = None
try:
    import numpy as np
except ModuleNotFoundError:
    np = None


@unittest.skipUnless(PIL, "教会原资源判据依赖 Pillow")
class ServiceEvidence(unittest.TestCase):
    def test_title_release_and_repeat_prediction_are_independent(self):
        from verify_fd2_title_input import verify_timing
        receipt = dict(keys=1, sent=1, release=1, down_qpc=100, up_qpc=1276, qpc_frequency=1000,
                       key_up_sent=True, qpc_valid=True)
        event = dict(key="DOWN", requested_hold_ms=1176, delivery=receipt)
        point = dict(duration_ns=1176000000, predicted_makes=22, boundary_distance_ns=16000000, selected=1)
        verify_timing("DOWN", 1176, event, point, dict(selected=0))
        with self.assertRaises(ValueError):
            verify_timing("DOWN", 1176, event, point, dict(selected=1))
        event["requested_hold_ms"] = 80
        receipt["up_qpc"] = 180
        verify_timing("DOWN", 80, event, {}, {})
        for change in (dict(release=0), dict(up_qpc=179), dict(up_qpc=250), dict(qpc_frequency=0)):
            with self.assertRaises(ValueError):
                verify_timing("DOWN", 80, dict(event, delivery=dict(receipt, **change)), {}, {})

    def test_load_classes_include_hidden_records_and_leave_unrelated_bytes_intact(self):
        from verify_fd2_loot_records import loot, active_load_cache_classes, restored_state
        from fd2_g3_prepare_oracle import FILE_SIZE, valid_container
        plain = bytearray(FILE_SIZE)
        plain[loot.META+1] = 4
        for raw, identity in enumerate((0, 1, 0, 3)):
            plain[loot.UNITS + raw * loot.STRIDE + 7] = identity
        plain[loot.UNITS + loot.STRIDE + 5] = 1
        plain[-8] = 123
        plain = loot.checksum(plain)
        classes = list(active_load_cache_classes(plain))
        self.assertEqual(classes, [0, 1, 0, 2])
        output = valid_container(restored_state(plain, "loot-callback", classes))
        self.assertEqual(output[-8], 123)
        self.assertEqual(output[loot.UNITS + loot.STRIDE + 2], 1)
        self.assertEqual(output[loot.META+3:loot.META+9], bytes([2, 8, 5, 14, 3, 6]))
        with self.assertRaises(ValueError):
            restored_state(plain, "loot-callback", classes[:-1])
        with self.assertRaises(ValueError):
            restored_state(plain, "unknown", classes)

    @unittest.skipUnless(np is not None, "图块分析测试需要 NumPy")
    def test_lookup_analysis_requires_a_whole_tile_per_side(self):
        from analyze_fd2_item_frames import ground_change
        ground = np.zeros((24, 48), dtype=np.uint8)
        palette = np.array([[0, 0, 0], [1, 2, 3], [4, 5, 6]], dtype=np.uint8)
        tables = [np.array([1]), np.array([2])]
        left, right = (palette[t[ground]] for t in tables)
        right[0, 0] = 0
        self.assertEqual(ground_change(ground, palette, tables, (left, right), (0, 1)).sum(), 1151)
        self.assertFalse(ground_change(ground, palette, tables, (left, right), (0, None)).any())
        left[2, 24] = 0
        right[0, 24] = 0
        self.assertFalse(ground_change(ground, palette, tables, (left, right), (0, 1)).any())
        with self.assertRaises(ValueError):
            ground_change(ground, palette, tables, (left, right), (0, -1))

    def test_endpoint_does_not_imply_pair_or_ignore_cleanup(self):
        from verify_fd2_archived_events import inputs
        record = dict(probe_cases_passed=True, status="passed", cleanup_passed=True,
                      original_unchanged=True, fixture_unchanged=True, ok=False, sources_unchanged=True)
        with self.assertRaisesRegex(ValueError, "unverified sources or outcome"):
            inputs(Path("."), record)
        for field in ("cleanup_passed", "original_unchanged", "fixture_unchanged", "probe_cases_passed"):
            with self.assertRaisesRegex(ValueError, "incomplete endpoint"):
                inputs(Path("."), dict(record, **{field: False}), probe=True)

    def test_read_only_route_rejects_save_even_with_matching_summary(self):
        from verify_fd2_item_records import check_saves
        record = dict(copy_save_unchanged_after_cleanup=True)
        pair = dict(compare_saves=dict(unchanged=True, gameplay_terminal_values={"hp": 42}))
        root = ROOT / "build/test-artifacts/runs"
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root, prefix="item-receipt-") as tmp:
            directory = Path(tmp)
            with patch("verify_fd2_item_records.item.decode_save", return_value=bytes(0x59cb)):
                args = ("herb-injured", directory, directory, record, record, pair, {"save_unchanged": True})
                self.assertTrue(check_saves(*args)["unchanged"])
                (directory / "final.SAV").write_bytes(bytes(0x59cb))
                with self.assertRaisesRegex(ValueError, "只读路线"):
                    check_saves(*args)

    def test_retry_must_be_explicit_and_scoped(self):
        from verify_fd2_services import church_folders
        ref, out = Path("ref"), Path("out")
        case = "p4-promote-normal"
        self.assertEqual(church_folders(ref, out, case, [case + "-02"]),
                         (ref / "church" / (case + "-01"), out / (case + "-02")))
        self.assertEqual(church_folders(ref, out, case, ["p3-revive-02"])[1], out / (case + "-01"))
        for retry in (["../p3-revive-02"], [case + "-01"], [case + "-02", case + "-03"]):
            with self.assertRaises(ValueError):
                church_folders(ref, out, case, retry)

    def test_growth_requires_complete_order_and_unique_glyphs(self):
        from fd2_church_evidence import match_gain, observed_gains
        choices = {490: (9, 13), 492: (2, 4)}
        points = [dict(name=f"promotion-growth-{i}", fragment=i, value=v, kind="prepare_notice")
                  for i, v in ((490, 10), (492, 2))]
        self.assertEqual(observed_gains(choices, points), [10, 0, 2, 0, 0])
        for invalid in (points[:1], points[::-1], points + points[1:],
                        [dict(points[0], value=14), points[1]], [dict(points[0], fragment=491), points[1]]):
            with self.assertRaises(ValueError):
                observed_gains(choices, invalid)
        with patch("fd2_church_evidence.pages.notice_match", side_effect=lambda frame, item: item):
            self.assertIsNone(match_gain(None, []))
            self.assertEqual(match_gain(None, points[:1]), points[0])
            with self.assertRaisesRegex(ValueError, "不唯一"):
                match_gain(None, points)

    def test_growth_uses_observed_values_and_preserves_other_bytes(self):
        import fd2_g3_prepare_oracle as oracle
        roster = bytearray(oracle.ROSTER_SIZE)
        roster[7], roster[33] = 4, 20
        roster[10:26:2] = bytes([128]) * 8
        roster[-1] = 71
        before = dict(count=1, stage=1, roster=bytes(roster), options=bytes(4), resource=0)
        params = dict(raw=0, kind="promote")
        tables = dict(special=bytes(18), promotion=bytes(8) + bytes([1, 1]),
                      growth=bytes(36 * 11) + bytes([9, 13, 7, 9, 2, 4, 12, 16, 0, 0, 0]))
        original = bytes(oracle.FILE_SIZE)
        gains = [10, 8, 2, 15, 0]
        actual, _ = oracle.model_action(before, params, tables, gains=gains)
        maximum, _ = oracle.model_action(before, params, tables)
        unit = oracle.record(actual, 0)
        self.assertEqual([oracle.word(unit, i) for i in (55, 57, 62, 66, 70)], gains)
        self.assertEqual((unit[7], unit[33], unit[59], actual["roster"][-1]), (36, 1, 1, 71))
        saved = oracle.write_slot(original, actual, 0)
        self.assertTrue(oracle.check_save(original, saved, actual, 0)["ok"])
        self.assertFalse(oracle.check_save(original, saved, maximum, 0)["ok"])
        for bad in (gains[:-1], [14] + gains[1:], gains[:-1] + [1], gains[:-1] + [False]):
            with self.assertRaises(ValueError):
                oracle.model_action(before, params, tables, gains=bad)
        self.assertEqual(before["roster"], bytes(roster))

    def test_hidden_chord_checks_scan_release_and_focus(self):
        from verify_fd2_services import COMBINATIONS, check_focus, inputs
        root = ROOT / "build/test-artifacts/runs"
        root.mkdir(parents=True, exist_ok=True)
        process = dict(cleaned=True, forced_cleanup=False, exit_code=0, pid=1,
                       input_backend="PostMessageW HWND", command=["--no-config"], settings_identity="none")
        common = dict(pid=1, hwnd=3, backend="PostMessageW HWND", foreground_guard_ok=True,
                      noactivate_verified=True, key_down_sent=True, key_up_sent=True, sent=1, release=1)
        with tempfile.TemporaryDirectory(dir=root, prefix="shop-receipt-") as folder:
            directory = Path(folder)
            for change in ({}, dict(bios_scan_expected=94), dict(release=1)):
                chord = dict(common, kind="chord", keys=2, sent=2, release=2, modifier_vk=17,
                             function_vk=113, bios_scan_expected=95)
                chord.update(change)
                keys = [dict(key=k, pid=1, time=i, delivery=d, accepted=True, transport_ok=True)
                        for i, (k, d) in enumerate((("DOWN", common), ("ENTER", common), ("CTRL_F2", chord)))]
                report = dict(processes=[process], inputs=keys, checkpoints=[dict(pid=1)], ok=True, kind="sdl",
                              sources_unchanged=True, app_sha256="a" * 64)
                (directory / "report.json").write_text(json.dumps(report), encoding="utf8")
                for path in ("input-trace.jsonl", "input-delivery.jsonl"):
                    (directory / path).write_text("\n".join(map(json.dumps, keys)), encoding="utf8")
                if change:
                    with self.assertRaises(ValueError):
                        inputs(directory, report, title_key="DOWN", combinations=COMBINATIONS)
                else:
                    self.assertEqual(inputs(directory, report, title_key="DOWN",
                                            combinations=COMBINATIONS)["keys"][-1], "CTRL_F2")
        points = [dict(name=name, selected=value) for name, value in (
            ("hidden-chord-at-wrong-focus", 0), ("wrong-chord-at-hidden-focus", 1),
            ("town-back-to-hidden-focus", 1), ("hidden-chord-at-correct-focus", 5))]
        sequence = ["CTRL_F2", "SHIFT_F1", "CTRL_F2"]
        check_focus("hidden-ctrl-f2", points, sequence)
        points[0]["selected"] = 5
        with self.assertRaises(ValueError):
            check_focus("hidden-ctrl-f2", points, sequence)

    def test_archive_preserves_missing_or_damaged_files_as_failures(self):
        from verify_fd2_services import check_archive, sha
        root = ROOT / "build/test-artifacts/runs"
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root, prefix="shop-files-") as folder:
            directory = Path(folder)
            frame = directory / "frame.png"
            frame.write_bytes(b"one")
            (directory / "SHA256SUMS").write_text(f"{sha(frame)}  frame.png\n", encoding="utf8")
            check_archive(directory)
            frame.write_bytes(b"two")
            with self.assertRaises(ValueError):
                check_archive(directory)
            frame.unlink()
            with self.assertRaises(ValueError):
                check_archive(directory)

    def test_church_retry_validates_against_active_subset(self):
        from verify_fd2_services import CANCEL_CASES, CASES, church_folders
        ref, sdl = Path("ref"), Path("sdl")
        cancel_name = next(iter(CANCEL_CASES))
        normal_name = next(iter(CASES))
        _, chosen = church_folders(ref, sdl, cancel_name, [f"{cancel_name}-02"], CANCEL_CASES)
        self.assertEqual(chosen, sdl / f"{cancel_name}-02")
        with self.assertRaises(ValueError):
            church_folders(ref, sdl, cancel_name, [f"{normal_name}-02"], CANCEL_CASES)
