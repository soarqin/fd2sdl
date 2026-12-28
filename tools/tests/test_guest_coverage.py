"""不需要游戏、图形窗口或 IDA 的取指统计测试。"""

import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from guest_coverage import compare, first_manual, gains, instrument, miles, report, recover, templates
from fd2_save_checks import crypt, FILE_SIZE, META, UNITS, SLOT_BASE, SLOT_STRIDE, ROSTER_SIZE
from original_cases import fd2_cases, fdps_cases, media_cases


class GuestTest(unittest.TestCase):
    def test_requested_comparisons_cannot_be_silently_dropped(self):
        audit = {"fd2": {"cases": {"fd2-idle": {}}}, "fdps": {"cases": {"fdps-state": {}}}}
        self.assertEqual(compare.selected_cases(audit, audit, ["fd2-idle"], None), {"fd2": ["fd2-idle"]})
        for key in ("other", "fdps-state", "fd2-missing"):
            with self.assertRaisesRegex(ValueError, key):
                compare.selected_cases(audit, ["fd2"], ["fd2-idle", key], None)

    def test_reuse_requires_complete_files_and_matching_frames(self):
        with tempfile.TemporaryDirectory() as temp:
            folder = Path(temp).resolve()
            files, frames = {}, []
            for i, name in enumerate(("title", "ready", "step0000", "end")):
                filename = name + ".png"
                frames.append(dict(name=name, file=filename, sha256=report.checksum(filename.encode()),
                                   vga=i, unique=i))
            for name in ("fixture.sav", "pc.z", "guest.log", *(f["file"] for f in frames)):
                (folder / name).write_bytes(name.encode())
                files[name] = report.digest(folder / name)
            record = dict(complete=True, stopped=0, pid=1, frames=frames, files=files,
                          scenario=dict(menu="continue", config="", fixture_sha256=files["fixture.sav"]),
                          trace=dict(sha256=files["pc.z"]))
            report.verify_capture_files(folder, record)
            for missing in ("pc.z", "guest.log", "step0000.png"):
                with self.assertRaises(ValueError):
                    remaining = {k: v for k, v in files.items() if k != missing}
                    report.verify_capture_files(folder, dict(record, files=remaining))
            with self.assertRaises(ValueError):
                report.verify_capture_files(folder, dict(record, exit_code=1))
            frames[2].update(file="ready.png", sha256=files["ready.png"])
            with self.assertRaisesRegex(ValueError, "mismatched frame"):
                report.verify_capture_files(folder, record)

    def test_alternating_run_counts_only_when_it_finishes_a_row(self):
        data = bytes.fromhex("40 09 81 02 03 c1 40 04 03 07")
        self.assertEqual(gains.alternating_runs(data, 4, 3), (2, 1))
        for bad in (data[:-1], data + b"\0", b"\x42\x09", b"\x83\0"):
            with self.assertRaises(ValueError):
                gains.alternating_runs(bad, 4, 3)

    def test_speaker_ids_distinguishes_offstage_id_from_actor_slot(self):
        text = bytes.fromhex("0400 0a00 efff feff ffff eeff efff efff 9200 ffff")
        self.assertEqual(gains.speaker_ids(text), (2, [-2, 146]))
        for damaged in (text[:-2], text[:-1], text[:2] + b"\x03\0" + text[4:], bytes.fromhex("0200 efff")):
            with self.assertRaises(ValueError):
                gains.speaker_ids(damaged)

    def test_miles_driver_replacement_and_log(self):
        src = b"DRIVER  SB16.DIG\r\nIO_ADDR  220\r\n"
        self.assertEqual(miles.configure(src, "auto"), src.replace(b"220", b"-1"))
        self.assertEqual(miles.configure(src, "ULTRA.DIG"), src.replace(b"SB16", b"ULTRA"))
        self.assertEqual(miles.configure(src, "unknown"), b"DEVICE None\r\nDRIVER None\r\n")
        self.assertIsNone(miles.configure(src, "absent"))
        for data, profile in ((b"", "auto"), (src * 2, "ULTRA.DIG"), (src, "../ULTRA.DIG")):
            with self.assertRaises(ValueError):
                miles.configure(data, profile)
        for args in (("gus", False, False), ("gus", True, True), ("gus-midi", True, False)):
            with self.assertRaises(ValueError):
                miles.settings("fdps", None, *args)
        debug = (b"AIL_install_MDI_driver_file(ULTRA.MDI,\nAIL_install_DIG_driver_file(ULTRA.DIG,\n" +
                 b"AIL_allocate_sample_handle(\n" * 8)
        self.assertEqual(miles.verify_log("fdps", "gus", debug, [False, True]),
                         dict(mdi_installed=False, dig_installed=True))
        for log, flags in ((debug, [True, True]), (debug.replace(b"ULTRA.DIG", b"SB16.DIG"), [False, True]),
                           (debug + b"AIL_allocate_sequence_handle(", [False, True])):
            with self.assertRaises(ValueError):
                miles.verify_log("fdps", "gus", log, flags)
        self.assertEqual(miles.verify_log("fd2", "absent", b"", [False, False]),
                         dict(mdi_installed=False, dig_installed=False))
        config = ("joysticktype=none\n[gus]\ngus=true\n[autoexec]\n" +
                  "\n".join(recover.dos_settings(True)) + "\n")
        report.verify_dos_profile(dict(ail_log=True), config, "[gus]\ngus=true\n")
        with self.assertRaises(ValueError):
            report.verify_dos_profile(dict(ail_log=True), config)

    def test_dos_diagnostics_verify_clock_program_and_hardware(self):
        case = dict(ail_log=True, sound_card="relocated", guest_time="leap-day")
        hardware, clock = recover.diagnostic_config("relocated", "leap-day", True)
        self.assertEqual(clock.hex(), "b9cc07ba1d02b42bcd21b90400ba0000b401cd1ac3")
        config = ("joysticktype=none\n" + hardware + "[autoexec]\nC:\nset AIL_DEBUG=AIL.LOG\n"
                  "set AIL_SYS_DEBUG=1\nset TZ=UTC0\nrem " + clock.hex() + "\nDAY.COM\nFD2.EXE\n")
        report.verify_dos_profile(case, config)
        for old, new in (("240", "220"), ("UTC0", "UTC1"), ("ba1d02", "ba1c02"),
                         ("DAY.COM", ""), ("[autoexec]", "[sblaster]\n[autoexec]")):
            with self.assertRaises(ValueError):
                report.verify_dos_profile(case, config.replace(old, new))
        self.assertEqual(recover.diagnostic_config(None, None, False), ("", None))
        for values in (("absent", "year-end", False), ("sbtype=none", "year-end", True),
                       (None, "julian-start", True, True), ("absent", "leap-day", True, False, True),
                       ("relocated", "1996-03-01", True), (None, True, True)):
            with self.assertRaisesRegex(ValueError, "diagnostic"):
                recover.diagnostic_config(*values)

    def test_dos_clock_uses_fixed_guest_only_settings(self):
        self.assertEqual(recover.dos_settings(), [])
        self.assertEqual(recover.dos_settings(True, True)[:3],
                         ["set AIL_DEBUG=AIL.LOG", "set AIL_SYS_DEBUG=1", "set NO87=1"])
        self.assertEqual(recover.dos_settings(True, tz_rules=True)[-1],
                         "set TZ=CET-01:00:00CEST-02:00:00,M3.5.0/02:00:00,M10.5.0/03:00:00")
        with self.assertRaisesRegex(ValueError, "diagnostics"):
            recover.dos_settings(tz_rules=True)
        with self.assertRaisesRegex(ValueError, "diagnostics"):
            recover.dos_settings(True, tz_rules="CET")

    def test_hidden_store_keeps_original_keys(self):
        keys = recover.route("insert extra_lt_gt/75/960 g*2 kpenter delete")
        self.assertEqual([recover.pulses(k)[0] for k in keys],
                         [("insert", 80), ("extra_lt_gt", 75), ("g", 80), ("g", 80),
                          ("kpenter", 80), ("delete", 80)])
        with self.assertRaises(ValueError):
            recover.route("insert unknown")

    def test_fast_walk_samples_keep_the_same_key_down(self):
        steps = recover.route("1/65/0*2 2/65/0 70")
        self.assertEqual([event for step in steps for event in recover.pulses(step)],
                         [("1", 65), ("1", 65), ("2", 65), ("none", 70)])
        self.assertEqual(recover.route("1 2"), [1, 2])
        for bad in ("enter/65/0", "1/0/0", "2/65/-1", "1/65/120001"):
            with self.assertRaises(ValueError):
                recover.route(bad)

    def test_palette_cache_requires_generated_files_and_separate_read_path(self):
        self.assertEqual(recover.palette_files("fdps", False), {})
        for game, setting in (("fd2", True), ("fdps", "MER1.TMP"), ("fdps", 1)):
            with self.assertRaisesRegex(ValueError, "palette"):
                recover.palette_files(game, setting)
        audit = object.__new__(report.Audit)
        audit.name = "fdps"
        mapping = dict(bases=[1, 2, 3], cs=4, ds=5, code_sha256="guest")
        hashes = recover.palette_files("fdps", True).copy()
        setup = dict(mapping=mapping, stopped=0, pid=42, hashes=hashes)
        cfg = dict(palette_cache=True, source={"recipe": "battle-cache-exit"})
        record = dict(scenario=cfg, palette_setup=setup)
        reads = {0x2a0ba, 0x2a0e2, 0x2a11e}
        with patch.object(audit, "runtime", return_value="guest"):
            audit.verify_palette_restart(record, reads)
            for hits in (reads - {0x2a0e2}, reads | {0x29fe2}):
                with self.assertRaisesRegex(ValueError, "restart"):
                    audit.verify_palette_restart(record, hits)
            with self.assertRaisesRegex(ValueError, "setup"):
                audit.verify_palette_restart(dict(scenario=cfg), reads)
            hashes["MER1.TMP"] = "changed"
            with self.assertRaisesRegex(ValueError, "setup"):
                audit.verify_palette_restart(record, reads)

    def test_mdi_is_explicit_and_never_replaces_installed_drivers(self):
        home = Path("installation")
        self.assertEqual(recover.mdi_assets("fdps", home, True, False), {})
        for game, log, switch in (("fd2", True, True), ("fdps", False, True), ("fdps", True, "MDI.INI")):
            with self.assertRaisesRegex(ValueError, "invalid MDI"):
                recover.mdi_assets(game, home, log, switch)
        for name in ("mdi.ini", "SBPRO2.MDI"):
            with patch.object(Path, "iterdir", return_value=[home / name]):
                with self.assertRaisesRegex(ValueError, "already present"):
                    recover.mdi_assets("fdps", home, True, True)

    def test_missing_entries_follow_only_uncovered_code_and_keep_cycles_bounded(self):
        # 10、30 都已命中。60 只有数据引用，70 只能经运行库到达。两处不据此认定为死代码。
        code = {10: 1, 20: 4, 30: 2, 40: 1, 50: 2, 60: 3, 70: 1, 90: 5}
        links = [(10, [], []), (20, [10, 50], []), (30, [20], []), (40, [30], []),
                 (50, [20, 40], []), (60, [], [30]), (70, [90], []), (90, [30], [])]
        rows, untouched = gains.missing_entries(code, links, {10, 30}, 80)
        self.assertEqual(rows, [(40, [30], 3, 7), (20, [10], 2, 6)])
        self.assertEqual(untouched, {60, 70})
        # 只统计 80 起的代码，但仍识别从 30 进入的路径，不能反向计入 70。
        late = {pc: size for pc, size in code.items() if pc >= 80}
        self.assertEqual(gains.missing_entries(late, links[-1:], {10, 30}, 91), ([(90, [30], 1, 5)], set()))
        with self.assertRaisesRegex(ValueError, "incomplete IDA"):
            gains.missing_entries(code, links[:-1], {10, 30}, 80)

    def test_unlinked_code_keeps_all_potential_external_entries(self):
        base = report.BASE
        code = {base + i: 1 for i in range(10)}
        links = [(base + i, [base + parent for parent in parents], data) for i, (parents, data) in enumerate([
            ([], []), ([0], []), ([], [0x60000]), ([2], []), ([], []), ([4], []),
            ([1000], []), ([6], []), ([9], []), ([8], []),
        ])]
        fixups = {1: (4, 1, 4), 2: (4, 2, 8)}
        self.assertEqual(gains.no_static_path(code, links, {base}, fixups), {base + 8, base + 9})

    def test_diagnostics_never_displace_normal_routes(self):
        groups = {"music": {1, 2}, "math": {2, 3}, "disc": {1, 4}, "game": {5}, "driver": {4, 6}}
        plans = {"music": {"ail_log": True}, "math": {"no87": True}, "disc": {"swap_disc": True},
                 "game": {}, "driver": {"fd2_mdi": True}}
        self.assertEqual(gains.without_diagnostics(groups, plans), {1, 4, 5})
        for key in ("sound_card", "guest_time", "empty_disc"):
            self.assertEqual(gains.without_diagnostics({"setup": {8}}, {"setup": {key: "variant"}}), set())

    def test_empty_disc_has_only_root_and_parent_records(self):
        image = recover.empty_iso()
        self.assertEqual(report.checksum(image), "fb1be5c32a8af5f0999ccb08f670e3c2eff6d59bb7d8cc9c0832def08877a4ce")
        volume = image[16 * 2048:17 * 2048]
        self.assertEqual(volume[:7], b"\x01CD001\x01")
        self.assertEqual(int.from_bytes(volume[80:84], "little") * 2048, len(image))
        start = int.from_bytes(volume[158:162], "little") * 2048
        root = image[start:start + 2048]
        self.assertEqual(root[:34], volume[156:190])
        self.assertEqual(root[34:68], volume[156:189] + b"\x01")
        self.assertFalse(any(root[68:]))
        self.assertNotIn(b"PACK.VFS", image)

    def test_disc_swap_has_separate_probe_and_requires_field_response(self):
        self.assertEqual(instrument.observer(), Path(instrument.__file__).with_name("trace.inc").read_bytes())
        self.assertNotIn(b"swapInNextDisk", instrument.observer())
        self.assertEqual(instrument.observer(True).count(b"::swapInNextDisk(true)"), 1)
        route = recover.route("100 e 900 r/70/860 120*3 left")
        rows = [dict(step=i, data=dict(cursor=[x, 120], actors="same")) for i, x in [(-1, 24), (3, 48), (7, 24)]]
        report.verify_disc_response(route, rows)
        with self.assertRaisesRegex(ValueError, "acknowledgement"):
            report.verify_disc_response([100, "x", *route[2:]], rows)
        with self.assertRaisesRegex(ValueError, "sample steps"):
            report.verify_disc_response(route, rows[:-1])
        rows[1]["data"]["actors"] = "changed"
        with self.assertRaisesRegex(ValueError, "field response"):
            report.verify_disc_response(route, rows)
        rows[1]["data"] = rows[0]["data"]
        with self.assertRaisesRegex(ValueError, "field response"):
            report.verify_disc_response(route, rows)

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
        more = (resources[0] + [bytes(131)], *resources[1:])
        pair = crypt(recover.save_bytes(more, dict(plan, slot=0, second_stage=2)))
        second = SLOT_BASE + SLOT_STRIDE
        self.assertEqual(pair[second:second + ROSTER_SIZE], pair[SLOT_BASE:SLOT_BASE + ROSTER_SIZE])
        self.assertEqual(pair[SLOT_BASE + ROSTER_SIZE], 1)
        self.assertEqual(pair[second + ROSTER_SIZE], 2)
        self.assertEqual(sum(pair[:-4]), int.from_bytes(pair[-4:], "little"))
        for slot, stage in ((2, 1), (0, 3), (0, 0)):
            with self.assertRaisesRegex(ValueError, "second manual"):
                recover.save_bytes(more, dict(plan, slot=slot, second_stage=stage))
        teams = (*more[:2], dict(more[2], other=["e", "p"]), more[3])
        tavern = crypt(recover.save_bytes(teams, dict(plan, tavern_load=[2, "other"])))
        self.assertEqual(tavern[SLOT_BASE:SLOT_BASE + 160], template + player)
        self.assertEqual(tavern[SLOT_BASE + ROSTER_SIZE:SLOT_BASE + ROSTER_SIZE + 2], b"\2\2")
        self.assertEqual(tavern[second:-4], data[second:-4])
        self.assertEqual(sum(tavern[:-4]), int.from_bytes(tavern[-4:], "little"))
        for slot, stage in ((0, 1), (2, 3), (2, 0)):
            with self.assertRaisesRegex(ValueError, "tavern"):
                recover.save_bytes(teams, dict(plan, slot=slot, tavern_load=[stage, "other"]))
        edited = crypt(recover.save_bytes(resources, dict(plan, actors={"0": {"hp": 1}}, members={"0": {"hp": 0}})))
        self.assertEqual(edited[UNITS + 64:UNITS + 66], b"\1\0")
        for start in (0x8a3, SLOT_BASE + 2 * SLOT_STRIDE):
            self.assertEqual(edited[start + 64:start + 66], b"\0\0")
        self.assertEqual(recover.save_bytes(resources, plan), raw)
        self.assertEqual(template, bytes(80))
        extended = dict(plan, reinforcements=["e", "p"], actors={"2": {"flags": 1}})
        data = crypt(recover.save_bytes(resources, extended))
        self.assertEqual(data[META + 1], 4)
        self.assertEqual(data[UNITS + 2 * 80 + 5], 1)
        self.assertEqual(data[UNITS + 3 * 80:UNITS + 4 * 80], player)
        self.assertEqual(resources[3]["army"], ["p", "e"])
        with self.assertRaises(ValueError):
            recover.save_bytes(resources, dict(plan, reinforcements=["e"] * 95))
        for bad in (dict(slot=3), dict(stage=30), dict(flags={"32": 2}), dict(templates=[(0, 0, 1)]),
                    dict(actors={"-1": {"hp": 1}}), dict(members={"1": {"hp": 0}})):
            with self.assertRaises(ValueError):
                recover.save_bytes(resources, dict(plan, **bad))

    def test_extensions_only_inherit_save_conditions(self):
        original = dict(stage=0, field=True, keys="u", require=["0x12345"], sample="actors")
        extra = dict(base="a", keys="e", require=["0x12346"])
        routes = recover.extend({"a": original}, {"b": extra})
        self.assertEqual(routes["b"], dict(stage=0, **extra))
        self.assertEqual(routes["a"]["keys"], "u")
        for bad in (dict(keys=""), dict(base="b"), dict(require=[]), dict(stop=["0x12345", 100])):
            with self.assertRaises(ValueError):
                recover.extend({"a": original}, {"b": dict(extra, **bad)})
        for game in ("fd2", "fdps"):
            routes = json.loads(recover.recipe_path(game).read_bytes())["routes"]
            added = recover.extensions(game)
            self.assertEqual(len(recover.extend(routes, added)), len(routes) + len(added))
            for case in added.values():
                self.assertTrue(recover.route(case["keys"]))

    def test_chest_override_only_changes_the_requested_funds(self):
        meta = bytearray(131)
        meta[83:86] = bytes((1, 100, 0))
        resources = ([bytes(meta)], {"ally": bytes(80)}, {"p": ["ally"]}, {"f": ["ally"]})
        case = dict(stage=0, turn=1, camera=[0, 0], cursor=[0, 0], focus=[0, 0], gold=0,
                    options=[1, 1, 1, 1], formation="f", party="p")
        before = crypt(recover.save_bytes(resources, case))
        after = crypt(recover.save_bytes(resources, dict(case, chest_funds={"0": 0})))
        self.assertEqual([i for i, pair in enumerate(zip(before[:-4], after[:-4])) if pair[0] != pair[1]], [84])
        self.assertEqual(after[84], 0)
        for bad in ({"16": 1}, {"1": 1}, {"0": -1}, {"0": 32768}):
            with self.assertRaisesRegex(ValueError, "invalid chest"):
                recover.save_bytes(resources, dict(case, chest_funds=bad))
        event = crypt(recover.save_bytes(resources, dict(case, chest_events={"0": 7})))
        self.assertEqual(event[83:86], bytes([2, 7, 0]))
        self.assertEqual(before[:83] + before[86:-4], event[:83] + event[86:-4])
        self.assertEqual(sum(event[:-4]), int.from_bytes(event[-4:], "little"))
        for bad in ({"16": 7}, {"0": -1}, {"0": 50}):
            with self.assertRaisesRegex(ValueError, "invalid chest event"):
                recover.save_bytes(resources, dict(case, chest_events=bad))
        with self.assertRaisesRegex(ValueError, "invalid chest event"):
            recover.save_bytes(resources, dict(case, chest_funds={"0": 3}, chest_events={"0": 7}))

    def test_intro_keeps_blank_intervals_but_never_sends_a_skip_key(self):
        record = dict(scenario=dict(game="fd2", name="idle-title-intro", menu="intro", route=["d"]),
                      frames=[dict(name="title", ms=1600), dict(name="ready", ms=1850)],
                      intro=[dict(name="intro0001", file="intro0001.png", ms=1100)],
                      actions=[[1, "none", 5000, 100, 0x3ccb4, 2], [100, "none", 500, 600, 0, 3],
                               [600, "none", 500, 1100, 0, 3], [1100, "none", 500, 1600, 0, 4],
                               [1600, "none", 250, 1850, 0, 4], [1850, "down", 80, 1930, 0, 5],
                               [1930, "none", 460, 2390, 0, 5]])
        report.verify_observations(record)
        for index, field, bad in ((0, 1, "esc"), (2, 1, "enter"), (2, 4, 0x10000), (4, 2, 500)):
            altered = json.loads(json.dumps(record))
            altered["actions"][index][field] = bad
            with self.assertRaises(ValueError):
                report.verify_observations(altered)
        for bad in (dict(actions=record["actions"][:1] + record["actions"][2:]), dict(intro=[]),
                    dict(intro=[dict(record["intro"][0], ms=601)]), dict(intro=record["intro"] * 2),
                    dict(scenario=dict(record["scenario"], name="other"))):
            with self.assertRaises(ValueError):
                report.verify_observations(dict(record, **bad))

    def test_opening_keys_must_start_at_entry_and_be_released(self):
        record = dict(scenario=dict(game="fdps", menu="hold-escape", exit=True, route=["u", ["e", 80, 500]]),
                      frames=[dict(name="title"), dict(name="ready", ms=6000), dict(name="step0000", ms=6540)],
                      actions=[[1, "none", 5000, 100, 0x43298, 1], [100, "esc", 1500, 1600, 0, 2],
                               [1600, "none", 4000, 5600, 0, 3], [5600, "none", 400, 6000, 0, 4],
                               [6000, "up", 80, 6080, 0, 5], [6080, "none", 460, 6540, 0, 6],
                               [6540, "enter", 80, 6620, 0, 7], [6620, "none", 500, 7120, 0, 8]])
        report.verify_observations(record)
        for index, field, bad in ((1, 0, 101), (1, 1, "none"), (1, 2, 1499), (2, 1, "esc")):
            altered = json.loads(json.dumps(record))
            altered["actions"][index][field] = bad
            with self.assertRaises(ValueError):
                report.verify_observations(altered)

    def test_menu_during_scroll_needs_the_first_input_checkpoint(self):
        state = dict(actors="01" * 80, count=1, stage=0, gold=0, rewards="00" * 48, flags="00" * 32)
        record = dict(scenario=dict(game="fdps", menu="continue", first_input=True, sample="chest", route=["r"]),
                      loaded=dict(state=[0], actor_sha256=report.checksum(bytes([1]) * 80)),
                      frames=[dict(name="title"), dict(name="ready", ms=100)],
                      actions=[[1, "none", 7250, 100, 0x2bae0, 1], [100, "right", 80, 180, 0, 2],
                               [180, "none", 460, 640, 0, 3]],
                      samples=[dict(step=-1, ms=100, data=dict(state, cursor=[384, 384])),
                               dict(step=0, ms=640, data=dict(state, cursor=[408, 384]))])
        report.verify_observations(record)
        for field, bad in ((1, "esc"), (3, 99), (4, 0)):
            altered = json.loads(json.dumps(record))
            altered["actions"][0][field] = bad
            with self.assertRaises(ValueError):
                report.verify_observations(altered)

    def test_exit_needs_confirmation_after_the_last_guest_frame(self):
        record = dict(scenario=dict(exit=True, route=["u", ["e", 80, 500]]),
                      frames=[dict(name="title"), dict(name="ready", ms=1), dict(name="step0000", ms=541)],
                      actions=[[1, "up", 80, 81, 0, 1], [81, "none", 460, 541, 0, 2],
                               [541, "enter", 80, 621, 0, 3], [621, "none", 500, 1121, 0, 4]])
        report.verify_observations(record)
        with self.assertRaises(ValueError):
            report.verify_observations(dict(record, frames=record["frames"][:2]))
        with self.assertRaises(ValueError):
            report.verify_observations(dict(record, actions=record["actions"][:-1]))
        with self.assertRaises(ValueError):
            report.verify_observations(dict(record, scenario=dict(record["scenario"], sample="actors")))
        record["actions"][2][1] = "esc"
        record["scenario"]["route"][1][0] = "x"
        with self.assertRaises(ValueError):
            report.verify_observations(record)

    def test_stage_30_is_only_a_terminal_cast_observation(self):
        cfg = dict(game="fd2", name="victory-credits-29", sample="town", menu="continue",
                   route=[1000], stop=["0x25975", 420])
        party = dict(options=[1, 1, 0, 1], count=1, gold=500, roster="00" * 80)
        frames = [dict(name="title"), dict(name="ready", ms=10), dict(name="end", state=[30])]
        actions = [[10, "none", 1000, 530, 0x25975], [530, "none", 420, 950, 0]]
        samples = [dict(step=-1, ms=10, data=dict(party, stage=29)), dict(step=0, ms=950, data=dict(party, stage=30))]
        record = dict(scenario=cfg, frames=frames, actions=actions, samples=samples)
        report.verify_observations(record)
        for changed in (dict(name="other"), dict(game="fdps"), dict(sample="promotion")):
            with self.assertRaises(ValueError):
                report.verify_observations(dict(record, scenario=dict(cfg, **changed)))
        samples[0]["data"]["stage"] = 28
        with self.assertRaises(ValueError):
            report.verify_observations(record)

    def test_short_ending_returns_to_dos_without_a_confirmation_key(self):
        cfg = dict(game="fdps", exit=True, route=[400, 400], stop=["0x3b981", 6200])
        frames = [dict(name="title"), dict(name="ready", ms=1),
                  dict(name="step0000", ms=401, state=[26], file="step0000.png")]
        actions = [[1, "none", 400, 401, 0], [401, "none", 400, 612, 0x3b981],
                   [612, "none", 6200, 6812, 0]]
        record = dict(scenario=cfg, frames=frames, actions=actions)
        report.verify_observations(record)
        for bad in (dict(state=[29]), dict(ms=6812, name="step0001", file="step0001.png"),
                    dict(file="ready.png"), dict(name="step0", file="step0.png")):
            with self.assertRaises(ValueError):
                report.verify_observations(dict(record, frames=frames[:2] + [dict(frames[-1], **bad)]))
        for changed in (actions[:-1], actions + [[6812, "none", 400, 7212, 0]],
                        actions[:-1] + [[612, "none", 6200, 6700, 0]]):
            with self.assertRaises(ValueError):
                report.verify_observations(dict(record, actions=changed))

    def test_first_manual_requires_battle_then_town(self):
        blank = bytes(80 * 12)
        for game, triggers in (("fd2", [0x16cf3, 0x117e7, 0x11ab3, 0x26441]),
                               ("fdps", [0x2bb3d, 0x29370, 0, 0x3131b])):
            case = dict(menu="first-manual", base="new-game", stage=0)
            self.assertEqual(recover.save_bytes(None, case), b"")
            with self.assertRaises(ValueError):
                recover.save_bytes(None, dict(case, stage=1))
            sequence = iter(triggers)
            actions, times = [], [100]
            def step(key, duration, watch):
                trigger = next(sequence) if watch else 0
                start = actions[-1][3] if actions else times[0]
                actions.append([start, key, duration, start + duration, trigger, 1])
                if trigger in (0x2bb3d, 0x29370):
                    times.append(actions[-1][3])
                return trigger
            first_manual.drive(game, step, lambda _: times.append(actions[-1][3]))
            self.assertIsNone(next(sequence, None))
            self.assertEqual(len(times), 3)
            self.assertEqual(actions[-1][1], "none")
            fd2 = game == "fd2"
            units = blank if fd2 else bytes(80 * 23)
            rows = [dict(ms=t, state=[0, turn, len(units) // 80, 0, 0, 0, int(not fd2 and i == 2) * 2],
                         actors=units.hex()) for i, (t, turn) in
                    enumerate(zip(times, [1, 2, 3] if fd2 else [1, 4, 4], strict=True))]
            village = dict(ms=actions[-1][3], name="village", state=[1, 3, 0, 0, 0, 0, 2])
            record = dict(scenario=dict(game=game), campaign=rows, actions=actions,
                          frames=[{}, dict(ms=100, state=rows[0]["state"]), village],
                          first_field=dict(actor_sha256=report.checksum(units)),
                          party=dict(stage=1, count=1, roster=bytes(2560).hex(), options=[1] * 4))
            self.assertEqual(first_manual.verify(record), village["ms"])
            for changed in (dict(actions=actions[:-1]), dict(campaign=rows[:-1]),
                            dict(party=dict(record["party"], roster="00"))):
                with self.assertRaises(ValueError):
                    first_manual.verify(dict(record, **changed))
            next(a for a in actions if a[4])[4] = 0x12345
            with self.assertRaises(ValueError):
                first_manual.verify(record)

    def test_first_save_requires_new_game_and_a_real_field_entry(self):
        plan = dict(menu="first-save", base="new-game", stage=0)
        self.assertEqual(recover.save_bytes(None, plan), b"")
        for bad in (dict(base="continue"), dict(stage=1)):
            with self.assertRaises(ValueError):
                recover.save_bytes(None, dict(plan, **bad))
        for game, sample, state, pc, delay in (
            ("fd2", "actors", [0, 1, 12, 7, 14], 0x117e7, 1200),
            ("fdps", "chest", [0, 1, 23, 384, 384], 0x20e8c, 6400),
        ):
            with self.subTest(game=game):
                record = dict(scenario=dict(plan, game=game, sample=sample), first_field=dict(state=state),
                              frames=[dict(ms=100), dict(ms=4100 + delay, state=state)],
                              actions=[[100, "enter", 65, 165, 0], [165, "none", 150, 315, 0],
                                       [315, "none", 3500, 3815, 0], [3815, "enter", 80, 3895, 0],
                                       [3895, "none", 460, 4100, pc], [4100, "none", delay, 4100 + delay, 0]])
                report.verify_first_battle(record)
                with self.assertRaises(ValueError):
                    report.verify_first_battle(dict(record, loaded=True))
                for i, field, bad in ((0, 1, "esc"), (3, 4, pc), (4, 4, 0), (4, 4, pc + 1), (5, 2, delay - 1)):
                    altered = json.loads(json.dumps(record))
                    altered["actions"][i][field] = bad
                    with self.assertRaises(ValueError):
                        report.verify_first_battle(altered)

    def test_stop_must_match_guest_trigger_and_release(self):
        record = dict(scenario=dict(stop=["0x10000", 900], route=["e", "u"]),
                      frames=[dict(name="title"), dict(name="ready", ms=100), dict(name="step0000", ms=1040)],
                      actions=[[100, "enter", 80, 140, 0x10000, 1], [140, "none", 900, 1040, 0, 2]])
        report.verify_observations(record)
        for index, field, bad in ((0, 1, "down"), (0, 4, 0), (0, 4, 0x10001), (1, 2, 500), (1, 1, "enter")):
            altered = json.loads(json.dumps(record))
            altered["actions"][index][field] = bad
            with self.assertRaises(ValueError):
                report.verify_observations(altered)

    def test_state_changes_must_match_input_boundaries(self):
        record = dict(scenario=dict(sample="options", route=["e"]),
                      frames=[dict(name="title"), dict(name="ready", ms=100)],
                      actions=[[100, "enter", 80, 180, 0, 10], [180, "none", 460, 640, 0, 12]],
                      samples=[dict(step=-1, ms=100, data=dict(values=[0, 0, 0, 0])),
                               dict(step=0, ms=640, data=dict(values=[1, 0, 0, 0]))])
        report.verify_observations(record)
        for bad in (dict(ms=180), dict(step=1), dict(data=dict(values=[0, 0, 0, 0])), dict(data=dict(values=[1]))):
            with self.assertRaises(ValueError):
                report.verify_observations(dict(record, samples=[record["samples"][0], dict(record["samples"][1], **bad)]))

    def test_growth_clock_must_account_for_all_random_calls(self):
        # 初值与前两次取数后 0x627b8 的 WORD。允许同种子被连续取样。
        def row(state):
            return dict(data=dict(rng=state))

        rows = [row(0), row(0x80a4), row(0x80a4), row(0x85c0)]
        report.verify_growth_rng(rows, 2)
        for calls in (0, 1, 3):
            with self.assertRaises(ValueError):
                report.verify_growth_rng(rows, calls)
        with self.assertRaises(ValueError):
            report.verify_growth_rng(list(reversed(rows)), 2)

    def test_battle_pulses_keep_the_original_hold_and_release(self):
        unit = bytes(80)
        data = dict(stage=6, count=1, turn=1, cursor=[0, 0], actors=unit.hex(), gold=0,
                    flags=bytes(32).hex(), rewards=bytes(48).hex())
        record = dict(scenario=dict(game="fdps", menu="continue", sample="battle",
                                    route=[["e", 75, 20]], random_watch=[0x307a1, 0x42cf8]),
                      frames=[dict(name="title"), dict(name="ready", ms=100), dict(name="end", ms=195)],
                      loaded=dict(actor_sha256=report.checksum(unit), state=[6, 1, 1]),
                      actions=[[100, "enter", 75, 130, 0x307a1, 1], [130, "enter", 45, 161, 0x42cf8, 2],
                               [161, "enter", 14, 175, 0, 2], [175, "none", 20, 195, 0, 2]],
                      samples=[dict(step=-1, ms=100, data=data), dict(step=0, ms=195, data=dict(data, turn=2))])
        report.verify_observations(record)
        # 只有初始非空、整槽清零且停在清表指令内的样本需要重采，合法的 HP 归零仍须对照。
        first = bytes([14, 16]) + bytes(62) + bytes([1]) + bytes(15)
        clearing = dict(record, loaded=dict(record["loaded"], actor_sha256=report.checksum(first)),
                        frames=[*record["frames"][:2], dict(name="step0000", ms=195, tail=[0x4c3d0]),
                                record["frames"][-1]],
                        samples=[dict(step=-1, ms=100, data=dict(data, actors=first.hex())), record["samples"][1]])
        with self.assertRaisesRegex(ValueError, "during relocation"):
            report.verify_observations(clearing)
        clearing["samples"][1] = dict(step=0, ms=195, data=dict(data, actors=(first[:64] + bytes(16)).hex()))
        report.verify_observations(clearing)
        for bad in (["none", 45], ["enter", 75]):
            with self.assertRaisesRegex(ValueError, "resumed input"):
                record["actions"][1][1:3] = bad
                report.verify_observations(record)

    def test_battle_clock_separates_interrupts_from_game_rolls(self):
        # 时钟先进入中断，跨毫秒才写入。接下来两次游戏取数在同一个毫秒内完成。
        seed = [1]
        for _ in range(6):
            seed.append((seed[-1] * 1103515245 + 12345) & 0xffffffff)
        record = dict(frames=[{}, dict(ms=100)],
                      actions=[[100, "none", 50, 101, 0x307a1], [101, "none", 49, 102, 0x42cf8],
                               [102, "none", 48, 110, 0x42cf8], [110, "none", 40, 141, 0x307a1]],
                      clock=[[100, 1, seed[1]], [101, 2, seed[1]], [102, 2, seed[2]],
                             [110, 2, seed[4]], [141, 3, seed[6]]])
        self.assertEqual(report.battle_rolls(record), [(2, seed[3]), (2, seed[4]), (3, seed[6])])
        record["actions"][-1][4] = 0x42cf8
        self.assertEqual(report.battle_rolls(record)[-1], (2, seed[5]))
        record["clock"][-1][-1] = 123
        with self.assertRaisesRegex(ValueError, "ambiguous"):
            report.battle_rolls(record)
        with self.assertRaisesRegex(ValueError, "missing battle clock"):
            report.battle_rolls(dict(record, clock=record["clock"][:-1]))
        record["actions"][2][4] = 0
        with self.assertRaisesRegex(ValueError, "without trigger"):
            report.battle_rolls(record)

    def test_compare_only_net_gains(self):
        groups = {"old": {0x10000}, "short": {0x10001}, "long": {0x10001, 0x10002}, "other": {0x10003}}
        added = gains.selection({0x10000}, groups, 4)
        self.assertEqual(added, {"long": {0x10001, 0x10002}, "other": {0x10003}})
        self.assertFalse(gains.selection(set().union(*groups.values()), groups, 4))

    def test_prior_routes_require_current_evidence_and_never_reuse_a_verdict(self):
        proof = dict(reference="route", report_sha256="a", trace_sha256="b", fixture="c")
        earlier = {"old": dict(proof, new_pcs=500, comparison={"passed": True})}
        groups = {"old": {0x10000, 0x10001}, "repeat": {0x10000}, "extra": {0x10001, 0x10002}}
        prior = gains.verified_prior(earlier, {"old": proof}, groups)
        self.assertEqual(gains.selection(prior, groups, 3), {"extra": {0x10002}})
        for rows in ({}, {"old": dict(proof, report_sha256="changed")}, {"old": dict(proof, fixture="changed")}):
            with self.assertRaisesRegex(ValueError, "missing or changed"):
                gains.verified_prior(earlier, rows, groups)

    def test_function_gaps_distinguish_local_only_and_shared_chunks(self):
        functions = [(10, "first", [(10, 12), (18, 20), (19, 20)]), (12, "second", [(12, 14), (18, 20)])]
        instructions = {10: 1, 11: 1, 12: 2, 14: 1, 18: 1, 19: 1, 20: 1}
        rows = gains.function_gaps(functions, instructions, {10, 18}, {10, 11, 18, 19})
        self.assertEqual(rows, [(12, "second", 3, 2, 1), (10, "first", 4, 2, 0)])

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
