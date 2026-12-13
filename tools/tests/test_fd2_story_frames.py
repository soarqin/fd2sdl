"""对白复核只允许补失败页。扫描行水色诊断不能吞掉额外差异。"""
from collections import defaultdict
from copy import deepcopy
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
try:
    from PIL import Image
except ModuleNotFoundError:
    Image = None


@unittest.skipUnless(Image, "图像复核需要 Pillow")
class StoryEvidence(unittest.TestCase):
    def test_split_can_be_visible_only_beside_the_dialogue(self):
        from analyze_fd2_story_frames import rebuild
        page = dict(border_position=(2, 112), arrow_position=None, portrait_position=None)
        still = Image.new("RGB", (320, 200))
        original = still.copy()
        original.putpixel((4, 124), (0, 0, 16))
        key = ((16, 18), 0, 3)
        split = ((16, 18), 0, (3, 4, 87, 124))
        sprites = Mock()
        sprites.match.return_value = {}

        def compare(right, alternative):
            scene = Mock(water=True)
            scene.fit.side_effect = [{key: ({}, still)}, {key: ({}, still)}, alternative]
            result = rebuild(scene, sprites, page, original, right)
            scene.fit.assert_called_with(sprites, original, 112, split=True)
            return result

        candidate = {split: ({}, original)}
        fixed = compare(still, candidate)
        self.assertEqual((fixed["original"], fixed["raw"], fixed["remaining"]), ([split], 1, 0))
        self.assertEqual(compare(still, {})["remaining"], 1)
        self.assertEqual(compare(still, {split: ({(5, 6): [7]}, original)})["remaining"], 1)
        bad = still.copy()
        bad.putpixel((132, 150), (0, 0, 16))
        self.assertEqual(compare(bad, candidate)["bbox"], (132, 150, 133, 151))

    def test_credit_rows_require_shared_biography_and_exact_difference(self):
        from analyze_fd2_story_frames import credit_rows
        first, last = "credits-first", "credits-last"
        points = [dict(name=first+"-wgc-retry-1"), dict(name=first), dict(name=last)]
        sessions = {side: dict(checkpoints=points) for side in ("original", "sdl")}
        pair = {side: dict(directory=side) for side in sessions}
        pair["frames"] = dict(different=[dict(name=first, pixels=1, bbox=[5, 4, 6, 5])])
        still = Image.new("RGB", (320, 200))
        animated = still.copy()
        animated.putpixel((5, 4), (1, 1, 1))
        source = {first: dict(raw=26, unit=26, text=26, matches=[(0, 2, 38)]),
                  last: dict(raw=1, unit=52, text=9, matches=[(0, 0, 21), (0, 0, 45)])}
        target = deepcopy(source)
        target[first]["matches"] = [(0, 1, 38), (0, 3, 38)]
        target[last]["matches"] = [(0, 0, 21)]

        def analyze():
            oracle = Mock()
            oracle.check_cards.side_effect = [deepcopy(source), deepcopy(target)]
            with patch("analyze_fd2_story_frames.checked_frame", side_effect=[still, still, animated, still]):
                return credit_rows(pair, sessions, oracle)

        rows = analyze()
        self.assertEqual([(r["raw"], r["remaining"], r["fragments"]) for r in rows], [(1, 0, [38]), (0, 0, [21])])
        self.assertEqual(len(rows[0]["sdl"]["matches"]), 2)
        pair["sdl"]["cards"] = {}
        with self.assertRaisesRegex(ValueError, "evidence changed"):
            analyze()
        del pair["sdl"]["cards"]
        target[first]["matches"] = [(0, 1, 37)]
        with self.assertRaisesRegex(ValueError, "biography"):
            analyze()
        target[first] = dict(source[first], unit=31)
        with self.assertRaisesRegex(ValueError, "subject"):
            analyze()
        target[first] = source[first]
        pair["frames"]["different"][0]["bbox"][0] += 1
        with self.assertRaisesRegex(ValueError, "difference changed"):
            analyze()
        sessions["original"]["checkpoints"] = points[::-1]
        with self.assertRaisesRegex(ValueError, "out-of-order"):
            analyze()

    def test_split_requires_two_ordered_exact_parts(self):
        from analyze_fd2_story_frames import lower_split_layers
        left = Image.new("RGB", (320, 200), "black")
        right = Image.new("RGB", left.size, "white")
        planes = [right]*256
        planes[57] = left
        frame = right.copy()
        frame.paste(left.crop((0, 0, 320, 50)))
        result, = lower_split_layers(frame, planes, [58])
        self.assertEqual(result[0], (57, 58, 50, 50))
        self.assertEqual(result[1].tobytes(), frame.tobytes())
        for pos in ((4, 40), (315, 88), (120, 120)):
            changed = frame.copy()
            changed.putpixel(pos, (1, 2, 3))
            self.assertEqual(list(lower_split_layers(changed, planes, [58])), [])
        for changed in (right, left):
            self.assertEqual(list(lower_split_layers(changed, planes, [58])), [])
        frame.putpixel((4, 92), (0, 0, 0))
        frame.putpixel((315, 92), (0, 0, 0))
        self.assertEqual(list(lower_split_layers(frame, planes, [58])), [])

    def test_chain_keeps_confirmed_pages_and_exact_identity(self):
        from summarize_fd2_story_frames import apply_report
        first = dict(name="story-00", raw=76, stage=3, fragment=1, remaining=0,
                     bbox=None, overlays={"arrow": [[0], [1]]})
        second = dict(first, name="story-01", raw=20, remaining=3, bbox=[1, 1, 2, 4])
        case = dict(pair="A", case="route", pages=2, different=2, reconstructed=1, raw=96,
                    remaining=3, rows=[first, second])
        report = dict(game="G", fixups=7959, cases=[case])
        index = {"A": dict(case="route", game="G", pages=2, entry=False,
                           raw={r["name"]: (r["raw"], 3, 1) for r in (first, second)})}
        history, seen = defaultdict(list), {}
        apply_report(report, "one", index, history, seen)
        fixed = dict(second, remaining=0, bbox=None, camera=[0, 0])
        new = dict(case, rows=[fixed], raw=20, remaining=0, different=1, previously_reconstructed=1)
        retry = dict(report, cases=[new], prior=["one"])
        for bad in (report, dict(retry, game="other"), dict(retry, prior=[]),
                    dict(retry, cases=[dict(new, rows=[first])]),
                    dict(retry, cases=[dict(new, rows=[dict(fixed, fragment=4)])]),
                    dict(retry, cases=[dict(new, rows=[dict(fixed, raw=19)], raw=19)])):
            with self.assertRaises(ValueError):
                apply_report(bad, "two", index, deepcopy(history), deepcopy(seen))
        apply_report(retry, "two", index, history, seen)
        self.assertEqual(history["A"], ["one", "two"])
        self.assertEqual(list(seen.values()), [first, fixed])


if __name__ == "__main__":
    unittest.main()
