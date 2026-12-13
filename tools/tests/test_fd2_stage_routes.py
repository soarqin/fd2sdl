"""交接和实测随机流的合成反例。"""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
try:
    import PIL
except ModuleNotFoundError:
    PIL = None


@unittest.skipUnless(PIL, "原版回执解析需要 Pillow")
class Draws(unittest.TestCase):
    def test_chain(self):
        from verify_fd2_event_draws import checked_draws
        data = [("choice", 22661, 17615), ("dialog", 17615, 42782)]
        self.assertEqual(checked_draws(22661, data)["final"], 42782)
        for bad in ([], data[1:], data[::-1], data + [data[-1]], [("choice", 22661, 17614)]):
            with self.assertRaises(ValueError):
                checked_draws(22661, bad)

    def test_visual_cause_is_explicit(self):
        from verify_fd2_event_draws import align_draws
        choice = ("choice", 22661, 17615)
        blink = ("choice_blink", 17615, 42782)
        left = [choice, blink, ("heal", 42782, 47505)]
        right = [choice, ("heal", 17615, 42782)]
        result = align_draws(left, right)
        self.assertEqual(result["first_difference"], 1)
        self.assertEqual(result["original_blinks"][0]["after_event"], 1)
        self.assertEqual(result["sdl_blinks"], [])
        self.assertIsNone(align_draws(right, right)["first_difference"])
        for bad in ([blink], [choice, ("dialog_blink", 17615, 42782)],
                    [choice, ("hit", 17615, 42782)], [choice], right + [blink]):
            with self.assertRaises(ValueError):
                align_draws(bad, right)

    def test_followup_uses_actual_hp(self):
        from verify_fd2_event_draws import replay
        rows = [("hit", 22661, 17615), ("hit", 17615, 42782)]
        first = dict(va="0x2f7b6", count=2, args=[0, 1], records_hex=bytes(160).hex(), rng=22661)
        second = dict(first, rng=17615)
        def observed(image, probe, original, stage, snapshot, seed):
            if seed == 17615:
                self.assertEqual(bytes.fromhex(snapshot["records_hex"])[144], 7)
            return dict(draws=[["0x2f990", seed]], hp_after=7,
                        final=17615 if seed == 22661 else 42782)
        with patch("verify_fd2_event_draws.action", side_effect=observed):
            replay(None, None, None, 9, [first, second], rows)
            with self.assertRaisesRegex(ValueError, "carry"):
                replay(None, None, None, 9, [first, second], rows, check_calls=True)
            with self.assertRaisesRegex(ValueError, "unconsumed"):
                replay(None, None, None, 9, [first], rows)
        self.assertEqual(second["records_hex"], bytes(160).hex())


@unittest.skipUnless(PIL, "原版回执解析需要 Pillow")
class Routes(unittest.TestCase):
    def route(self):
        parts = {}
        sessions = []
        for name in ("settle", "entry", "restart"):
            info = dict(directory=name, save_sha256=name+"-save", report_sha256=name+"-report")
            if name == "entry":
                info.update(entry_pages=1, manual_sha256=[], measurement=dict(
                    stage=6, turn=1, active_count=25, complete_persistent_roster_equal=True,
                    manual_slots_and_unused_active_meta_tails_preserved=True,
                    native_metadata_heap_tail=dict(span=[1, 4], compared=False, changed_from_previous_file=3)))
            if name == "restart":
                info.update(comparison=dict(stage=6, turn=1, active_count=25, roster_count=8))
            pair = dict(source={"stage": 5}, original=info, sdl=dict(info))
            parts[name] = (pair, sessions)
            sessions = [(dict(info), info["save_sha256"]) for _ in range(2)]
        return parts

    def test_link_both_sides_to_original(self):
        from audit_fd2_stage_routes import check_handoff
        parts = self.route()
        parts["entry"][0]["sdl"]["save_sha256"] = "different-tail"
        self.assertEqual(check_handoff(5, parts)["stage"], 6)
        for side in range(2):
            for key in ("directory", "save_sha256", "report_sha256"):
                parts = self.route()
                parts["restart"][1][side][0][key] = "swapped"
                with self.assertRaises(ValueError):
                    check_handoff(5, parts)

    def test_measurement_and_restart(self):
        from audit_fd2_stage_routes import check_handoff
        parts = self.route()
        sdl = parts["entry"][0]["sdl"]
        tail = dict(sdl["measurement"]["native_metadata_heap_tail"], changed_from_previous_file=0)
        sdl["measurement"] = dict(sdl["measurement"], native_metadata_heap_tail=tail)
        check_handoff(5, parts)
        tail["span"] = [0, 4]
        with self.assertRaises(ValueError):
            check_handoff(5, parts)
        for key, value in (("turn", 2), ("stage", 5), ("active_count", 24)):
            parts = self.route()
            parts["restart"][0]["sdl"]["comparison"][key] = value
            with self.assertRaises(ValueError):
                check_handoff(5, parts)
        parts = self.route()
        parts["restart"][0]["sdl"]["save_sha256"] = "changed"
        with self.assertRaises(ValueError):
            check_handoff(5, parts)


if __name__ == "__main__":
    unittest.main()
