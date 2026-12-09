"""双游戏冷定义隔离、Mod 更改和 FDPS 领域约束。"""
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/static_data"))
import generate
from table_schema import project_tables, table_definition


class FDPSStaticDataTest(unittest.TestCase):
    def setUp(self):
        runs = ROOT / "build/test-artifacts"
        runs.mkdir(parents=True, exist_ok=True)
        temporary = tempfile.TemporaryDirectory(dir=runs, prefix="fdps-static-unit-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.data = self.root / "data/static/fdps"
        shutil.copytree(ROOT / "data/static/fdps", self.data)
        self.output = self.root / "out-fdps"

    def generate(self, check=False):
        generate.generate(self.root, self.output, fdps_only=True, check=check)

    @staticmethod
    def snapshot(directory):
        return {path.name: path.read_bytes() for path in directory.glob("*.inc")}

    def test_games_generate_in_isolation_and_mod_changes_only_its_consumers(self):
        self.generate()
        before = self.snapshot(self.output)
        other = self.root / "fd2-only"
        shutil.copytree(ROOT / "data/static/fd2", other / "data/static/fd2")
        fd2_output = other / "out-fd2"
        generate.generate(other, fd2_output)
        fd2_before = self.snapshot(fd2_output)
        terrain_path = self.data / "tables/attack_terrain.json"
        terrain = generate.load_json(terrain_path)
        terrain["terrain"][6]["defense_percent"] = 15
        terrain_path.write_text(json.dumps(terrain), encoding="utf-8")
        turn_path = self.data / "flows/field_turn.json"
        turn = generate.load_json(turn_path)
        event = next(flow for flow in turn["flows"] if flow["id"] == "turn.44")
        next(node for node in event["nodes"] if node["op"] == "focus")["args"][0] = 14
        turn_path.write_text(json.dumps(turn), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "stale/missing"):
            self.generate(check=True)
        self.generate()
        self.generate(check=True)
        after = self.snapshot(self.output)
        self.assertEqual({name for name in after if before[name] != after[name]},
                         {"attack_terrain.inc", "field_turn_flows.inc"})
        generate.generate(other, fd2_output, check=True)
        self.assertEqual(fd2_before, self.snapshot(fd2_output))

    def test_named_tables_round_trip_and_reject_bad_resources(self):
        for path in (self.data / "tables").glob("*.json"):
            document = generate.load_json(path)
            with self.subTest(table=path.stem):
                values = {table["name"]: table["values"] for table in project_tables(path.stem, document)}
                self.assertEqual(table_definition(path.stem, values), document)
        scene = generate.load_json(self.data / "tables/fdps_scene.json")
        scene["opening_images"]["cursor"] = "../CURSOR.CEL"
        with self.assertRaisesRegex(ValueError, "resource name"):
            project_tables("fdps_scene", scene)

    def test_rejects_ambiguous_turn_and_missing_table_contract(self):
        self.generate()
        before = self.snapshot(self.output)
        flow_path = self.data / "flows/field_turn.json"
        raw = flow_path.read_bytes()
        flow = generate.decode_json(raw)
        flow["bindings"] = {"turn.5": "turn.3"}
        flow_path.write_text(json.dumps(flow), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            self.generate()
        flow_path.write_bytes(raw)
        manifest_path = self.data / "manifest.json"
        manifest = generate.load_json(manifest_path)
        del manifest["table_contracts"]["fdps_scene.json"]
        manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "table manifest"):
            self.generate()
        self.assertEqual(before, self.snapshot(self.output))

    def test_invalid_flow_never_replaces_prior_outputs(self):
        self.generate()
        before = self.snapshot(self.output)
        cases = (
            ("field_turn", "turn.9", "release", {"args": [9, 4]}, "release range"),
            ("field_turn", "turn.23", "early", {"on": {"next": "turn"}}, "cycle"),
            ("campaign", "prepare.0", "learn", {"op": "has_item", "args": [0, 0],
                                                 "on": {"yes": "sync", "no": "end"}}, "unsupported prepare"),
            ("campaign", "bad_ending.26", "bad", {"args": [2]}, "boolean"),
        )
        for domain, identity, label, changes, message in cases:
            path = self.data / "flows" / (domain + ".json")
            raw = path.read_bytes()
            document = generate.decode_json(raw)
            flow = next(flow for flow in document["flows"] if flow["id"] == identity)
            next(node for node in flow["nodes"] if node["id"] == label).update(changes)
            with self.subTest(flow=identity):
                path.write_text(json.dumps(document), encoding="utf-8")
                with self.assertRaisesRegex(ValueError, message):
                    self.generate()
                self.assertEqual(before, self.snapshot(self.output))
            path.write_bytes(raw)

    def test_package_import_and_extra_fdps_table_guards(self):
        tools_dir = str(ROOT / "tools")
        sys.path.insert(0, tools_dir)
        try:
            from static_data.table_schema import load_table_document
            doc = load_table_document(self.data / "tables/attack_terrain.json")
            self.assertEqual(doc["tables"][0]["name"], "k_fdps_terrain_modifiers")
        finally:
            sys.path.remove(tools_dir)

        media = generate.load_json(self.data / "tables/fdps_media.json")
        media["cutscenes"][0]["name"] = "BAD"
        with self.assertRaisesRegex(ValueError, "FD1, FD2, END"):
            project_tables("fdps_media", media, game="fdps")

        turn_events = generate.load_json(self.data / "tables/fdps_turn_events.json")
        turn_events["sequences"][0]["event"] = 255
        with self.assertRaisesRegex(ValueError, "turn event sequence"):
            project_tables("fdps_turn_events", turn_events, game="fdps")
