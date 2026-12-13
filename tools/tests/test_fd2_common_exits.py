"""公共事件对照只接受同一组有序输入、实测端口和完整改写记录。"""
from copy import deepcopy
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
from audit_fd2_common_exits import CASES, exchange_edges, result_edges
from audit_fd2_flow_trace import inventory


class CommonEventExits(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.definitions, cls.routes, cls.decisions = inventory()

    def setUp(self):
        self.cases, self.logs = [], []
        for name in CASES:
            changed = []
            if name in {"six", "full_leader", "different_actors"}:
                first = 1 if name == "full_leader" else 0
                for actor in range(first, first+6):
                    item = 209 if name == "different_actors" else 209+actor-first
                    if actor > first:
                        changed.append([actor, 10, 0, 128])
                    changed.append([actor, 11, item, 100 if actor == first else 95])
            self.cases.append(dict(branch=name, changes=changed, checked_bytes=1200,
                                   original_fragment=7 if changed else 6))
            self.logs.append("FD2FLOW\tcommon_event_advance\tcommon.item.collection\tcount\t"
                             "branch_item_occurrences\t"+("1\tconsume" if changed else "2\tdone"))

    def test_receipts(self):
        edges = exchange_edges(self.cases, self.logs, self.routes)
        self.assertEqual({k[2]: [row["line"] for row in v] for k, v in edges.items()},
                         {"yes": [3, 6, 8], "no": [1, 2, 4, 5, 7]})

    def test_missing_or_reordered(self):
        swapped = self.logs[:]
        swapped[1], swapped[2] = swapped[2], swapped[1]
        for rows in (self.logs[:-1], self.logs+self.logs[:1], swapped):
            with self.assertRaises(ValueError):
                exchange_edges(self.cases, rows, self.routes)

    def test_wrong_actor_or_unread_bag(self):
        for patch in ({"changes": self.cases[2]["changes"]}, {"checked_bytes": 1199},
                      {"original_fragment": 6}, {"branch": "outside"}):
            cases = deepcopy(self.cases)
            cases[-1].update(patch)
            with self.assertRaises(ValueError):
                exchange_edges(cases, self.logs, self.routes)

    def test_changing_other_byte(self):
        self.cases[0]["changes"].append([16, 25, 95, 0])
        with self.assertRaises(ValueError):
            exchange_edges(self.cases, self.logs, self.routes)

    def test_result_links(self):
        report = dict(differences=[], branches=dict(definitions=self.definitions, stages=[]))
        for stage in range(30):
            binding = f"stage.{stage:03}.result"
            if binding not in self.routes:
                binding = f"stage.result.{stage:03}"
            domain, flow, _ = self.routes[binding]
            exits = [dict(node=node, port=port, operation=op, target=target, input=f"0 {stage} 7")
                     for (key, node, port), (_, op, target) in self.decisions.items() if key == flow]
            report["branches"]["stages"].append(dict(stage=stage, binding=binding, flow=flow,
                caller="common_event_advance" if domain == "common_event" else "fd2_field_game_result_query_flow",
                trace_sha256="0"*64, exits=exits, total=len(exits), observed=len(exits)))
        self.assertEqual(len(result_edges(report, self.definitions, self.routes, self.decisions)), 62)
        for change in ("stage", "input", "truncated", "duplicate", "missing", "target"):
            altered = deepcopy(report)
            row = altered["branches"]["stages"][12]
            if change == "stage":
                row["binding"] = "stage.013.result"
            elif change == "input":
                row["exits"][0]["input"] = "0 13 7"
            elif change == "truncated":
                row["exits"][0]["input"] = "0"
            elif change == "duplicate":
                row["exits"][1] = row["exits"][0]
            elif change == "missing":
                row["exits"].pop()
            else:
                row["exits"][0]["target"] = "other"
            with self.assertRaises(ValueError):
                result_edges(altered, self.definitions, self.routes, self.decisions)


if __name__ == "__main__":
    unittest.main()
