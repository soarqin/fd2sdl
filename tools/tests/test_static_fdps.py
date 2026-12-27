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

    def test_victory_routes_require_an_ordinary_branch_and_valid_destination(self):
        opening = generate.load_json(self.data / "tables/fdps_opening.json")
        normal = next(row for row in opening["victory_scripts"] if row["stage"] == 17 and row["alternate"] == 0)
        for values, message in (({"alternate": 1}, "duplicate victory"), ({"stage": 0, "alternate": 1}, "missing ordinary"),
                                ({"next_stage": 30}, "victory destination")):
            with self.subTest(values=values):
                saved = normal.copy()
                normal.update(values)
                with self.assertRaisesRegex(ValueError, message):
                    project_tables("fdps_opening", opening)
                normal.update(saved)

    def test_scene_actor_stats_are_scoped_to_a_story_map_template(self):
        opening = generate.load_json(self.data / "tables/fdps_opening.json")
        actor = opening["scene_actor_stats"][0]
        for key, value, message in (("map", 5, "story map"), ("character", 150, "story character"),
                                    ("level", 0, "story character level")):
            saved = actor[key]
            with self.subTest(key=key):
                actor[key] = value
                with self.assertRaisesRegex(ValueError, message):
                    project_tables("fdps_opening", opening)
            actor[key] = saved
        opening["scene_actor_stats"].append(actor.copy())
        contracts = generate.load_json(self.data / "manifest.json")["table_contracts"]["fdps_opening.json"]
        contracts["scene_actor_stats"]["dimensions"] = [len(opening["scene_actor_stats"])]
        with self.assertRaisesRegex(ValueError, "duplicate story map template"):
            project_tables("fdps_opening", opening, contracts)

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
            ("field_command", "system.1", "accepted", {"op": "resume"}, "handoff"),
            ("village_service", "inspect.0", "inventory", {"args": [0]}, "invalid node arguments"),
            ("field_turn", "turn.9", "release", {"args": [9, 4]}, "release range"),
            ("field_turn", "turn.23", "early", {"on": {"next": "turn"}}, "cycle"),
            ("campaign", "prepare.0", "learn", {"op": "enemies_remain", "args": [],
                                                 "on": {"yes": "sync", "no": "end"}}, "unsupported prepare"),
            ("campaign", "bad_ending.26", "bad", {"args": [2]}, "boolean"),
            ("campaign", "fallen.5.8", "focus", {"args": [96, 12]}, "invalid node arguments"),
            ("campaign", "fallen.25.42", "last", {"args": [80, 80]}, "empty or reversed"),
            ("campaign", "before_outcome.19", "third", {"args": [79]}, "exceeds the field actor table"),
            ("campaign", "chapter.16", "save", {"op": "from_manual_slot",
                                                "on": {"yes": "chapter", "no": "chapter"}}, "load source"),
            ("deployment", "stage.23", "map", {"op": "recruit", "args": [6]}, "deploy its map once"),
            ("deployment", "rooms.11", "group2", {"op": "recruit", "args": [2]}, "unsupported rooms"),
            ("field_item", "item.33", "accepted", {"op": "consume", "args": [], "on": {"next": "growth"}},
             "conditional item"),
            ("field_item", "item.35", "speaker", {"op": "has_item", "args": [163]}, "select a portrait first"),
            ("field_item", "quake.10", "restore", {"op": "earthquake_sound", "args": []}, "expected restore_camera"),
            ("field_item", "spell_intro.11", "film", {"op": "fade_in_map", "args": [5,10]}, "expected quake_film"),
            ("field_item", "spell_intro.33", "overlay", {"op": "fade_in_map", "args": [5,10]}, "expected map_overlay_saf"),
            ("field_item", "damage.1", "type", {"on": {"yes": "fallen", "no": "consume"}}, "damage item order"),
            ("field_item", "damage.4", "restore", {"op": "damage_targets"}, "damage item order"),
            ("field_item", "damage.30", "fallen", {"op": "consume"}, "damage item order"),
            ("field_turn", "revival.11", "caster", {"args": [62, 60]}, "revival actor scan"),
            ("field_turn", "revival.11", "effect", {"op": "restore_unit"}, "revival presentation or commit order"),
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

        for member, value, message in (("dy", -6, "portrait path"), ("ticks", 39, "85 draws"),
                                       ("pose", 11, "portrait motion")):
            scene = generate.load_json(self.data / "tables/fdps_scene.json")
            scene["inspect_motion"][-1][member] = value
            with self.subTest(member=member), self.assertRaisesRegex(ValueError, message):
                project_tables("fdps_scene", scene, game="fdps")

        turn_events = generate.load_json(self.data / "tables/fdps_turn_events.json")
        turn_events["sequences"][0]["event"] = 255
        with self.assertRaisesRegex(ValueError, "turn event sequence"):
            project_tables("fdps_turn_events", turn_events, game="fdps")

        battle = generate.load_json(self.data / "tables/fdps_battle.json")
        for group in ("map_spells", "damage_spells"):
            battle["backdrop_spells"][0] = battle[group][0]
            with self.subTest(group=group), self.assertRaisesRegex(ValueError, "conflicting spell presentation"):
                project_tables("fdps_battle", battle, game="fdps")
