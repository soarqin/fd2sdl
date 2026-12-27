"""不需要游戏、图形窗口或 IDA 的取指统计测试。"""

import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from guest_coverage import report, recover, templates
from fd2_save_checks import crypt, FILE_SIZE, META, UNITS, SLOT_BASE, SLOT_STRIDE, ROSTER_SIZE
from original_cases import fd2_cases, fdps_cases, media_cases


class GuestTest(unittest.TestCase):
    def test_recipe_identity_tracks_only_the_selected_route(self):
        routes = {"a": {"keys": "e", "stage": 1}, "b": {"keys": "z", "stage": 2}}
        first, archived = recover.recipe_sources("fd2", "a", routes["a"])
        routes["b"]["keys"] = "e*2"
        self.assertEqual(recover.recipe_sources("fd2", "a", dict(stage=1, keys="e"))[0], first)
        routes["a"]["require"] = ["0x231bc"]
        updated, old = recover.recipe_sources("fd2", "a", routes["a"])
        self.assertNotEqual(first, updated)
        self.assertNotEqual(old, updated)
        self.assertEqual(archived, old)
        self.assertNotIn(archived, recover.recipe_sources("fdps", "a", routes["a"]))

    def test_fdps_media_checks_fixed_assets_without_a_player_save(self):
        install = Path("installation")
        manifest = templates.ROOT / "docs/fdps/reference-identity.json"
        assets = json.loads(manifest.read_bytes())["installation"]
        checked = set()

        def checksum(path):
            self.assertEqual(path.parent, install)
            self.assertNotEqual(path.name, "FDE.SAV")
            checked.add(path.name)
            return assets[path.name]["sha256"]

        with patch.object(templates, "digest", checksum):
            templates.validate(install, "fdps")
        self.assertEqual(checked, assets.keys() - {"FDE.SAV"})
        with patch.object(templates, "digest", return_value="corrupt"):
            with self.assertRaisesRegex(ValueError, "wrong reference"):
                templates.validate(install, "fdps")

    def test_media_inventory_has_no_archived_paths(self):
        root = Path("standalone")
        assets, runs = root / "old", root / "old-runs"
        for game, cases, total in [
            ("fd2", fd2_cases(root, root / "image", assets / "fd2", runs, root), 33),
            ("fdps", fdps_cases(root, assets / "fdps", root, root, runs), 4),
        ]:
            selected = dict(media_cases(game, cases, root, root, assets, runs))
            self.assertEqual(len(selected), total)
            for command in selected.values():
                self.assertFalse(any("standalone/old" in str(arg).replace("\\", "/") for arg in command))

    def test_media_scenarios_are_executable_inputs(self):
        for game, total, quick in (("fd2", 233, 33), ("fdps", 191, 10)):
            spec = json.loads(recover.recipe_path(game).read_bytes())
            routes = spec["routes"]
            self.assertEqual(len(routes), total)
            selected = recover.comparison_routes(game, routes)
            self.assertTrue(selected <= routes.keys())
            self.assertEqual(len(selected), quick)
            self.assertEqual(
                {routes[name]["stage"] for name in selected if "menu" not in routes[name]},
                set(range(30)) if game == "fd2" else {5, 7, 9, 12, 14, 25, 26, 29},
            )
            for name, plan in routes.items():
                self.assertTrue(recover.route(plan["keys"]), name)
                self.assertIn(plan["party"], spec["parties"])
                self.assertIn(plan["formation"], spec["formations"])
                self.assertFalse(
                    {"passed", "sha256", "trace", "fixture", "file", "source", "path"} & plan.keys()
                )
                if game == "fdps" and "menu" not in plan:
                    self.assertEqual(plan["disc"], 1 + (plan["stage"] >= 18))

    def test_rebuilds_active_and_manual_without_touching_source(self):
        template = bytes(80)
        player = recover.unit(template, dict(side=2, hp=765, items={"0": "+5", "1": None}, spells=1 << 39))
        resources = (
            [bytes(131), bytes(131)],
            {"p": player, "e": template},
            {"party": ["p"]},
            {"army": ["p", "e"]},
        )
        plan = dict(
            stage=1,
            party="party",
            formation="army",
            turn=3,
            camera=[1, 2],
            cursor=[3, 5],
            focus=[2, 3],
            gold=75000,
            options=[0, 1, 1, 0],
            slot=2,
            claimed=True,
        )
        raw = recover.save_bytes(resources, plan)
        self.assertEqual(len(raw), FILE_SIZE)
        data = crypt(raw)
        self.assertEqual(sum(data[:-4]), int.from_bytes(data[-4:], "little"))
        self.assertEqual(data[META : META + 10], bytes([3, 2, 1, 1, 2, 3, 5, 2, 3, 1]))
        self.assertEqual(data[UNITS : UNITS + 80], player)
        self.assertEqual(data[UNITS + 10 : UNITS + 14], bytes([64, 5, 128, 255]))
        self.assertEqual(data[UNITS + 30], 128)
        self.assertEqual(data[SLOT_BASE + ROSTER_SIZE], 255)
        self.assertEqual(data[SLOT_BASE + 2 * SLOT_STRIDE + 0x9EC], 1)
        self.assertEqual(template, bytes(80))
        for bad in (dict(slot=3), dict(stage=30), dict(flags={"32": 2}), dict(templates=[(0, 0, 1)])):
            with self.assertRaises(ValueError):
                recover.save_bytes(resources, dict(plan, **bad))

    def test_invalid_recipe_does_not_fall_back_to_log(self):
        self.assertEqual(recover.route("e*2 500 left/80/400"), ["e", "e", 500, ["left", 80, 400]])
        for bad in ("other", "e*0", "e*1001", "0", "down/10/0", "s/500000/5"):
            with self.subTest(token=bad), self.assertRaises(ValueError):
                recover.route(bad)
        with self.assertRaises(ValueError):
            recover.expand(["u1"], {"-1": "u2"})
        with self.assertRaises(ValueError):
            recover.unit(bytes(80), {"items": {"8": 13}})

    def test_compact_preserves_all_pcs_without_duplicates(self):
        masks = dict(x=0b011, repeat=0b011, y=0b110, z=0b001)
        chosen = report.compact(masks)
        self.assertEqual(len(chosen), 2)
        self.assertEqual(masks[chosen[0]] | masks[chosen[1]], 7)
        self.assertEqual(report.bits([0x10000, 0x10001, 0x10001, 0x10009], 10), 0x203)

    def test_unknown_paths_stay_in_denominator(self):
        ranges = report.partition({10: 3, 13: 4, 17: 1, 18: 4}, {10, 18}, 17)
        self.assertEqual(ranges["before_runtime"]["total"], 2)
        self.assertEqual(ranges["before_runtime"]["bytes_total"], 7)
        self.assertEqual(ranges["from_runtime"]["percent"], 50)
        self.assertEqual(ranges["from_runtime"]["byte_percent"], 80)
        with self.assertRaises(ValueError):
            report.partition({10: 3}, {10}, 9)

    def test_wait_needs_the_following_instruction(self):
        # IDA 合并 WAIT；两个地址在动态记录里仍分列。
        scan = report.Audit.__new__(report.Audit)
        scan.image = bytes(report.BASE) + bytes.fromhex("9b db e3 90")
        scan.lengths = {0x10000: 1, 0x10001: 2, 0x10003: 1}
        scan.name = "test"
        scan.size = 4
        static = {0x10000: 3, 0x10003: 1}
        with patch.dict(report.TABLES, test={}), patch.dict(report.LIBRARY_START, test=0x10003):
            row = scan.summary({0x10000, 0x10001}, static)
            self.assertEqual(row["object_percent"], 75)
            self.assertEqual((row["ida"]["split_wait"], row["ida"]["hit"]), (1, 1))
            with self.assertRaisesRegex(ValueError, "length conflict"):
                scan.summary({0x10000}, static)
            scan.image = bytes(report.BASE + 4)
            with self.assertRaisesRegex(ValueError, "length conflict"):
                scan.summary({0x10000, 0x10001}, static)

    def test_guest_and_local_probe_do_not_double_count_overlaps(self):
        scan = report.Audit.__new__(report.Audit)
        scan.lengths = {0x10000: 3, 0x10002: 2}
        scan.name = "test"
        scan.size = 10
        with patch.dict(report.TABLES, test={}):
            row = scan.summary(set(scan.lengths), {})
            self.assertEqual(row["instructions"], 2)
            self.assertEqual(row["code_bytes"], 4)
            self.assertEqual(row["missing_bytes_to_80"], 4)

    def test_idle_is_not_a_delivered_key(self):
        from replay import check_log

        steps = ["field/1/1/2/0=IDLE", "field/1/1/2/0=END"]
        log = "frame 0 field/1/1/2/0\nidle 0\nframe 1 field/1/1/2/0\ndelivered 1 END\n"
        log += "offscreen video=0 window=0\n"
        check_log(log, steps, [])
        with self.assertRaises(ValueError):
            check_log(log.replace("idle 0", "delivered 0 IDLE"), steps, [])


if __name__ == "__main__":
    unittest.main()
