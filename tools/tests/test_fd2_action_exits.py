"""检查库存失败出口的排除依据和反击输入覆盖，不需要原版程序或实窗。"""
from copy import deepcopy
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))


class ActionExits(unittest.TestCase):
    def setUp(self):
        from audit_fd2_checkpoints import ROOT, load_json
        flows = load_json(ROOT/"data/static/fd2/flows/common_event.json")["flows"]
        self.flow = deepcopy(next(f for f in flows if f["id"] == "common.cell.grant"))
        self.nodes = {n["id"]: n for n in self.flow["nodes"]}

    def verify(self):
        from audit_fd2_action_exits import exclude_guard
        exclude_guard(self.flow, self.nodes, "item.grant", "full", "no", "branch_actor", [-1, 7, 0, 8])

    def test_bypass(self):
        self.verify()
        self.nodes["full"]["on"]["yes"] = "item.grant"
        with self.assertRaises(ValueError):
            self.verify()

    def test_mutation_during_wait(self):
        self.nodes["item.wait"]["op"] = "event_item_append"
        with self.assertRaises(ValueError):
            self.verify()

    def test_changed_owner(self):
        self.nodes["item.grant"]["args"][0] = 0
        with self.assertRaises(ValueError):
            self.verify()

    def test_all_capacity_masks(self):
        from audit_fd2_action_exits import inventory_ids
        for flags in range(256):
            unit = bytearray(80)
            for i in range(8):
                unit[10+2*i] = 128 if (1 << i) & flags else 64
            self.assertEqual(len(inventory_ids(unit)), 8 - bin(flags).count("1"))


class CounterGates(unittest.TestCase):
    def test_slot_inputs(self):
        from verify_fd2_counter_gates import cases
        fixtures = list(cases())
        self.assertEqual(len({record for _, _, record in fixtures}), 3520)
        slots = set()
        for group, name, data in fixtures:
            self.assertEqual(len(data), 160)
            if group == "all-items":
                item, slot, flag = map(int, name.split("/"))
                self.assertEqual(data[90+slot*2:92+slot*2], bytes((flag, item)))
                slots.add((item, slot, flag))
        self.assertEqual(slots, {(i, s, f) for i in range(215) for s in range(8) for f in (64, 128)})


if __name__ == "__main__":
    unittest.main()
