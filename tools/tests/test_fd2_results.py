"""胜负对照的输入边界及探针回执。不依赖原版程序和 Unicorn。"""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from verify_fd2_results import Case, compared_probe, inputs, interior_roster, stage_exits


class ResultTest(unittest.TestCase):
    def test_exits_require_the_right_stage_input_and_caller(self):
        from audit_fd2_flow_trace import inventory
        _, routes, decisions = inventory()
        cases = [Case(2, frozenset()), Case(2, frozenset({0}))]
        caller = "fd2_field_game_result_query_flow"
        prefix = f"FD2FLOW\t{caller}\tstage.result.000\tleader\tresult_leader_dead\t"
        trace = f"FD2CASE\t0\t2\n{prefix}2\thostile\nFD2CASE\t1\t2\n{prefix}1\tdefeat\n"

        def check(lines):
            return stage_exits(lines.encode("ascii"), cases, routes, decisions)

        record = check(trace+prefix+"2\thostile\n")
        self.assertEqual((record["binding"], record["flow"]), ("stage.result.002", "stage.result.000"))
        self.assertEqual((record["observed"], record["total"]), (2, 4))
        self.assertEqual({r["port"]: r["input"] for r in record["exits"] if r["node"] == "leader"},
                         {"yes": cases[1].line(1), "no": cases[0].line(0)})
        for bad in (trace.replace("FD2CASE\t1", "FD2CASE\t0"), trace.split("FD2CASE\t1")[0],
                    trace.replace("FD2CASE\t0\t2", "FD2CASE\t0\t1"), trace.replace(caller, "run_stage_logic"),
                    trace.replace("stage.result.000", "stage.result.003"), trace.replace("hostile", "defeat"),
                    "FD2CASE\t0\t2\nFD2CASE\t1\t2\n"):
            with self.subTest(trace=bad), self.assertRaises(ValueError):
                check(bad)

    def test_interior_slots_are_separate_from_boundary_cases(self):
        cases = list(interior_roster())
        self.assertEqual(len(set(cases)), 90)
        self.assertTrue(set(cases).isdisjoint(inputs()))
        self.assertEqual({case.member for case in cases}, set(range(1, 31)))
        self.assertTrue(all(case.stage == 16 and 52 in case.hidden for case in cases))

    def test_cases_include_overlapping_conditions(self):
        cases = list(inputs())
        self.assertEqual(len(cases), len(set(cases)))
        self.assertEqual({c.stage for c in cases}, set(range(30)))
        for stage in range(30):
            rows = [c for c in cases if c.stage == stage]
            self.assertEqual({c.initial for c in rows}, {0, 1, 2})
            self.assertTrue(all(c.hidden <= set(range(95)) for c in rows))
            self.assertTrue(any(0 in c.hidden and not c.enemy for c in rows))
        for stage, group in [(1, set(range(5, 11))), (12, set(range(15, 27))),
                             (19, set(range(53, 61))), (19, set(range(36, 52)) | set(range(61, 83)))]:
            hidden = {c.hidden for c in cases if c.stage == stage}
            self.assertIn(group, hidden)
            for i in group:
                self.assertIn(group-{i}, hidden)
        self.assertEqual({c.events for c in cases if c.stage == 28 and {0, 1} <= c.hidden}, set(range(8)))
        self.assertEqual({c.member for c in cases if c.stage == 16 and 52 in c.hidden}, {0, 31, 32})

    def test_story_latch_and_final_outcome_are_independent(self):
        case = Case(29, frozenset({20, 1}))
        receipt = b"story 0 7 2\nfield result query: stage=29 result=2 caller=player actor=95\nresult 0 1\n"
        with patch("verify_fd2_results.subprocess.check_output", return_value=receipt):
            self.assertEqual(compared_probe(Path(__file__), [case])[0], [(1, [(7, 2)])])
        for bad in (receipt.replace(b"story 0", b"story 1"), receipt.replace(b"stage=29", b"stage=28"),
                    receipt.replace(b"caller=player", b"caller=ai"), receipt.replace(b"result=2", b"result=1"),
                    receipt.replace(b"result 0 1", b""), receipt + b"result 0 1\n"):
            with self.subTest(bad=bad), patch("verify_fd2_results.subprocess.check_output", return_value=bad):
                with self.assertRaises(AssertionError):
                    compared_probe(Path(__file__), [case])
