"""核对战场图层定位的反例和开箱菜单显隐。"""

import sys
from pathlib import Path
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
try:
    from PIL import Image
except ModuleNotFoundError:
    Image = None
try:
    import numpy as np
except ModuleNotFoundError:
    np = None


@unittest.skipUnless(Image, "菜单比较需要 Pillow")
class Menu(unittest.TestCase):
    def test_transient_between_question_and_result(self):
        import fd2_chest58_evidence as chest
        frames = [dict(path=f"{i}.png", sha256=f"{i}") for i in range(6)]
        def decode(path):
            if path.stem == "4":
                raise AssertionError("non-uniform integer scaling at 4.png")
            return int(path.stem), (320, 200)

        with patch.object(chest, "sha", side_effect=lambda p: p.stem), \
                patch.object(chest, "logical_frame", side_effect=decode), \
                patch.object(chest, "visible_commands", side_effect=lambda image, *_: image in (0, 3)):
            self.assertEqual(chest.menu_series(frames, 1, [], []), ([3], [4]))
            frames[2]["sha256"] = "changed"
            with self.assertRaises(ValueError):
                chest.menu_series(frames, 1, [], [])

    def test_icons_only_above_dialogue_and_actor(self):
        from fd2_chest58_evidence import visible_commands
        commands = [Image.new("P", (24, 20), 1)]
        commands[0].putpalette([0, 0, 0, 96, 32, 24]+[0]*762)
        points = [dict(frame=0, position=xy) for xy in ((100, 80), (76, 102), (124, 102), (100, 124))]
        frame = Image.new("RGB", (320, 200))
        self.assertEqual(visible_commands(frame, commands, points), [])
        for x, y in [p["position"] for p in points]:
            frame.paste(commands[0].convert("RGB"), (x, y))
        frame.paste((0, 0, 0), (100, 94, 124, 100))
        frame.paste((0, 0, 0), (5, 112, 315, 198))
        self.assertEqual(visible_commands(frame, commands, points), [0, 1, 2])
        with self.assertRaises(ValueError):
            visible_commands(frame, commands, points[:2])


@unittest.skipUnless(Image and np is not None, "战场比较需要 Pillow 和 NumPy")
class MapEvidence(unittest.TestCase):
    def test_only_proven_side_can_hide_the_map(self):
        from analyze_fd2_field_frames import compare_layers
        xy = np.array([1, 2])
        empty = np.zeros((2, 3), np.uint8)
        sides = [((), empty, empty)]*2
        masks = np.array([[True, False], [False, True]])
        first, second = empty.copy(), empty.copy()
        first[0] = 1
        second[1] = 2
        bad, _, _ = compare_layers((first, second), sides, xy, xy, [], masks)
        self.assertFalse(bad.any())
        second[0] = 3
        bad, _, _ = compare_layers((first, second), sides, xy, xy, [], masks)
        self.assertEqual(bad.tolist(), [True, False])

    def test_slide_needs_intact_rows_and_ordered_phases(self):
        from fd2_field_overlays import slide_rows
        board = np.zeros((86, 310, 3), np.uint8)
        board[:, :, 1] = np.arange(1, 87)[:, None]
        frame = np.zeros((200, 320, 3), np.uint8)
        frame[151:155, 5:315] = board[:4]
        frame[164:193, 5:315] = board[:29]
        frame[193:, 5:315] = board[16:23]
        self.assertEqual(slide_rows(frame, board), [(151, 151, 155), (164, 164, 193), (177, 193, 200)])
        frame[165, 100] = 9
        self.assertEqual(slide_rows(frame, board), [])
        frame[165, 100] = board[1, 95]
        frame[195:, 5:315] = board[31:36]
        self.assertEqual(slide_rows(frame, board), [])

    def test_actors_share_one_cut(self):
        from fd2_field_overlays import stance_change
        x, y = np.array([0, 0, 24, 24]), np.array([4, 5, 4, 5])
        ink = np.ones((24, 24), bool)
        sprites = [(i, np.full((24, 24, 3), i, np.uint8), ink) for i in range(3)]
        actors = [((0, 0), sprites), ((24, 0), sprites)]
        base = np.zeros((4, 3), np.uint8)
        frame = np.repeat(np.array([2, 1, 2, 1])[:, None], 3, axis=1)
        self.assertEqual(stance_change(frame, base, x, y, actors)[0], (2, 1, 5, 5))
        frame[2] = 1
        self.assertIsNone(stance_change(frame, base, x, y, actors))

    def test_cursor_handoff_validates_the_whole_block(self):
        from fd2_field_overlays import entry_cursor
        cursor = Image.new("P", (24, 24), 1)
        cursor.putpalette([0, 0, 0, 252, 252, 252]+[0]*762)
        ground = np.zeros((192, 312, 3), np.uint8)
        frame = ground.copy()
        frame[24:47, 24:48] = 255
        frame[48:72, 24:48] = 255
        sprites = [(600, np.zeros((24, 24, 3), np.uint8), np.zeros((24, 24), bool))]
        actors = [((24, 42), sprites)]
        hit = entry_cursor(frame, ground, (28, 52), cursor, actors)
        self.assertEqual((hit["previous"], hit["cut"]), ((28, 28), (47, 47)))
        frame[32, 42] = 4
        self.assertIsNone(entry_cursor(frame, ground, (28, 52), cursor, actors))

    def test_only_one_adjacent_scanline_transition(self):
        from types import SimpleNamespace
        from analyze_fd2_field_frames import View
        view = View.__new__(View)
        view.field = SimpleNamespace(stage=25)
        view.gaps = {0: np.zeros((192, 312), bool)}
        data = np.zeros((192, 312), np.uint8)
        view.layers = {(0, i): (data, np.full((256, 3), i, np.uint8)) for i in range(3)}
        frame = np.zeros((192, 312, 3), np.uint8)
        self.assertEqual(view.scanline_anchors(frame, None), [])
        frame[40:] = 1
        keys = view.scanline_anchors(frame, None)
        self.assertEqual(keys, [((0, 0), (0, 1), 40)])
        x, y = np.array([50, 51]), np.array([39, 40])
        (_, base, tinted), = view.variants(keys, x, y, np.arange(256))
        np.testing.assert_array_equal(base, frame[y, x])
        np.testing.assert_array_equal(tinted, base)
        frame[80:] = 0
        self.assertEqual(view.scanline_anchors(frame, None), [])
        frame[40:] = 2
        self.assertEqual(view.scanline_anchors(frame, None), [])

    def test_skip_and_alternating_gaps_are_distinct(self):
        from run_original_comparison import decode_image
        gaps = bytearray()
        image = decode_image(bytes([6, 0, 1, 0, 0xc1, 0x41, 17]), alternating_gaps=gaps)
        self.assertEqual(image.tobytes(), bytes([0, 0, 0, 17, 0, 17]))
        self.assertEqual(gaps, bytes([0, 0, 1, 0, 1, 0]))

    def test_ambiguous_probe_requires_agreement_of_other_tiles(self):
        from analyze_fd2_field_frames import View
        view = View.__new__(View)
        view.gaps = {0: np.zeros((192, 312), bool)}
        ground = np.zeros((192, 312), np.uint8)
        ground[:, 24:] = 1
        view.layers = {(0, 0): (ground, np.repeat(np.arange(256, dtype=np.uint8)[:, None], 3, axis=1))}
        view.sequence = bytes([0, 1])
        point = dict(kind="controller_unit_selected", range_roi=[4, 4, 24, 24], range_lut=0)
        tables = np.array([[2, 3], [2, 4]], np.uint8)
        frame = np.repeat(tables[1][ground][:, :, None], 3, axis=2)
        self.assertEqual(view.range_evidence(frame, point, tables), dict(probe=[0, 1], tiles=104, index=1))
        frame[:24, 24:48] = 3
        self.assertIsNone(view.range_evidence(frame, point, tables))

    def test_one_water_phase_after_range_lut(self):
        from analyze_fd2_field_frames import View
        view = View.__new__(View)
        view.gaps = {0: np.zeros((192, 312), bool)}
        view.layers = {(0, 0): (np.zeros((192, 312), np.uint8), np.zeros((256, 3), np.uint8))}
        view.wave_colors = np.repeat(np.arange(16, dtype=np.uint8)[:, None], 3, axis=1)
        xy = np.array([0, 1])
        cases = view.variants([(0, 0)], xy, xy, np.array([224], np.uint8))
        self.assertEqual(len(cases), 16)
        self.assertTrue(all(np.array_equal(c[0], c[1]) for _, _, c in cases))

    def test_range_split_requires_original_sequence(self):
        from types import SimpleNamespace
        from analyze_fd2_field_frames import View
        view = View.__new__(View)
        view.field = SimpleNamespace(stage=5)
        view.gaps = {0: np.zeros((192, 312), bool)}
        view.layers = {(0, 0): (np.zeros((192, 312), np.uint8), np.repeat(
            np.arange(256, dtype=np.uint8)[:, None], 3, axis=1))}
        view.sequence = bytes([0, 1, 2, 1])
        tables = [np.full(256, i+1, np.uint8) for i in range(3)]
        frame = np.full((192, 312, 3), 2, np.uint8)
        frame[60:] = 3
        change = view.range_transition([(0, 0)], frame, tables, 2)
        self.assertEqual(change, (1, 2, 60, 60))
        x, y = np.array([0, 0]), np.array([59, 60])
        (_, _, tinted), = view.variants([(0, 0)], x, y, tables[2], (change, tables))
        np.testing.assert_array_equal(tinted, frame[y, x])
        frame[:60] = 1
        self.assertIsNone(view.range_transition([(0, 0)], frame, tables, 2))

    def test_cannot_mix_range_and_normal_in_one_tile(self):
        from analyze_fd2_field_frames import compare_layers
        y = np.array([3, 6])
        black = np.zeros((2, 3), np.uint8)
        red = black.copy()
        red[:, 0] = 128
        green = black.copy()
        green[:, 1] = 128
        sides = [((), black, green), ((), red, red)]
        left = np.vstack([black[0], green[1]])
        bad, _, _ = compare_layers([left, red], sides, np.array([1, 20]), y, [])
        self.assertTrue(bad.all())
        bad, _, _ = compare_layers([left, red], sides, np.array([1, 25]), y, [])
        self.assertFalse(bad.any())

    def test_actor_poses_must_explain_whole_change(self):
        from analyze_fd2_field_frames import compare_layers, lut
        self.assertEqual(lut({"kind": "movement_range", "phase": [6, 3]}), 6)
        self.assertEqual(lut({"kind": "controller_unit_selected", "range_lut": [7, 1]}), 7)
        xy = np.array([1, 4])
        layer = np.zeros((2, 3), np.uint8)
        sides = [((), layer, layer)]*2
        mask = np.ones((24, 24), bool)
        poses = [(i, np.full((24, 24, 3), i, np.uint8), mask) for i in (1, 2)]
        actors = [((0, 0), poses)]
        frames = [layer+1, layer+2]
        bad, matches, _ = compare_layers(frames, sides, xy, xy, actors)
        self.assertFalse(bad.any())
        self.assertEqual(matches["(0, 0)"], [[1, 2]])
        frames[0][1] = 2
        bad, _, _ = compare_layers(frames, sides, xy, xy, actors)
        self.assertTrue(bad.all())


if __name__ == "__main__":
    unittest.main()
