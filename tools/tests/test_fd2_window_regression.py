"""逐关回归的判定边界。只用合成画面与存档，不需要原版介质。"""
from copy import deepcopy
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
try:
    from PIL import Image
    import numpy
except ModuleNotFoundError:
    numpy = None


@unittest.skipUnless(numpy is not None, "逐帧核验需要 Pillow 和 NumPy")
class WindowRegressionTest(unittest.TestCase):
    def test_relative_archive_arguments_are_rooted_at_the_repository(self):
        from analyze_fd2_field_frames import fixture
        root = Path(__file__).resolve().parent
        identity = dict(case="stage-test", defeat_slot=17, fixture_sha256="hash")
        argv = ["--source", "fixtures/entry", "--reinforcement", "fixtures/before"]
        report = dict(source=identity, pre_start_save="hash", argv=argv)
        sessions = dict(original=report, sdl=report.copy())
        pair = dict(source=identity, original={})
        route = SimpleNamespace(before=b"input", identity=identity)
        with (patch("analyze_fd2_field_frames.ORIGINAL", root/"original_game"),
              patch("analyze_fd2_field_frames.StageVictory", return_value=route) as create):
            self.assertEqual(fixture(pair, sessions), b"input")
            create.assert_called_once_with(root/"fixtures/entry", "stage-test", 17, root/"fixtures/before")
            sessions["sdl"]["pre_start_save"] = "wrong"
            with self.assertRaises(ValueError):
                fixture(pair, sessions)

    def test_chest_requires_the_correct_result_and_no_reappearing_menu(self):
        from fd2_window_regression import StageComparison
        engine = SimpleNamespace(assets={"commands": {}})
        checker = SimpleNamespace(engine=engine, game=Path("game.exe"))
        pair = dict(source=dict(choice="take"))
        good = dict(fragment=422, opened=True, menu_frames=[], visible={"result": []})
        with patch("fd2_window_regression.scan", return_value=good):
            StageComparison.check_chest(checker, pair)
        for change in (dict(fragment=412), dict(opened=False), dict(menu_frames=[5]),
                       dict(visible={"result": [1]})):
            with (self.subTest(change=change), self.assertRaises(AssertionError),
                  patch("fd2_window_regression.scan", side_effect=[good, dict(good, **change)])):
                StageComparison.check_chest(checker, pair)

    def test_full_coverage_rejects_missing_extra_duplicate_and_unexplained_pixels(self):
        from fd2_window_regression import check_frames
        rows = [dict(name="entry-select-1", group="selection", pixels=7, outside=0),
                dict(name="armed", raw=9, remaining=0)]
        frames = dict(paired=3, different=[dict(name="armed", pixels=9),
                                         dict(name="entry-select-1", pixels=7)],
                      original_only=[], sdl_only=[])
        check_frames(frames, rows)
        check_frames(dict(frames, different=[]), [])
        for changes in (rows[:1], rows+[rows[0]], [rows[1], rows[1]],
                        [dict(rows[0], outside=1), rows[1]],
                        [rows[0], dict(rows[1], raw=8)],
                        [rows[0], dict(rows[1], remaining=1)],
                        [rows[0], dict(rows[1], issue="unknown")]):
            with self.subTest(changes=changes), self.assertRaises(AssertionError):
                check_frames(frames, changes)
        for change in (dict(paired=0), dict(original_only=["title"]), dict(sdl_only=["extra"])):
            with self.subTest(change=change), self.assertRaises(AssertionError):
                check_frames(dict(frames, **change), rows)

    def test_opening_requires_exact_resource_reconstruction_and_valid_save(self):
        from analyze_fd2_opening_frames import check_opening, explain
        a = Image.new("RGB", (320,200))
        b = a.copy()
        b.putpixel((4,4), (0,1,0))
        variants = [("sprite", {i: [((4,4), image.crop((4,4,5,5)))] for i,image in enumerate([a,b])})]
        rows = [dict(name="pose", **explain(a,b,variants))]
        result = dict(frame_differences=[dict(name="pose", pixels=1)], save_differences=[])
        self.assertTrue(check_opening(result, rows))
        with self.assertRaises(AssertionError):
            check_opening(result, [])
        self.assertFalse(check_opening(dict(result, save_differences=[["actor", "0x123", 0, 1]]), rows))
        b.putpixel((5,4), (0,1,0))
        result["frame_differences"][0]["pixels"] += 1
        self.assertFalse(check_opening(result, [dict(name="pose", **explain(a,b,variants))]))

    def test_save_classifications_must_cover_every_difference(self):
        from fd2_window_regression import check_save_details
        check_save_details(dict(unwritten=2, metadata_tail=3, checksum=1), 6)
        check_save_details(dict(unresolved=0), 0)
        for bad in (dict(unwritten=2, unresolved=1), dict(unwritten=2), dict(unknown=3)):
            with self.assertRaises(AssertionError):
                check_save_details(bad, 3)

    def test_recruitment_omissions_are_specific_to_the_ninth_record_and_action(self):
        from fd2_opening_evidence import TEMPLATE_UNWRITTEN
        from verify_fd2_event_gates import SLOT_BASE, STRIDE, check_recruit_save
        slot = SLOT_BASE+8*STRIDE
        info = dict(case="opcode23-early-chapter6", phase="settle", roster=9, comparison="proof")
        record = bytearray(STRIDE)
        record[7] = 13

        def check(column, value=0, **fields):
            original = bytearray(0x59cb)
            original[slot:slot+STRIDE] = record
            current = original.copy()
            original[slot+column] = 1
            current[slot+column] = value
            diff = [[hex(slot+column), 1, value]]
            evidence = dict(original=dict(directory="left"), sdl=dict(directory="right"),
                            differences={"hotel.SAV":diff})
            with (patch("verify_fd2_event_gates.sha", return_value="proof"),
                  patch("verify_fd2_event_gates.load_json", return_value=evidence),
                  patch("verify_fd2_event_gates.decode_save", side_effect=[original,current])):
                return check_recruit_save(Path("pair.json"), dict(info, **fields), (record,TEMPLATE_UNWRITTEN))

        self.assertEqual(check(40)["unwritten"], 1)
        for column in (-40,3,39,49,120):
            with self.assertRaises(AssertionError):
                check(column)
        with self.assertRaises(AssertionError):
            check(40, 2)
        with self.assertRaises(ValueError):
            check(40, case="opcode17-chapter5")

    def test_counter_reference_must_be_the_same_unmodified_original_input(self):
        from verify_fd2_reinforcements import check_counter_recording
        path = Path(__file__).resolve()
        inputs = [dict(key="UP"),dict(key="ENTER")]
        ref = dict(exe_sha256="exe", inputs=inputs, pre_start_save="save")
        report = dict(ref, kind="original", turn=5, stage=0, ok=True, same_keys=True, archive=str(path),
                      turns=[dict(turn=5,next_turn=6)], battle_trace=[{}], fixups=7959,
                      rpc=dict(tcp_owner_verified=True, closed=True, register_or_memory_writes_used=False))
        with (patch("original_reference.load_json", return_value=ref),
              patch("verify_fd2_reinforcements.sha", return_value="save")):
            check_counter_recording(report, path, path)
            for changes in (dict(kind="sdl"), dict(archive=str(path.parent)), dict(inputs=inputs[:-1]),
                            dict(ok=False), dict(pre_start_save="other"), dict(exe_sha256="other"),
                            dict(rpc=dict(report["rpc"], register_or_memory_writes_used=True))):
                with self.subTest(changes=changes), self.assertRaises(ValueError):
                    check_counter_recording(dict(report, **changes), path, path)

    def test_counter_must_match_one_complete_run(self):
        from verify_fd2_reinforcements import counter_comparison, META
        source = bytearray(0x59cb)
        source[META] = 7
        data = source.copy()
        data[META:META+3] = bytes((8,27,0))
        data[-4:] = sum(data[:-4]).to_bytes(4, "little")
        other = data.copy()
        other[0] += 1
        other[-4:] = sum(other[:-4]).to_bytes(4, "little")
        frames = dict(title=Image.new("RGB", (320,200)))
        run = dict(directory="record", result="saved_turn_8", turns=[dict(rewards=[[0,0,432,192]], hp=[14])])

        def check(ref, *, save=data, cursor=True, images=frames):
            with (patch("verify_fd2_reinforcements.decode_save", side_effect=[save,data]),
                  patch("verify_fd2_reinforcements.counter_check", return_value=dict(matched=cursor))):
                return counter_comparison(source, {}, (ref,images), (run,frames))["matched"]

        self.assertTrue(check(run))
        self.assertFalse(check(run, save=other))
        self.assertFalse(check(run, cursor=False))
        self.assertFalse(check(run, images={}))
        for k in ("hp", "rewards"):
            broken = deepcopy(run)
            broken["turns"][0][k] = []
            self.assertFalse(check(broken))
