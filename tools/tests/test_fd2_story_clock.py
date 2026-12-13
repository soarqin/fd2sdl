"""对白实采时钟只认送键后第一个完整样本，保留缺帧造成的观测间隔。"""
from pathlib import Path
import sys
import unittest

try:
    import PIL
except ModuleNotFoundError:
    PIL = None

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
if PIL is not None:
    from verify_fd2_story_clock import bind, compare, response_window
    from analyze_fd2_story_motion import common_frames, milestones


@unittest.skipUnless(PIL is not None, "对白实采时钟模块依赖 Pillow")
class PageTiming(unittest.TestCase):
    def setUp(self):
        self.frames = [dict(arrival_tick_ms=t, wgc_timestamp_100ns=10000*t, index=i,
                            hwnd=7, pid=15, path=f"frame{i}", sha256=str(i))
                       for i, t in enumerate((3, 7, 18, 35, 52))]

    def test_incomplete_frame_does_not_narrow_interval(self):
        states = [True, True, False, None, True]
        r = response_window(self.frames, 0, 4, 10, lambda f: states[f["index"]])
        self.assertEqual((r["previous_ms"], r["arrival_ms"], r["partial"]), (8, 42, 1))

    def test_cannot_skip_first_complete_or_guess_partial(self):
        for result in (True, False, None):
            with self.assertRaises(ValueError):
                response_window(self.frames, 0, 4, 10, lambda f: result)

    def test_ready_and_monotonicity(self):
        for before in (2, -1, 4):
            with self.assertRaises(ValueError):
                response_window(self.frames, before, 4, 10, lambda f: f["index"] == 4)
        self.frames[3]["arrival_tick_ms"] = 9
        with self.assertRaises(ValueError):
            response_window(self.frames, 0, 4, 10, lambda f: f["index"] == 4)

    def test_frame_identity(self):
        frame = self.frames[3]
        self.assertEqual(bind(dict(series_frame=frame), self.frames), 3)
        for key in frame:
            altered = dict(frame)
            altered[key] = -1
            with self.assertRaises(ValueError):
                bind(dict(series_frame=altered), self.frames)

    def test_difference_interval_and_attribution(self):
        a = dict(measured={1: dict(name="story-01", fragment=4, previous_ms=100, arrival_ms=145)})
        b = dict(measured={1: dict(name="story-01", fragment=4, previous_ms=80, arrival_ms=125)})
        self.assertEqual(compare(a, b, [1]), [dict(page=1, delta_ms=-20, range_ms=[-65, 25])])
        b["measured"][1]["fragment"] = 5
        with self.assertRaises(ValueError):
            compare(a, b, [1])


@unittest.skipUnless(PIL is not None, "对白动作时钟模块依赖 Pillow")
class MotionTiming(unittest.TestCase):
    def test_ambiguous_first_image_and_repeated_samples(self):
        rows = [dict(ms=15, indices=[0, 12]), dict(ms=50, indices=[14, 14]),
                dict(ms=80, indices=[14, 14]), dict(ms=100, indices=[17, 17])]
        expected = [dict(frame=14, original_ms=50, sdl_ms=80, delta_ms=30),
                    dict(frame=17, original_ms=100, sdl_ms=100, delta_ms=0)]
        self.assertEqual(common_frames(rows, rows[2:]), expected)
        with self.assertRaises(ValueError):
            common_frames(rows, rows[::-1])

    def test_return_to_first_camera_and_face(self):
        rows = [(-10, (9, 54), False), (100, (9, 8), False), (120, None, False),
                (180, (9, 54), False), (200, (9, 54), True), (310, (9, 54), True)]
        result = milestones(rows)
        self.assertEqual(result["sampled_cameras"], [rows[i][:2] for i in (0, 1, 3)])
        self.assertEqual((result["final_view_ms"], result["portrait_ms"], result["after_portrait_ms"]),
                         (180, 200, 110))

    def test_same_face_and_uncertain_camera(self):
        for start in (None, (9, 9)):
            result = milestones([(-3, start, True), (45, None, False), (120, (9, 9), True)])
            self.assertIsNone(result["final_view_ms"])
            self.assertIsNone(result["portrait_ms"])
            self.assertIsNone(result["after_portrait_ms"])

    def test_missing_anchor(self):
        for start, end in ((4, 50), (-15, 0)):
            with self.assertRaises(ValueError):
                milestones([(start, None, False), (end, None, True)])


if __name__ == "__main__":
    unittest.main()
