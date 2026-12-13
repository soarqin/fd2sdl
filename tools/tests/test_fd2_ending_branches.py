"""片尾工具的合成反例，不启动游戏，也不要求原版媒体。"""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
try:
    from verify_fd2_ending_branches import EndingCheck, PREFIX, intro_gaps, intro_lengths, montage_table
except ModuleNotFoundError as error:
    if error.name not in ("PIL", "numpy"):
        raise
    EndingCheck = None


@unittest.skipUnless(EndingCheck, "片尾检查需要图像依赖")
class EndingBranchTests(unittest.TestCase):
    def test_original_parameter_arrays_use_both_images(self):
        exe, image = bytearray(0x77739), bytearray(0x52725)
        exe[-60:] = image[-60:] = bytes(range(60))
        table = montage_table(exe, image)
        self.assertEqual(table, [(i, i+20, i+40) for i in range(20)])
        for at in (-60, -21, -1):
            damaged = image.copy()
            damaged[at] ^= 1
            with self.assertRaises(ValueError):
                montage_table(exe, damaged)
        with self.assertRaises(ValueError):
            montage_table(exe, image[:-1])

    def test_intro_length_domain_excludes_empty_and_oversized_records(self):
        def entry(_, index):
            unit, kind = divmod(index, 3)
            self.assertEqual(kind, 1)
            if unit == 3:
                return b"\0\0\x0a"
            if unit == 4:
                return bytes([2, 0, 3])+bytes(13)
            return bytes([2, 1, 1])+bytes(13)
        with patch("verify_fd2_ending_branches.archive_entry", side_effect=entry):
            lengths, invalid = intro_lengths(b"")
        self.assertEqual((len(lengths), invalid, set(lengths.values())), (126, [3, 4], {1}))
        with patch("verify_fd2_ending_branches.archive_entry", return_value=b"\1\0\1"):
            with self.assertRaises(ValueError):
                intro_lengths(b"")

    def test_only_supplement_reachable_missing_intro_branches(self):
        key = PREFIX+"card_first"
        nodes = {str(i): dict(op="branch_cin_credits_part", args=[i]) for i in range(5)}
        routes = {key: ("stage", key, nodes)}
        rows = [dict(flow=key, node=k, port=p, evidence=[]) for k in nodes for p in ("yes", "no")]
        rows[0]["evidence"] = ["verified"]
        summary = dict(exits=rows)
        self.assertEqual(list(intro_gaps(summary, routes, {8: 1, 9: 3})),
                         [(9, 1, 3), (8, 1, 1), (9, 2, 3), (9, 3, 3)])
        rows.append(dict(flow=PREFIX+"other", node="1", port="yes", evidence=[]))
        with self.assertRaises((KeyError, ValueError)):
            list(intro_gaps(summary, routes, {8: 1}))

    def test_duplicate_target_does_not_hide_wrong_port_or_missing_input(self):
        flow = PREFIX+"ending"
        node = dict(id="chance", op="branch_cin_montage_rng", args=[3], on={"yes": "round", "no": "round"})
        routes = {flow: ("stage", flow, {"chance": node})}
        decisions = {(flow, "chance", port): () for port in ("yes", "no")}
        row = f"edge {flow} chance 2 round"

        def check(lines):
            oracle = EndingCheck(lines, routes, decisions, None)
            oracle.choice("ending", "montage_rng", 0, (3,), False, ("montage", 0, 3, 1))
            oracle.finish()
            return oracle

        self.assertTrue(check([row, "done"]).edges[flow, "chance", "no"])
        for lines in ([row.replace(" 2 ", " 1 "), "done"], [row+"x", "done"], ["done"],
                      [row, "done", row], [row]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                check(lines)

    def test_first_side_plays_tail_second_stops_at_last_marker(self):
        class Clock(EndingCheck):
            def __init__(self, parts):
                super().__init__([], {}, {}, lambda _: (parts, 0, 0))
                self.frames, self.ticks = [], []

            def choice(self, flow, kind, number, args, yes, witness):
                if kind == "montage_tick":
                    self.ticks.append((args, yes))

            def expect(self, value):
                self.frames.append(value)

        for half in (0, 1):
            check = Clock([(1, 0), (0, 10)])
            check.montage_round(1, half, ())
            self.assertEqual(check.frames, [] if half else ["frame 1"]*10)
            self.assertEqual(check.ticks[0], ((0, 0), False))
            self.assertEqual(len(check.ticks), 1 if half else 11)
        for parts in ([(0, 0)], [(1, 11)], [(1, 1)]*23):
            with self.assertRaises(ValueError):
                Clock(parts).montage_round(1, 0, ())
