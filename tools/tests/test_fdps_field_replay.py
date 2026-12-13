"""只用原版随机数递推即可检查多目标道具重放，无需安装游戏。"""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from fdps.verify_field_damage_session import item_replay_seed


class FieldItemReplayTest(unittest.TestCase):
    def setUp(self):
        self.state = dict(random_at_aim=0, random_at_result=2802067423, power=1000,
                          targets=[3, 1], amounts=[968, 988])

    def test_skip_clock_roll_before_first_target(self):
        self.assertEqual(item_replay_seed(self.state), 12345)

    def test_reject_missing_or_reordered_results(self):
        for amounts in ([], [968], [968, 988, 900], [988, 968]):
            with self.subTest(amounts=amounts), self.assertRaises(ValueError):
                item_replay_seed(dict(self.state, amounts=amounts))
        with self.assertRaises(ValueError):
            item_replay_seed(dict(self.state, targets=[], amounts=[]))
