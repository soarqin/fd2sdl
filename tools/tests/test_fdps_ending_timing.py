import sys
from pathlib import Path
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests/platform/windows"))
from fdps_ending_page24_timing import Draw, held_frames, plan_page24


class EndingInputTimingTests(unittest.TestCase):
    def test_page22_last_actor_crosses_tick_in_first_pose(self):
        # WIN29 第 22 页第 81 次重绘在 30,729 µs 跨拍，最后一个单位在 30,753 µs 读时钟。
        prior = Draw(copy=60_164_834_819, gait=2, clock=1497)
        actual = Draw(copy=60_221_907_311, gait=4, clock=1499)
        self.assertEqual(next(held_frames(234_674_664, prior, first=1, stop=2)), actual)

    def test_later_key_can_reach_same_original_page24_frame(self):
        # WIN29 第 19 页移植版实窗的第三次地图复制。目标为原版第 24 页的跨拍整帧。
        draw = Draw(copy=49_704_604_640, gait=3, clock=1235)
        origin = 247_246_767
        for ready, key in ((400_000_000, 50_161_184_576), (1_000_000_000, 50_846_054_480)):
            with self.subTest(ready=ready):
                self.assertEqual(plan_page24(origin, 19, draw, 3, lambda: draw.copy + ready),
                                 (55_378_594_471, key))
        self.assertIsNone(plan_page24(origin, 19, draw, 3, lambda: draw.copy + 1_300_000_000))
