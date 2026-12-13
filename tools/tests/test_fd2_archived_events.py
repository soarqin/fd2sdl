"""原版实窗回执和受控结算的独立反例，不使用原版数据。"""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/"tools"))
try:
    import PIL
except ModuleNotFoundError:
    PIL = None
try:
    import numpy as np
except ModuleNotFoundError:
    np = None


@unittest.skipUnless(PIL, "原版回执解析需要 Pillow")
class ArchivedEvents(unittest.TestCase):
    def test_credits_excerpt_is_bounded_and_cannot_replace_ending(self):
        from fd2_settlement_audio import excerpt_steps
        steps = [("story-30", "ENTER"), ("credits-first", "ENTER"), ("credits-last", "ENTER"),
                 ("logo", None), ("caption-00", None), ("caption-01", None), ("terminal", None)]
        self.assertEqual(excerpt_steps(steps, "credits"), steps[:-1])
        self.assertEqual(steps[-1][0], "terminal")
        for damaged in (steps[:-2], steps[1:], steps[:1] + steps, steps[::-1]):
            with self.assertRaises(ValueError):
                excerpt_steps(damaged, "credits")

    @unittest.skipUnless(np is not None, "音频相关度测试需要 NumPy")
    def test_music_ranking_preserves_order_and_rejects_truncated_windows(self):
        from verify_fd2_settlement_music import rank
        target = np.eye(12, dtype=np.float32)
        alternate = target[::-1]
        bank = {18: alternate, 4: target}
        rows = rank(bank, target, .04, .12)
        self.assertEqual(rows[0]["track"], 4)
        self.assertAlmostEqual(rows[0]["offset"], .04)
        self.assertEqual(rank(bank, alternate, .04, .12)[0]["track"], 18)
        self.assertEqual(rank(bank, target * 0, .04, .12)[0]["score"], 0)
        for at, length in [(-1, .1), (0, 0), (.2, .2)]:
            with self.assertRaises(ValueError):
                rank(bank, target, at, length)

    def folder(self):
        out = ROOT/"build/test-artifacts/runs"
        out.mkdir(exist_ok=True, parents=True)
        temp = tempfile.TemporaryDirectory(prefix="fd2-audit-", dir=out)
        self.addCleanup(temp.cleanup)
        return Path(temp.name)

    def test_delivery_is_separate_from_success(self):
        from verify_fd2_archived_events import inputs
        d = self.folder()
        process = dict(cleaned=True, forced_cleanup=False, exit_code=0, pid=123,
                       input_backend="PostMessageW HWND", command=["--no-config"], settings_identity="none")
        delivery = dict(pid=123, hwnd=500, backend="PostMessageW HWND", foreground_guard_ok=True,
                        noactivate_verified=True, key_down_sent=True, key_up_sent=True, sent=1, release=1)
        keys = [dict(key=k, pid=123, time=i, delivery=delivery, accepted=True, transport_ok=True)
                for i, k in enumerate(("ESC", "UP", "ENTER"))]
        report = dict(processes=[process], inputs=keys, checkpoints=[dict(pid=123)], ok=True, kind="sdl",
                      sources_unchanged=True, app_sha256="a"*64)
        (d/"report.json").write_text(json.dumps(report), encoding="utf8")
        for name in ("input-trace", "input-delivery"):
            (d/(name+".jsonl")).write_text("\n".join(map(json.dumps, keys)), encoding="utf8")
        self.assertEqual(inputs(d, report)["keys"], ["UP", "ENTER"])
        keys[2]["accepted"] = False
        (d/"input-delivery.jsonl").write_text("\n".join(map(json.dumps, keys)), encoding="utf8")
        with self.assertRaisesRegex(ValueError, "background input"):
            inputs(d, report)

    def test_overwritten_checkpoint_not_reused(self):
        from verify_fd2_archived_events import frame_checks, pixel_diff, Image
        d = self.folder()
        with ZipFile(d/"wgc-original.zip", "w"):
            pass
        frames, missing = frame_checks(d, d, [("town", "menu", None)]*2)
        self.assertFalse(frames)
        self.assertEqual(missing, [[0, "town", "overwritten"], [1, "town", "missing or ambiguous WGC pair"]])
        left = Image.new("RGB", (3, 2))
        right = left.copy()
        right.putpixel((2, 1), (1, 2, 3))
        right.putpixel((0, 1), (4, 5, 6))
        self.assertEqual(pixel_diff(left, right), dict(pixels=2, above_three=1, maximum=6, box=(0, 1, 3, 2)))

    def test_schedule_not_inferred_from_output_count(self):
        from verify_fd2_archived_events import META, resolve_groups
        state = bytearray(0x59cb)
        state[META] = 5
        sources = [(30, "append_group", 2), (31, "append_dynamic", 2), (5, "append_dynamic", 5)]
        state[3:9] = bytes((5, 31, 1, 6, 5, 0))
        state[0x30a3+16] = 9
        self.assertEqual(resolve_groups(sources, state), [2])
        state[META] = 6
        self.assertEqual(resolve_groups(sources, state), [2, 9])
        with self.assertRaisesRegex(ValueError, "dynamic group"):
            resolve_groups([(5, "append_dynamic", 6)], state)

    def test_unwritten_bytes_expire_on_replacement_or_write(self):
        from verify_fd2_archived_events import META, UNITS, differences, inherited_holes
        old = bytearray(0x59cb)
        old[META+1] = 1
        pos = UNITS+40
        prior = old.copy()
        prior[pos] = 1
        current = prior.copy()
        holes = {pos, pos+9, UNITS+64}
        self.assertEqual(inherited_holes(old, prior, old, current, holes), {pos})
        current[pos] = 2
        self.assertFalse(inherited_holes(old, prior, old, current, holes))
        current[pos] = 1
        current[UNITS+7] = 2
        self.assertFalse(inherited_holes(old, prior, old, current, holes))
        current[-1] = 1
        self.assertEqual([v[-1] for v in differences(old, current, {pos})],
                         ["unresolved", "unwritten", "checksum"])

    def test_metadata_only_allows_documented_ai_changes(self):
        from verify_fd2_archived_events import active_metadata
        meta = bytearray(131+26)
        meta[2], meta[132], meta[152] = 1, 112, 2
        source = meta.copy()
        source[148] = 8
        held = [dict(offset=148, id=112, group=2, original=0, controlled=8)]
        self.assertEqual(active_metadata(meta, source, held), source)
        for invalid in ([], held*2, [dict(held[0], id=99)], [dict(held[0], offset=147)]):
            with self.assertRaises(ValueError):
                active_metadata(meta, source, invalid)
        source[150] = 3
        with self.assertRaises(ValueError):
            active_metadata(meta, source, held)

    def test_scheduled_groups_require_the_correct_next_turn(self):
        from verify_fd2_archived_events import META, scheduled_groups
        a = bytearray(0x59cb)
        a[META:META+3] = bytes((3, 46, 27))
        a[0x30b5] = 1
        b = a.copy()
        b[META], b[0x30b4] = 4, 1
        b[9:12] = bytes((3, 70, 0))
        self.assertEqual(scheduled_groups("opcode69", a, b, []), [3, 4, 5])
        b[10] = 71
        with self.assertRaises(ValueError):
            scheduled_groups("opcode69", a, b, [])

    def test_legacy_empty_cell_requires_pixel_evidence(self):
        from verify_fd2_archived_events import checkpoints
        row = dict(name="end-proven-empty", checked_pixels=576, max_channel_delta=3,
                   cancellation_notice_observed=False)
        self.assertEqual(len(checkpoints(dict(checkpoints=[row]))), 1)
        for bad in (dict(checked_pixels=575), dict(max_channel_delta=4), dict(cancellation_notice_observed=True)):
            with self.assertRaises(ValueError):
                checkpoints(dict(checkpoints=[dict(row, **bad)]))

    def test_supplement_cannot_replace_a_result(self):
        from verify_fd2_archived_events import combine, sha
        d = self.folder()
        report = d/"first.json"
        update = d/"fix.json"
        save = dict(file="a.SAV", original="a", sdl="b", count=[2, 2], turn=5,
                    unverified_template="unknown", differences=[[10, 1, 2, "unresolved"]])
        base = dict(stage=3, saves=[save])
        report.write_text(json.dumps(dict(pairs={"one": base}, failures={})), encoding="utf8")
        fixed = dict(save, unverified_template=None, differences=[[10, 1, 2, "unwritten"]])
        for item in (fixed, dict(fixed, original="other"), dict(fixed, turn=6),
                     dict(fixed, differences=[[10, 3, 4, "unwritten"]])):
            supplement = dict(pairs={"one": dict(base, saves=[item])}, previous=sha(report), failures={})
            update.write_text(json.dumps(supplement), encoding="utf8")
            if item is fixed:
                self.assertEqual(combine([report, update])[0]["one"]["saves"], [fixed])
            else:
                with self.assertRaises(ValueError):
                    combine([report, update])
        for parts in ([report, report], [update]):
            with self.assertRaises(ValueError):
                combine(parts)

    def test_entry_route_skips_common_slot_checks(self):
        from run_original_transition import reference_keys, reference_protocol
        for stage, pages in ((3, 9), (4, 15), (5, 21)):
            prepared = dict(state=dict(stage=stage), pages=[dict(fragment=0)]*pages, direct=True)
            items = reference_protocol(prepared)
            keys = reference_keys(pages, True)
            self.assertEqual(len(items), len(keys))
            self.assertEqual(len(items), pages+13)
            self.assertFalse(any("saved_slot" in row or "hotel" in row["name"] for row in items))
            self.assertEqual(items[5]["name"], "deploy-final-yes")
            self.assertEqual(keys[6:7+pages], ["ENTER"]*(1+pages))
            self.assertEqual(items[-1]["name"], "entry-save-returned-browse")

    def test_entry_byte_boundaries(self):
        from fd2_stage_settlement import UNITS, STRIDE, classify_entry
        first = UNITS+7*STRIDE
        offsets = [1171, 1430, 1431, 2210, 2211, first-STRIDE+40, first+40, first+49,
                   UNITS+42*STRIDE+40, 0x59c7]
        changed = [[hex(i), 1, 0] for i in offsets]+[[hex(first+41), 0, 1]]
        self.assertEqual(classify_entry(changed, 4), dict(metadata_tail=2, unwritten=1, checksum=1, unresolved=7))

    def test_restart_moves_up_at_occupied_left_cell(self):
        from fd2_settlement_evidence import META, UNITS, restart_step
        state = bytearray(0x59cb)
        state[META:META+10] = bytes((1, 33, 5, 5, 18, 13, 22, 8, 4, 8))
        state[UNITS:UNITS+2] = bytes((12, 22))
        self.assertEqual(restart_step(state), ("UP", (196, 76)))
        state[UNITS:UNITS+2] = bytes((13, 21))
        with self.assertRaisesRegex(ValueError, "occupied"):
            restart_step(state)
        state[META+9] = 9
        with self.assertRaisesRegex(AssertionError, "focus"):
            restart_step(state)

    def test_leader_overlay_retains_full_cursor(self):
        from unittest.mock import patch
        from PIL import Image
        from fd2_transition_oracle import entry_overlays
        actor = dict(hidden=False, position=[10, 17], unit_id=9, direction=0)
        geometry = dict(stage=3, first_focus_world=[10, 16], actors=[actor])
        base = Image.new("P", (24, 30), 7)
        with patch("run_original_player.sheet_frame", return_value=Image.new("P", (24, 24), 9)):
            assets = entry_overlays(b"", dict(leader_cursors=[base]), geometry)
        self.assertEqual(len(assets["leader_cursors"]), 3)
        frame = assets["leader_cursors"][0]
        self.assertEqual(frame.size, (24, 30))
        self.assertEqual(frame.getpixel((4, 23)), 7)
        self.assertEqual(frame.getpixel((4, 24)), 9)
        self.assertEqual(base.getpixel((4, 24)), 7)
        actor["position"] = [9, 16]
        with self.assertRaisesRegex(ValueError, "occupied"):
            entry_overlays(b"", dict(leader_cursors=[base]), geometry)

    def test_supplement_turn_snapshots_are_independent(self):
        from unittest.mock import patch
        from types import SimpleNamespace
        from verify_fd2_event_checkpoints import replay, snapshot, META, UNITS
        path = self.folder()/"input.sav"
        path.write_bytes(b"example")
        initial = bytearray(0x59cb)
        initial[META:META+3] = bytes((4, 1, 7))
        initial[UNITS+64] = 1
        second = initial.copy()
        second[META] = 5
        second[UNITS+5], second[UNITS+64] = 1, 0
        lines = [b"EVENT "+json.dumps(dict(binding="stage.007.action.027",
                 before=snapshot(v), after=snapshot(v))).encode() for v in (initial, second)]
        response = SimpleNamespace(returncode=0, stdout=b"\n".join(lines))
        with patch("verify_fd2_event_checkpoints.decode_save", return_value=initial), \
                patch("verify_fd2_event_checkpoints.subprocess.run", return_value=response):
            points = replay("probe", path, [(27, 0, 255, 0), (27, 0, 0, 1)])
        self.assertEqual(points[0]["after"], snapshot(initial))
        self.assertEqual(points[1]["before"], snapshot(second))

    def test_supplement_templates_and_placement(self):
        from verify_fd2_event_gates import nearest
        occupied = {(1, 1)}
        self.assertEqual(nearest((1, 1), (3, 3), occupied), (1, 2))
        occupied.add((1, 2))
        self.assertEqual(nearest((1, 1), (3, 3), occupied), (2, 1))
        with self.assertRaises(ValueError):
            nearest((0, 0), (1, 1), {(0, 0)})

    def test_supplement_health_limits(self):
        from verify_fd2_event_hp import witnesses
        hits = [dict(hit=h, critical=c, damage=d) for h, c, d in (
            (True, False, 55), (True, False, 58), (True, True, 113), (False, False, 60))]
        self.assertEqual(witnesses(hits, 113), dict(damage=113, single=[113], two_normal=[[55, 58]]))
        self.assertFalse(witnesses(hits, 115)["two_normal"])
        self.assertFalse(witnesses(hits, 168)["two_normal"])
        self.assertFalse(witnesses(hits, 60)["single"])

    def test_supplement_portrait_overwrites_only_intersection(self):
        from unittest.mock import patch
        from PIL import Image
        import fd2_opening_oracle as oracle
        d = self.folder()
        for name in ("FDTXT.DAT", "FDOTHER.DAT", "FDFIELD.DAT"):
            (d/name).touch()
        palette = bytes(v for v in range(256) for _ in range(3))
        tile = Image.new("P", (1, 1), 100)
        tile.putpalette(palette)
        face = Image.new("P", (80, 80), 135)
        face.putpalette(palette)
        assets = dict(palette=palette, dialog_top=tile)
        with patch.object(oracle, "archive_entry", return_value=bytes(512)), \
                patch.object(oracle, "raw_ui", return_value=tile), \
                patch.object(oracle, "portraits", return_value=[face]), \
                patch.object(oracle, "fragments", return_value=[(0, [-17, 39]+[10]*15+[-1])]):
            page, = oracle.build_pages(d, assets, stage_plan=[(9, 1)])
        self.assertEqual(page["known_text_pixels"], 16*(232-15))
        frame = page["text"].convert("RGB")
        frame.paste(tile.convert("RGB"), page["border_position"])
        frame.paste(face.convert("RGB"), page["portrait_position"])
        self.assertEqual(oracle.page_match(frame, page, assets)["portrait"]["checked_pixels"], 6400)
        for pixel in ((231, 9), (232, 9), (311, 84)):
            bad = frame.copy()
            bad.putpixel(pixel, (0, 0, 0))
            self.assertIsNone(oracle.page_match(bad, page, assets))

    def test_supplement_controlled_outcomes(self):
        from fd2_stage_settlement import fixture, ROUTES, UNITS, META, STRIDE

        def setup(key):
            route = ROUTES[key]
            state = bytearray(0x59cb)
            state[META:META+3] = bytes((route.turn, route.units, route.stage))
            state[UNITS+6] = 2
            return route, state

        def apply(slot=None):
            state[-4:] = sum(state[:-4]).to_bytes(4, "little")
            return fixture(bytes(state), bytes(state), route, slot)[1]

        route, state = setup("opcode23-early-chapter6")
        with self.assertRaisesRegex(ValueError, "commander"):
            apply()
        state[UNITS+8*STRIDE+5] = 1
        state[UNITS+33*STRIDE+5:UNITS+33*STRIDE+8] = bytes((1, 0, 76))
        self.assertEqual(apply()[META+1], 34)
        route, state = setup("opcode26-25-linked-chapter7-casualty")
        ally = UNITS+43*STRIDE
        with self.assertRaisesRegex(ValueError, "flag"):
            apply()
        state[0x30b4] = 1
        with self.assertRaisesRegex(ValueError, "allied"):
            apply()
        state[ally+6:ally+9] = bytes((1, 12, 12))
        state[ally+64] = 70
        changed = apply()
        self.assertEqual((changed[ally+5], changed[ally+64], state[ally+64]), (1, 0, 70))
        with self.assertRaisesRegex(ValueError, "condition"):
            apply(50)
        route, state = setup("opcode32-chapter10")
        for raw, identity in ((50, 135), (51, 11)):
            start = UNITS+raw*STRIDE
            state[start+5:start+9] = bytes((4, 1, identity, identity))
            state[start+64] = 90
        for slot in (50, 51):
            changed = apply(slot)
            dead = UNITS+slot*STRIDE
            self.assertEqual([i for i in range(UNITS, META) if state[i] != changed[i]], [dead+5, dead+64])
            self.assertEqual((changed[dead+5], changed[dead+64]), (5, 0))
        state[UNITS+50*STRIDE+5] = 5
        with self.assertRaisesRegex(ValueError, "protected"):
            apply(51)

    def test_supplement_entry_and_restart_direction(self):
        from fd2_transition_oracle import measurement_step
        from fd2_settlement_evidence import META, restart_step
        self.assertEqual(measurement_step(6, (10, 32)), ("UP", (10, 31)))
        self.assertEqual(measurement_step(7, (14, 37)), ("UP", (14, 36)))
        self.assertEqual(measurement_step(8, (9, 33)), ("LEFT", (8, 33)))
        for data, key in (((1, 34, 6, 8, 25, 10, 31, 2, 6, 9), "RIGHT"),
                          ((1, 29, 7, 7, 31, 14, 36, 7, 5, 10), "UP"),
                          ((1, 39, 10, 15, 9, 17, 10, 2, 1, 13), "DOWN")):
            state = bytearray(0x59cb)
            state[META:META+10] = bytes(data)
            self.assertEqual(restart_step(state)[0], key)

    def test_event_cell_indexes_and_lookup_exclusion(self):
        from verify_fd2_event_cells import descriptor
        meta = bytearray(131)
        meta[51:53] = bytes((26, 0))
        meta[81:83] = bytes((64, 1))
        meta[83:89] = bytes((2, 58, 0, 1, 0x88, 0x13))
        attrs = bytes((0x00, 0, 0, 0, 0x20, 0, 0, 0))
        self.assertEqual(descriptor(0, meta, attrs)[3:], (255, 255, 255, 0))
        self.assertEqual(descriptor(1 << 16, meta, attrs)[3:], (26, 255, 255, 0))
        self.assertEqual(descriptor(16 << 16, meta, attrs)[3:], (255, 64, 255, 0))
        self.assertEqual(descriptor(1, meta, attrs)[3:], (255, 255, 2, 58))
        self.assertEqual(descriptor(1 | (1 << 16), meta, attrs)[3:], (255, 255, 1, 5000))
        for value in (17 << 16, 1 | (16 << 16)):
            with self.assertRaisesRegex(ValueError, "bounds"):
                descriptor(value, meta, attrs)

    def test_event_chest_rejects_changed_tiles_or_wait(self):
        from unittest.mock import patch
        from verify_fd2_event_chests import compare
        data = dict(binding="stage.025.action.058", before={}, after={}, leaves=[["wait_key", 0]],
                    draws=0, appended=[])
        result = dict(x=14, y=3, message=210)
        evidence = ({}, dict(inventory=[""], events=[]), data["leaves"], bytes((1, 0, 0, 255)), result)
        data["after"] = evidence[1]
        for cell, leaves in (("ff000001", data["leaves"]), ("ff000002", data["leaves"]), ("ff000001", [])):
            raw = ("EVENT "+json.dumps(dict(data, leaves=leaves))+"\nCHEST 14 3 210\nTILES "+cell).encode()
            with patch("verify_fd2_event_chests.subprocess.check_output", return_value=raw):
                if cell == "ff000001" and leaves:
                    self.assertEqual(compare("probe", "fixture", 0, evidence)["message"], 210)
                else:
                    with self.assertRaisesRegex(AssertionError, "tiles"):
                        compare("probe", "fixture", 0, evidence)

    def test_recruitment_comparison_requires_route_and_member(self):
        from unittest.mock import patch
        from verify_fd2_recruitment import compare
        route = [("roster_sync", 0), ("text", 4), ("roster_append", 18), ("next_stage", 16)]
        reply = b"STEP roster_sync 0\nSTEP text 4\nSTEP roster_append 18\nSTEP next_stage 16\nMEMBER 18\n"
        with patch("verify_fd2_recruitment.subprocess.check_output", return_value=reply):
            self.assertEqual(compare("probe", "source", (4, 18, 320), route)["appended"], 18)
            for values in ((5, 18, 320), (4, 19, 320), (4, 18, 319)):
                with self.assertRaisesRegex(AssertionError, "recruitment"):
                    compare("probe", "source", values, route)
        for altered in (reply.replace(b"MEMBER 18", b"MEMBER -1"), reply.replace(b"text 4", b"text 3")):
            with patch("verify_fd2_recruitment.subprocess.check_output", return_value=altered):
                with self.assertRaisesRegex(AssertionError, "recruitment"):
                    compare("probe", "source", (4, 18, 320), route)

    def test_ai_chest_response_checks_tail_and_whole_cell(self):
        from hashlib import sha256
        from unittest.mock import patch
        from verify_fd2_ai_chests import replay
        reply = b"AI 1 18 37 1 07 01\nTILES 0a0b0c0d"
        with patch("verify_fd2_ai_chests.subprocess.check_output", return_value=reply):
            result = replay("probe", "source", 13, 0, (18, 37))
            self.assertEqual(result["cue"], 1)
            self.assertEqual(result["position"], [18, 37])
            self.assertEqual(result["tiles"], sha256(bytes((13, 12, 11, 10))).hexdigest())
            with self.assertRaisesRegex(AssertionError, "common tail"):
                replay("probe", "source", 13, 4, (18, 37))

    def test_event_entry_optional_inventory_byte(self):
        from fd2_stage_settlement import classify_entry, UNITS, STRIDE
        meta = bytearray(131+26*60)
        meta[:3] = bytes((9, 11, 60))
        for i in range(42, 60):
            meta[152+26*i] = 255
        meta[136+26*39] = 255
        offset = UNITS+50*STRIDE+13
        rows = [[hex(pos), 142, 0] for pos in (offset, offset+1, offset-STRIDE)]
        rows.append([hex(offset), 0, 142])
        self.assertEqual(classify_entry(rows, 9, meta), dict(unwritten=1, unresolved=3))
        self.assertEqual(classify_entry(rows, 9), dict(unresolved=4))
        meta[152] = 255
        with self.assertRaisesRegex(ValueError, "template count"):
            classify_entry(rows, 9, meta)

    def test_event_defeat_no_hotel_or_unscheduled_confirmation(self):
        from fd2_stage_settlement import StageVictory
        oracle = StageVictory.__new__(StageVictory)
        oracle.identity = dict(defeat_slot=51)
        self.assertEqual(list(oracle.steps())[-4:], [
            ("armed", None), ("defeat", "ESC"), ("game-over", None), ("return-title", None)])

    def test_midgame_deployment_and_portraits(self):
        from fd2_opening_oracle import portrait_identities
        from fd2_transition_oracle import STRIDE, deployment_slots, entry_fragments

        def record(text, unit, hidden=0):
            return (bytes(5)+bytes([hidden, 2, unit, text])).ljust(STRIDE, b"\0")

        active = [record(0, 50), record(0, 0, 1), record(5, 7, 1), record(5, 8, 1), record(0, 1)]
        self.assertEqual(portrait_identities(active, [record(5, 3), record(13, 21)]), {0: 50, 5: 8, 13: 21})
        roster = b"".join(record(i, i) for i in range(17))
        state = dict(stage=12, count=15, roster=roster)
        self.assertEqual(deployment_slots(state), [*range(6), None, *range(6, 14)])
        state.update(stage=14, count=16)
        self.assertEqual(deployment_slots(state), list(range(16)))
        self.assertEqual(entry_fragments(state), [0, 1, 2])
        state.update(count=15, roster=roster[:12*STRIDE]+roster[13*STRIDE:16*STRIDE]+record(12, 12))
        self.assertEqual(deployment_slots(state), [*range(15), None])
        self.assertEqual(entry_fragments(state), [3, 4, 5])
        state.update(stage=15, count=17, roster=roster)
        self.assertEqual(deployment_slots(state), list(range(16)))
        with self.assertRaises(ValueError):
            deployment_slots(dict(state, count=31))

    def test_midgame_absent_member_preserves_source(self):
        from fd2_stage_settlement import META, ROUTES, STRIDE, UNITS, fixture, omit_member12
        state = bytearray(0x59cb)
        state[META:META+10] = bytes((1, 67, 13, 25, 28, 31, 33, 6, 5, 16))
        for i in range(16):
            for start in (0x8a3, UNITS):
                pos = start+i*STRIDE
                state[pos+6:pos+9] = bytes([2, i or 50, i])
        state[-4:] = sum(state[:-4]).to_bytes(4, "little")
        before = bytes(state)
        _, changed = fixture(state, state, ROUTES["stage13-entry-absent"])
        self.assertEqual(state, before)
        self.assertEqual(changed[META+9], 15)
        for start in (0x8a3, UNITS):
            self.assertEqual(changed[start+8:start+15*STRIDE:STRIDE], bytes([*range(12), 13, 14, 15]))
        self.assertEqual(changed[0x8a3+15*STRIDE:UNITS], state[0x8a3+15*STRIDE:UNITS])
        self.assertEqual(changed[UNITS+15*STRIDE:UNITS+16*STRIDE], bytes(5)+b"\1"+bytes(74))
        state[UNITS+12*STRIDE+8] = 13
        with self.assertRaisesRegex(ValueError, "deployment"):
            omit_member12(state)
        with self.assertRaisesRegex(ValueError, "deployment"):
            omit_member12(bytearray(changed))

    def test_midgame_double_defeat_story_and_protected_slots(self):
        from fd2_stage_settlement import META, ROUTES, STRIDE, UNITS, StageVictory, fixture
        state = bytearray(0x59cb)
        state[META:META+10] = bytes([10, 72, 12, 0, 11, 3, 15, 3, 4, 15])
        state[UNITS+5:UNITS+9] = bytes((0, 2, 50, 0))
        people = set(range(15, 27))
        for i in people | {59}:
            pos = UNITS+i*STRIDE
            identity = 3 if i == 59 else 72
            state[pos+5:pos+9] = bytes((4, 1, identity, identity))
            state[pos+64] = 80
        route = ROUTES["opcode7-chapter13"]
        state[-4:] = sum(state[:-4]).to_bytes(4, "little")
        for slot, expected in ((15, people), (59, {59}), ("15+59", people | {59})):
            _, modified = fixture(state, state, route, slot)
            self.assertEqual({i for i in range(72) if modified[UNITS+i*STRIDE+5] & 1}, expected)
            for i in people | {59}:
                self.assertEqual(modified[UNITS+i*STRIDE+64], 0 if i in expected else 80)
        with self.assertRaisesRegex(ValueError, "defeat condition"):
            fixture(state, state, route, 14)
        state[UNITS+59*STRIDE+7] = 4
        state[-4:] = sum(state[:-4]).to_bytes(4, "little")
        with self.assertRaisesRegex(ValueError, "protected"):
            fixture(state, state, route, 15)
        oracle = StageVictory.__new__(StageVictory)
        oracle.identity = dict(defeat_slot="15+59", defeat_fragments=[10, 2, 2])
        self.assertEqual(list(oracle.steps())[-7:], [
            ("armed", None), ("story-00", "ESC"), ("story-01", "ENTER"), ("story-02", "ENTER"),
            ("defeat", "ENTER"), ("game-over", None), ("return-title", None)])

    def test_midgame_entry_and_reload(self):
        from fd2_settlement_evidence import restart_focus, restart_step
        from fd2_transition_oracle import META, measurement_step
        for fields, origin, direction, second in (
                ((1, 59, 12, 0, 13, 3, 16, 3, 3, 15), (3, 15), "DOWN", ("DOWN", (76, 100))),
                ((1, 67, 13, 25, 28, 31, 33, 6, 5, 16), (32, 33), "LEFT", ("LEFT", (124, 124))),
                ((1, 74, 14, 27, 39, 38, 44, 11, 5, 15), (38, 45), "UP", ("UP", (268, 100))),
                ((1, 74, 14, 30, 39, 38, 44, 8, 5, 16), (38, 45), "UP", ("UP", (196, 100))),
                ((1, 76, 15, 9, 2, 11, 7, 2, 5, 17), (12, 7), "LEFT", ("UP", (52, 100)))):
            state = bytearray(0x59cb)
            state[META:META+10] = bytes(fields)
            self.assertEqual(measurement_step(fields[2], origin), (direction, fields[5:7]))
            self.assertEqual(restart_step(state), second)
            state[META+9] += 1
            with self.assertRaisesRegex(AssertionError, "unverified"):
                restart_focus(state)

    def test_cache_class_for_empty_deployment_and_load(self):
        from fd2_transition_oracle import META, STRIDE, entry_cache_classes
        from run_original_load import UNITS, active_load_cache_classes
        active = bytearray(0x59cb)
        ids = [50, *range(1, 15), 0, 119, 81, 119]
        state = dict(stage=14, count=15, roster=bytes(15*STRIDE))
        actors = [dict(unit_id=i) for i in ids]
        active[META+1] = len(ids)
        active[UNITS+7:UNITS+len(ids)*STRIDE:STRIDE] = bytes(ids)
        active[UNITS+15*STRIDE+5] = 1
        self.assertEqual(entry_cache_classes(state, actors), (*range(15), 0, 15, 16, 15))
        self.assertEqual(active_load_cache_classes(active), (*range(18), 16))
        state.update(count=16, roster=bytes(16*STRIDE))
        self.assertEqual(entry_cache_classes(state, actors), (*range(18), 16))

    def test_pair_rejects_altered_defeat(self):
        from fd2_stage_settlement import paired_defeat, sha
        root = self.folder()
        pair = root/"pair.json"
        key = "opcode7-chapter13"
        common = dict(case=key, manifest="a"*64, source_sha256="b"*64, stage=12)
        parents = {key: dict(common, fixture_sha256="c"*64)}
        digest = "d"*64
        source = dict(common, fixture_sha256=digest, defeat_slot="15+59", defeat_fragments=[10, 2, 2])
        record = dict(source=source, same_result=True, differences={},
                      frames=dict(paired=12, different=[], original_only=[], sdl_only=[]))
        names = ("title", "continue-selected", "restored", "focused", "selected", "armed", "story-00",
                 "story-01", "story-02", "defeat", "game-over", "return-title")
        for kind in ("original", "sdl"):
            directory = root/kind
            directory.mkdir()
            path = directory/"report.json"
            state = dict(kind=kind, source=source, collected=True, original_unchanged=True,
                         processes=[dict(cleaned=True, forced_cleanup=False, exit_code=0)],
                         exe_sha256=kind, pre_start_save=digest, measured_save_sha256=digest,
                         checkpoints=[dict(name=v) for v in names])
            path.write_text(json.dumps(state), encoding="utf8")
            record[kind] = dict(directory=str(directory), result="defeat_return_title", checkpoints=12,
                                defeat_slot="15+59", report_sha256=sha(path), save_sha256=digest)
        pair.write_text(json.dumps(record), encoding="utf8")
        self.assertEqual(paired_defeat(pair, parents)["pages"], [10, 2, 2])
        for change in (dict(defeat_fragments=[2, 2, 10]), dict(stage=14), dict(manifest="e"*64)):
            pair.write_text(json.dumps(dict(record, source=dict(source, **change))), encoding="utf8")
            with self.assertRaises(ValueError):
                paired_defeat(pair, parents)
        for change in (dict(measured_save_sha256="e"*64), dict(checkpoints=list(reversed(state["checkpoints"]))),
                       dict(processes=[dict(cleaned=False, forced_cleanup=False, exit_code=0)])):
            path.write_text(json.dumps(dict(state, **change)), encoding="utf8")
            record["sdl"]["report_sha256"] = sha(path)
            pair.write_text(json.dumps(record), encoding="utf8")
            with self.assertRaises(ValueError):
                paired_defeat(pair, parents)

    def test_over_capacity_selects_exactly_fifteen_then_confirms(self):
        from run_original_transition import reference_keys, reference_protocol
        from fd2_transition_oracle import selection_templates
        state = dict(stage=15, count=16)
        self.assertEqual(selection_templates(None, None, state), [])
        with self.assertRaisesRegex(ValueError, "deployment choice"):
            selection_templates(None, None, dict(state, count=18))
        prepared = dict(direct=True, selection=[dict(key="ENTER")]*15, state=dict(state, count=17),
                        pages=[dict(fragment=0)]*21)
        protocol = reference_protocol(prepared)
        keys = reference_keys(21, True, 15, prepared["selection"])
        self.assertEqual(len(keys), len(protocol))
        self.assertEqual([p["selected"] for p in protocol if p["kind"] == "deployment_selection"], list(range(15)))
        self.assertEqual(protocol[21]["fragment"], 658)
        self.assertEqual(protocol[22]["name"], "entry-wait-00-fragment0")
        self.assertEqual(keys[6:22], ["ENTER"]*16)
        self.assertEqual(len(keys)-len(reference_keys(21, True, 15)), 16)

    def test_transition_resamples_only_known_scaling_failure(self):
        from unittest.mock import Mock, patch
        from run_original_comparison import Capture
        from PIL import Image
        cap = Capture.__new__(Capture)
        cap.key = Mock()
        frame = Image.new("RGB", (320, 200))
        bad = AssertionError("non-uniform integer scaling at window-123-current.bmp")
        cap.frame = Mock(side_effect=[bad, frame])
        with patch("run_original_comparison.time.sleep"), patch("run_original_comparison.require_content"):
            self.assertEqual(cap.wait(frame, blank_transition=True).size, frame.size)
        self.assertEqual(cap.frame.call_count, 2)
        cap.key.assert_not_called()
        for failure, kwargs in [(bad, {}), (bad, dict(startup=True, blank_transition=True)),
                                (AssertionError("unexpected pixels"), dict(blank_transition=True))]:
            cap.frame = Mock(side_effect=failure)
            with self.assertRaises(AssertionError):
                cap.wait(frame, **kwargs)
            cap.frame.assert_called_once()

    def test_required_members_and_reserve_order(self):
        from fd2_transition_oracle import deployment_keys, deployed_state, initial_spec, ROSTER_SIZE, STRIDE
        from run_original_transition import reference_keys
        for stage, count, member, raw in [(16, 18, 18, 17), (18, 21, 16, 18), (20, 24, 21, 19)]:
            table = bytearray([0xca])*ROSTER_SIZE
            for i in range(count):
                table[i*STRIDE+8] = member if i == raw else 50+i
            state = dict(stage=stage, count=count, roster=bytes(table))
            keys = deployment_keys(state)
            self.assertEqual(keys, ["ENTER"]*14 + ["RIGHT"]*(raw-15) + ["ENTER"])
            self.assertEqual(reference_keys(1, True, stage, [dict(key=k) for k in keys])[7:7+raw], keys)
            ordered = deployed_state(state, keys)["roster"]
            ids = list(table[8:count*STRIDE:STRIDE])
            moved = ids.pop(raw)
            ids.insert(1 if stage == 20 else 15, moved)
            self.assertEqual(list(ordered[8:count*STRIDE:STRIDE]), ids)
            self.assertEqual(ordered[count*STRIDE:], table[count*STRIDE:])
            self.assertEqual(state["roster"], table)
            with self.assertRaises(ValueError):
                deployed_state(state, ["ENTER"]*15)
            table[raw*STRIDE+8] = 99
            if stage == 16:
                self.assertEqual(initial_spec(state).npcs, 36)
                absent = dict(state, roster=bytes(table), count=17)
                self.assertEqual(initial_spec(absent).groups, (0, 1))
                self.assertEqual(initial_spec(absent).npcs, 37)
                self.assertEqual(deployment_keys(absent), ["ENTER"]*15)
            else:
                with self.assertRaisesRegex(ValueError, "companion"):
                    deployment_keys(dict(state, roster=bytes(table)))

    def test_commander_and_protected_slots(self):
        from fd2_stage_settlement import META, ROUTES, STRIDE, UNITS, fixture

        def initial(name):
            route = ROUTES[name]
            state = bytearray(0x59cb)
            state[META:META+3] = bytes([1, route.units, route.stage])
            state[UNITS+5:UNITS+9] = bytes((0, 2, 50, 0))
            return state

        def actor(state, raw, side, identity):
            start = UNITS+raw*STRIDE
            state[start+5:start+9] = bytes((0, side, identity, identity))
            state[start+64] = 90

        def project(state, name, hidden, slot=None, **kwargs):
            state[-4:] = sum(state[:-4]).to_bytes(4, "little")
            before = bytes(state)
            _, changed = fixture(state, state, ROUTES[name], slot, **kwargs)
            self.assertEqual(bytes(state), before)
            self.assertEqual({r for r in range(changed[META+1]) if changed[UNITS+STRIDE*r+5]&1}, hidden)
            self.assertEqual(sum(changed[:-4]), int.from_bytes(changed[-4:], "little"))
            return changed

        name = "stage16-absent"
        state = initial(name)
        actor(state, 52, 2, 18)
        project(state, name, {52}, 52)
        state[META+9] = 2
        state[0x8a3+STRIDE+8] = 18
        with self.assertRaisesRegex(ValueError, "stage 16"):
            project(state, name, {52}, 52)
        name = "stage17-entry"
        state = initial(name)
        for i, identity in ((16, 21), (17, 7)):
            actor(state, i, 1, identity)
        actor(state, 52, 0, 85)
        project(state, name, {52})
        for i in (16, 17):
            project(state, name, {i}, i)
        name = "stage18-entry"
        state = initial(name)
        state[META+9] = 21
        gift = bytearray(state)
        gift[META:META+2] = bytes((7, 65))
        gift[META+9] = 22
        actor(gift, 64, 2, 27)
        record = UNITS+64*STRIDE
        gift[record:record+2] = bytes((3, 39))
        gift[0x8a3+21*STRIDE:0x8a3+22*STRIDE] = gift[record:record+STRIDE]
        late = project(state, name, {64}, 64, arrival=gift)
        self.assertEqual(late[META:META+3], bytes((7, 65, 18)))
        self.assertEqual(late[0x8a3+21*STRIDE+8], 27)
        with self.assertRaisesRegex(ValueError, "party"):
            project(state, name, {64}, 64)
        gift[record+8] = 26
        with self.assertRaisesRegex(ValueError, "member 27"):
            project(state, name, {64}, 64, arrival=gift)
        name = "stage19-early"
        state = initial(name)
        actor(state, 52, 2, 25)
        for i in range(53, 61):
            actor(state, i, 1, 72)
        project(state, name, {52}, 52)
        project(state, name, set(range(53, 61)), 53)
        enemies = set(range(36, 52)) | set(range(61, 83))
        self.assertEqual(project(state, name, enemies)[META], 15)
        self.assertEqual(project(state, "stage19-late", enemies)[META], 16)

    def test_entry_shared_position_chooses_last_nearest_cell(self):
        from fd2_transition_oracle import nearest
        point, size = (18, 30), (40, 40)
        self.assertEqual(nearest(point, size, set()), point)
        self.assertEqual(nearest(point, size, {point}), (18, 31))
        self.assertEqual(nearest(point, size, {point, (18, 31)}), (19, 30))
        self.assertEqual(nearest((0, 0), (1, 2), {(0, 0)}), (0, 1))
        with self.assertRaises(ValueError):
            nearest((0, 0), (1, 1), {(0, 0)})

    def test_later_measurement_and_leader_crossing(self):
        from fd2_settlement_evidence import META, UNITS, restart_step
        from fd2_transition_oracle import measurement_step
        for stage, key in [(16, "UP"), (17, "RIGHT"), (18, "RIGHT"), (19, "LEFT"), (20, "LEFT")]:
            self.assertEqual(measurement_step(stage, (5, 5))[0], key)
        state = bytearray(0x59cb)
        state[META:META+10] = bytes((1, 83, 19, 21, 31, 29, 35, 8, 4, 22))
        with self.assertRaisesRegex(ValueError, "leader"):
            restart_step(state)
        state[UNITS:UNITS+2] = bytes((30, 35))
        self.assertEqual(restart_step(state), ("RIGHT", (244, 100)))

    def test_selection_delta_preserves_unexplained_pixels(self):
        from PIL import Image
        from fd2_stage_settlement import selection_delta
        left = Image.new("RGB", (3, 1))
        right = left.copy()
        blank = Image.new("P", (3, 1))
        phase = blank.copy()
        phase.putpixel((1, 0), 3)
        self.assertEqual(selection_delta(left, right, blank, phase), (0, 0))
        right.putpixel((1, 0), (255, 0, 0))
        self.assertEqual(selection_delta(left, right, blank, phase), (1, 0))
        right.putpixel((2, 0), (0, 0, 1))
        self.assertEqual(selection_delta(left, right, blank, phase), (2, 1))
        self.assertEqual(selection_delta(left, right, phase, phase), (2, 2))
        with self.assertRaises(ValueError):
            selection_delta(left, right, blank, right)

    def test_items20_vectors_cover_prefix_boundary(self):
        from verify_fd2_event_gates import gate20_vectors, STRIDE
        state = bytes([33])*75*STRIDE
        vectors = list(gate20_vectors(state))
        self.assertEqual(len(vectors), 8)
        for name, changed, expected in vectors:
            pairs = {(raw, changed[i+1]) for raw in range(16)
                     for i in range(raw*STRIDE+10, raw*STRIDE+26, 2)
                     if not changed[i] & 128 and 209 <= changed[i+1] <= 214}
            self.assertEqual(expected, 7 if len(pairs) == 6 else 6, name)
            self.assertEqual(changed[17*STRIDE:], state[17*STRIDE:])
            if name == "outside":
                self.assertEqual(changed[16*STRIDE+11], 214)
            if name == "full_leader":
                self.assertEqual(changed[10:26:2], bytes(8))

    def test_stage20_replaces_preexisting_reward_without_overwriting_gear(self):
        from fd2_stage_settlement import (META, STRIDE, UNITS, ROUTES, fixture, quest_items,
                                          stage20_materials)
        for count, name in ((5, "stage20-five"), (6, "stage20-six")):
            state = bytearray(0x59cb)
            state[META:META+3] = bytes((1, 75, 20))
            state[META+9] = count+18
            for i in range(75):
                pos = UNITS+i*STRIDE
                identity = {3: 24, 16: 24, 17: 23}.get(i, i)
                state[pos+6:pos+9] = bytes((2 if i < 18 else 0, identity or 50, identity))
                state[pos+10:pos+26] = bytes((64, 55))+bytes((128, 95))*7
                state[pos+64] = 90
            state[UNITS+10:UNITS+12] = bytes((0, 100))
            state[0x8a3:0x8a3+16*STRIDE] = state[UNITS:UNITS+16*STRIDE]
            state[-4:] = sum(state[:-4]).to_bytes(4, "little")
            before = bytes(state)
            _, changed = fixture(state, state, ROUTES[name])
            expected = list(zip((0, 1, 2, 4, 5, 6), range(209, 209+count)))
            for base, size in ((0x8a3, count+18), (UNITS, 75)):
                self.assertEqual(quest_items(changed[base:], size), expected)
                for raw in range(1, 16):
                    slot = base+raw*STRIDE+10
                    self.assertEqual(changed[slot:slot+2], bytes((64, 55)))
            self.assertEqual(state, before)
            for raw in (16, 17):
                _, defeat = fixture(state, state, ROUTES[name], raw)
                self.assertEqual(quest_items(defeat[UNITS:], 75), [(0, 100)])
                self.assertTrue(defeat[UNITS+raw*STRIDE+5] & 1)
            for base in (UNITS, 0x8a3):
                pos = base+5*STRIDE+10
                state[pos:pos+16] = bytes((64, 55))*8
            full = bytes(state)
            with self.assertRaisesRegex(ValueError, "no free item"):
                stage20_materials(state, count)
            self.assertEqual(state, full)

    def test_stage20_unique_chain_preserves_late_recruit(self):
        from fd2_stage_settlement import META, STRIDE, UNITS, omit_member24, check_late_items
        for n in (23, 24):
            data = bytearray(0x59cb)
            data[META:META+3] = bytes((1, 75, 20))
            data[META+9] = n
            ids = [0, 21, 9, 24, 4, 30] + list(range(40, 40+n-6))
            for i, member in enumerate(ids):
                slot = 0x8a3+i*STRIDE
                data[slot+8] = member
                if i in (0, 1, 2, 4, 5):
                    data[slot+11] = 209+i-int(i > 3)
            data[UNITS:UNITS+16*STRIDE] = data[0x8a3:0x8a3+16*STRIDE]
            data[UNITS+16*STRIDE+8] = 24
            original = bytes(data)
            omit_member24(data)
            self.assertEqual(data[META+9], n-1)
            self.assertEqual(list(data[0x8a3+8:0x8a3+(n-1)*STRIDE:STRIDE]), ids[:3]+ids[4:])
            self.assertEqual(data[UNITS+15*STRIDE+5], 1)
            self.assertEqual(data[UNITS+16*STRIDE:META+9], original[UNITS+16*STRIDE:META+9])
            self.assertEqual(data[META+10:], original[META+10:])
            self.assertEqual(data[0x8a3+(n-1)*STRIDE:UNITS], original[0x8a3+(n-1)*STRIDE:UNITS])
            check_late_items(data[0x8a3:], n-1, False)
            check_late_items(data[UNITS:], 16, False)
            with self.assertRaisesRegex(ValueError, "duplicate"):
                omit_member24(data)
            data[UNITS+8] = 7
            with self.assertRaisesRegex(ValueError, "recipient"):
                check_late_items(data[UNITS:], 16, False)
        hero = bytearray(STRIDE)
        hero[11] = 100
        check_late_items(hero, 1, True)
        hero[13] = 100
        with self.assertRaisesRegex(ValueError, "recipient"):
            check_late_items(hero, 1, True)

    def test_required_deployment_after_stage20(self):
        from fd2_transition_oracle import deployment_keys, deployed_state, ROSTER_SIZE, STRIDE
        for stage, n, raw in [(21, 24, 22), (21, 25, 23), (22, 26, 1), (25, 27, 26), (25, 29, 28)]:
            roster = bytearray([0xbf])*ROSTER_SIZE
            ids = list(range(40, 40+n))
            ids[3] = 9
            ids[raw] = 29 if stage == 25 else 24
            for i, member in enumerate(ids):
                roster[i*STRIDE+7:i*STRIDE+9] = bytes((member, member))
            state = dict(stage=stage, count=n, roster=roster)
            keys = deployment_keys(state)
            self.assertEqual(keys, ["ENTER"]*14 + ["RIGHT"]*max(0, raw-15)+["ENTER"])
            after = deployed_state(state, keys)["roster"]
            placed = [ids[raw], 9] if stage == 25 else [24]
            self.assertEqual(list(after[8:n*STRIDE:STRIDE]), [ids[0]]+placed+[i for i in ids[1:] if i not in placed])
            self.assertEqual(after[n*STRIDE:], roster[n*STRIDE:])
            roster[7] = roster[STRIDE+7]
            with self.assertRaisesRegex(ValueError, "duplicate"):
                deployment_keys(state)
            if stage == 25:
                roster[7] = ids[0]
                roster[3*STRIDE+8] = 33
                with self.assertRaisesRegex(ValueError, "second mandatory"):
                    deployment_keys(state)

    def test_direct_save_and_entry_protocol(self):
        from fd2_settlement_evidence import Settlement
        from fd2_transition_oracle import measurement_step
        from run_original_transition import reference_protocol, reference_keys
        for stage in (21, 22, 23, 24, 25):
            selection = [dict(key="ENTER")]*15
            prepared = dict(direct=True, state=dict(stage=stage), pages=[dict(fragment=0)], selection=selection)
            names = [row["name"] for row in reference_protocol(prepared)]
            keys = reference_keys(1, True, stage, selection)
            self.assertEqual(len(keys), len(names))
            if stage in (22, 23, 24):
                self.assertFalse(any(name.startswith(("hotel-", "town-", "deploy-")) for name in names))
                self.assertEqual(keys[:3], ["DOWN", "ENTER", "ENTER"])
                self.assertEqual(keys[3:names.index("entry-select-00")+1],
                                 ["ESC"] if stage == 23 else ["RIGHT", "ENTER"])
                self.assertEqual("direct-save-no" in names, stage != 23)
                settlement = Settlement.__new__(Settlement)
                settlement.pages, settlement.ui = [0], dict(stage=stage)
                self.assertEqual(list(settlement.after_first_page()),
                                 [("direct-save", "ENTER"), ("picker", "ENTER"), ("saved", "ENTER")])
            else:
                self.assertIn("deploy-final-yes", names)
                self.assertNotIn("direct-save-yes", names)
            self.assertEqual("entry-through-ally" in names, stage == 21)
            if stage == 21:
                self.assertEqual(keys[-7:-5], ["UP", "UP"])
                self.assertEqual(measurement_step(stage, (22, 32)), ("UP", (22, 30)))

    def test_direct_save_410_uses_its_own_origin(self):
        from unittest.mock import patch
        from fd2_transition_oracle import direct_save_notice
        # 26152 传给文字渲染器的目的地址为 693540。与 513、658 的起点相差 5。
        y, x = divmod(693540-0xa0000, 320)
        with patch("fd2_transition_oracle.notice_resources") as build:
            direct_save_notice("original", "assets")
            build.assert_called_once_with("original", "assets", 410, portrait=75, origin=(x, y))

    def test_late_arrivals_exclude_unrelated_records(self):
        from fd2_stage_settlement import META, STRIDE, UNITS, add_late_group
        for stage, first, end, turn in ((21, 66, 73, 5), (24, 62, 70, 7)):
            data, extra = bytearray(0x59cb), bytearray(0x59cb)
            data[META:META+3] = bytes((1, first, stage))
            data[META+9] = 24 if stage == 21 else 25
            extra[META:META+3] = bytes((turn, end, stage))
            extra[META+9] = 22
            start = 0x8a3+21*STRIDE
            extra[start+5:start+9] = bytes((0, 2, 20, 20))
            extra[0x8a3+8] = 92
            for raw in range(first, end):
                base = UNITS+raw*STRIDE
                extra[base], extra[base+64] = raw, 1
                extra[base+5:base+9] = bytes((0, 1, 73, 73) if stage == 24 else
                                             (0, 2, 20, 20) if raw == 72 else (4, 0, 108, 108))
            before = bytes(data)
            add_late_group(data, extra, stage)
            self.assertEqual(data[META:META+3], extra[META:META+3])
            self.assertEqual(data[META+9], 25)
            self.assertEqual(data[0x8a3+8], 0)
            self.assertEqual(data[0x8a3+24*STRIDE+8], 20 if stage == 21 else 0)
            self.assertEqual(data[UNITS:UNITS+first*STRIDE], before[UNITS:UNITS+first*STRIDE])
            self.assertEqual(data[UNITS+first*STRIDE:UNITS+end*STRIDE], extra[UNITS+first*STRIDE:UNITS+end*STRIDE])
            extra[UNITS+first*STRIDE] = 0
            with self.assertRaisesRegex(ValueError, "occupied"):
                add_late_group(bytearray(before), extra, stage)
            extra[0x83] = 1
            with self.assertRaisesRegex(ValueError, "checkpoint"):
                add_late_group(bytearray(before), extra, stage)

    def test_middle_waves_require_original_schedule_and_no_skipped_action(self):
        from unittest.mock import patch
        import verify_fd2_event_gates as gates
        metadata = bytearray(131)
        metadata[:9] = bytes((20, 16, 0, 4, 47, 0, 6, 47, 0))
        source = bytearray(0x59cb)
        source[:len(metadata)] = metadata
        source[gates.META:gates.META+3] = bytes((4, 79, 20))
        grid = bytes((41, 0, 40, 0))
        with (patch.object(gates, "decode_save", return_value=source),
              patch.object(gates, "archive_entry", side_effect=[grid, metadata, b""]*2),
              patch.object(gates, "replay") as replay):
            source[9:12] = bytes((5, 48, 0))
            with self.assertRaisesRegex(ValueError, "changed turn schedule"):
                gates.middle_waves(None, None, None, None, 20)
            metadata[9:12] = source[9:12]
            with self.assertRaisesRegex(ValueError, "consecutive scheduled"):
                gates.middle_waves(None, None, None, None, 20)
            replay.assert_not_called()

    def test_stage_replay_only_inherits_validated_inputs(self):
        from unittest.mock import patch
        with patch.object(sys, "path", [str(ROOT/"tests/platform/windows"), *sys.path]):
            from fd2_stage_replay import checked_runs_root, route_options
        root = self.folder()
        base = root/"build/test-artifacts"
        ref = base/"dosbox-reference/fd2/early-stages"
        runs = base/"runs"
        slot = ref/"settle-stage22-six-01"
        directory = ref/"entry-stage22-six-01"
        for d in (slot, directory, runs/"parent", root/"original_game"):
            d.mkdir(parents=True)
        self.assertEqual(checked_runs_root(root), runs.resolve())
        image = root/"relocated.bin"
        image.touch()
        argv = ["fd2_settlement_window.py", "--archive-case", "stage22-six",
                "--source", "build/test-artifacts/runs/parent", "--hotel", str(slot),
                "--driver", "ignored.exe", "--image", "deleted.bin", "--dosbox", "dosbox.exe",
                "--bootstrap", "old.conf", "--output", "ignored"]
        record = dict(kind="original", collected=True, original_unchanged=True, argv=argv)

        def write(**changes):
            (directory/"report.json").write_text(json.dumps(dict(record, **changes)), encoding="utf-8")
        write()
        self.assertEqual(route_options(directory, image, root=root),
                         ["--archive-case", "stage22-six", "--source", str((runs/"parent").resolve()),
                          "--hotel", str(slot.resolve()), "--image", str(image.resolve())])
        with self.assertRaisesRegex(ValueError, "LE image"):
            route_options(directory, root=root)
        for args in (argv+["--source", "other"], argv+["--game", "other.exe"],
                     [s if s != "stage22-six" else "stage22-five" for s in argv],
                     [s if s != str(slot) else "original_game" for s in argv]):
            write(argv=args)
            with self.assertRaises(ValueError):
                route_options(directory, image, root=root)
        write(collected=False)
        with self.assertRaisesRegex(ValueError, "complete"):
            route_options(directory, image, root=root)

    def test_leader_defeat_preserves_other_units_and_selects_first_ally(self):
        from fd2_stage_settlement import fixture, ROUTES, UNITS, STRIDE, META, LEADER_DEFEATS
        self.assertEqual({route.stage for route in LEADER_DEFEATS}, {2, 3, 4, 5, 6, 7, 8, 10, 13, 23})
        route = ROUTES["opcode11-chapter4"]
        source = bytearray(0x59cb)
        source[META:META+3] = bytes((route.turn, route.units, route.stage))
        source[UNITS+6] = 2
        source[UNITS+64:UNITS+66] = (300).to_bytes(2, "little")
        ally = UNITS+STRIDE
        source[ally:ally+2] = bytes((8, 9))
        source[ally+5:ally+9] = bytes((0, 2, 9, 9))
        source[ally+64] = 7
        source[ally+STRIDE+64] = 31

        def seal(data):
            return bytes(data[:-4])+sum(data[:-4]).to_bytes(4, "little")

        before = seal(source)
        expected = bytearray(before)
        expected[UNITS+5] = 1
        expected[UNITS+64:UNITS+66] = bytes(2)
        expected[META+3:META+9] = bytes((2, 5, 8, 10, 6, 5))
        encoded, plain = fixture(before, before, route, 0)
        self.assertEqual(plain, seal(expected))
        self.assertEqual(encoded, plain)
        for index in (ally, ally+5, ally+6, ally+7, ally+8, ally+64):
            invalid = bytearray(before)
            invalid[index] ^= 7
            with self.assertRaisesRegex(ValueError, "next selectable ally"):
                fixture(seal(invalid), before, route, 0)
        with self.assertRaisesRegex(ValueError, "unverified leader defeat"):
            fixture(before, before, route._replace(probe=(1, 3)), 0)

    def test_legacy_defeat_recording_requires_source_stage_and_slot(self):
        from unittest.mock import patch
        with patch.object(sys, "path", [str(ROOT/"tests/platform/windows"), *sys.path]):
            from fd2_stage_replay import route_options
        root = self.folder()
        base = root/"build/test-artifacts/dosbox-reference/fd2"
        archive = base/"stage-opcodes/opcode32-chapter10"
        ref = base/"early-stages/defeat-slot50-01"
        for directory in (archive, ref):
            directory.mkdir(parents=True)
        argv = ["fd2_settlement_window.py", "--archive-case", archive.name, "--defeat-slot", "50",
                "--source", str(archive), "--driver", "ignored.exe", "--dosbox", "dosbox.exe",
                "--bootstrap", "old.conf", "--output", "ignored"]
        source = dict(stage=9, case=archive.name, defeat_slot=50)

        def route(src, extra=()):
            record = dict(kind="original", collected=True, original_unchanged=True, argv=argv+list(extra), source=src)
            (ref/"report.json").write_text(json.dumps(record), encoding="utf-8")
            return route_options(ref, root=root)

        self.assertEqual(route(source), ["--archive-case", archive.name, "--source", str(archive.resolve()),
                                         "--defeat-slot", "50"])
        for src in (None, dict(source, stage=11), dict(source, defeat_slot=51), dict(source, case="stage14-entry")):
            with self.assertRaisesRegex(ValueError, "unrelated defeat condition"):
                route(src)
        with self.assertRaisesRegex(ValueError, "unrelated defeat condition"):
            route(source, ["--hotel", str(archive), "--image", "other.bin"])

    def test_stage25_waves_stop_before_an_extra_trigger(self):
        from unittest.mock import patch
        import verify_fd2_event_gates as gates
        scheduled = (2, 4, 6, 8, 10, 12, 15, 16, 17)
        table = bytearray(131)
        for i, turn in enumerate(scheduled, 1):
            table[3*i:3*i+3] = bytes((turn, 57, 0))
        state = bytearray(0x59cb)
        state[:len(table)] = table
        state[gates.META:gates.META+3] = bytes((3, 60, 25))
        with (patch.object(gates, "decode_save", return_value=state),
              patch.object(gates, "archive_entry", side_effect=[bytes((31, 0, 47, 0)), table, b""]*2),
              patch.object(gates, "replay", side_effect=RuntimeError("stop at dispatch")) as send):
            with self.assertRaisesRegex(RuntimeError, "dispatch"):
                gates.middle_waves(None, None, None, None, 25)
            send.assert_called_once_with(None, None, [(57, 0, 255, n) for n in (1, 2, 2, 2, 2, 3, 1, 1)])
            state[30:33] = table[30:33] = bytes((14, 57, 1))
            with self.assertRaisesRegex(ValueError, "consecutive scheduled"):
                gates.middle_waves(None, None, None, None, 25)
            self.assertEqual(send.call_count, 1)

    def test_handoffs_pin_each_candidate(self):
        from fd2_stage_settlement import candidate_inventory, sha
        with tempfile.TemporaryDirectory() as tmp:
            old, new = Path(tmp)/"a", Path(tmp)/"b"
            old.write_bytes(b"first")
            new.write_bytes(b"second")
            entry = dict(case="stage16-absent", candidate=sha(new), original="fd2", phase="entry")
            defeat = dict(case="stage16-absent", candidate=sha(old), original="fd2", slot=52)
            with self.assertRaisesRegex(ValueError, "different programs"):
                candidate_inventory([entry], [defeat], None)
            with self.assertRaisesRegex(ValueError, "different original"):
                candidate_inventory([entry], [dict(defeat, original="other")], [old, new])
            with self.assertRaisesRegex(ValueError, "within a handoff"):
                candidate_inventory([entry, dict(entry, phase="restart", candidate=sha(old))], [], [old, new])
            inventory = candidate_inventory([entry], [defeat], [old, new])
            self.assertEqual(inventory[sha(old)], dict(phases=[], defeats=[["stage16-absent", 52]]))
            new.write_bytes(b"third")
            with self.assertRaisesRegex(ValueError, "inventory"):
                candidate_inventory([entry], [defeat], [old, new])

    def test_deployment_capacity_and_carried_item_at_stage26(self):
        from fd2_transition_oracle import ROSTER_SIZE, deployed_state, deployment_keys, entry_fragments
        roster = bytearray(ROSTER_SIZE)
        for raw in range(30):
            roster[raw*80+7:raw*80+9] = bytes((raw, raw))
        roster[16*80+11] = 100
        state = dict(stage=26, roster=roster, count=30)
        self.assertEqual(entry_fragments(state), [0, 4, 5, 6, 7])
        roster[15*80+10:15*80+12] = bytes((128, 100))
        self.assertNotIn(3, entry_fragments(state))
        roster[15*80+10] = 0
        self.assertEqual(entry_fragments(state), [0, 3, 4, 5, 6, 7])
        a, b = 9*80, 29*80
        roster[a:a+80], roster[b:b+80] = roster[b:b+80], roster[a:a+80]
        for stage, capacity in ((26, 15), (27, 19), (28, 19), (29, 19)):
            state["stage"] = stage
            keys = deployment_keys(state)
            self.assertEqual(keys, ["ENTER"]*(capacity-1)+["RIGHT"]*(29-capacity)+["ENTER"])
            chosen = deployed_state(state, keys)
            self.assertEqual(chosen["roster"][80+8], 9)
            self.assertEqual(chosen["roster"][2*80+8], 1)
            if stage == 26:
                self.assertNotIn(3, entry_fragments(chosen))
        roster[b+8] = 10
        with self.assertRaisesRegex(ValueError, "required companion"):
            deployment_keys(state)

    def test_stage25_recruit_only_copies_member_and_flag(self):
        from fd2_stage_settlement import META, STRIDE, UNITS, add_late_group, ROUTES
        own = bytearray(0x59cb)
        own[META:META+3] = bytes((1, 57, 25))
        own[META+9], own[UNITS+11], own[0x8a3+11] = 29, 100, 100
        origin = bytearray(0x59cb)
        origin[META:META+3] = bytes((2, 58, 25))
        origin[META+9], origin[0x30af], origin[0x8a3+11] = 5, 1, 208
        raw, slot, dest = UNITS+57*STRIDE, 0x8a3+4*STRIDE, 0x8a3+29*STRIDE
        for base in (raw, slot):
            origin[base+5:base+9] = bytes((0, 2, 31, 31))
            origin[base+64] = 12
        origin[raw:raw+2] = bytes((1, 45))
        self.assertTrue(ROUTES["stage25-six"].needs_arrival(None))
        self.assertFalse(ROUTES["stage25-six"].needs_arrival(2))
        self.assertFalse(ROUTES["stage25-five"].needs_arrival(None))
        actual = own.copy()
        add_late_group(actual, origin, 25)
        expected = own.copy()
        expected[dest:dest+STRIDE] = origin[slot:slot+STRIDE]
        expected[raw:raw+STRIDE] = origin[raw:raw+STRIDE]
        expected[META:META+2] = bytes((2, 58))
        expected[META+9], expected[0x30af] = 30, 1
        self.assertEqual(expected, actual)
        for offset in (0x30af, slot+8, raw, raw+64, META+9):
            altered = origin.copy()
            altered[offset] = 0
            before = own.copy()
            with self.assertRaises(ValueError):
                add_late_group(before, altered, 25)
            self.assertEqual(before, own)

    def test_stage28_three_flags_leave_enemy_alive(self):
        from fd2_stage_settlement import META, STRIDE, UNITS, fixture, ROUTES
        from fd2_settlement_evidence import restart_step
        data = bytearray(0x59cb)
        data[META:META+10] = bytes((1, 76, 28, 9, 55, 14, 59, 5, 4, 30))
        data[UNITS+5:UNITS+9] = bytes((0, 2, 50, 0))
        data[UNITS+11] = data[0x8a3+11] = 100
        data[UNITS+STRIDE+5:UNITS+STRIDE+9] = bytes((0, 2, 52, 9))
        data[UNITS+STRIDE+64] = 1
        enemy = UNITS+20*STRIDE
        data[enemy+64] = 97
        data[-4:] = sum(data[:-4]).to_bytes(4, "little")
        self.assertEqual(restart_step(data), ("UP", (124, 76)))
        route = ROUTES["stage28-six"]
        _, before = fixture(data, data, route)
        self.assertEqual(before[0x30b5:0x30b8], bytes((1, 1, 1)))
        self.assertEqual(before[UNITS:UNITS+76*STRIDE], data[UNITS:UNITS+76*STRIDE])
        with self.assertRaisesRegex(ValueError, "flags already set"):
            fixture(before, before, route)
        _, loss = fixture(data, data, route, 1)
        self.assertEqual(loss[UNITS+STRIDE+5], 1)
        self.assertEqual(loss[0x30b5:0x30b8], bytes(3))
        self.assertEqual(loss[enemy:enemy+STRIDE], data[enemy:enemy+STRIDE])

    def test_terminal_wait_keys_follow_all_twenty_captions(self):
        from fd2_ending_evidence import ending_steps
        for count in (31, 85):
            steps = list(ending_steps(count))
            self.assertEqual(steps[:count-1], [(f"story-{n:02d}", "ENTER") for n in range(1, count)])
            self.assertEqual(steps[count-1:count+2], [("credits-first", "ENTER"), ("credits-last", "ENTER"),
                                                     ("logo", None)])
            self.assertEqual(steps[count+2:-4], [(f"caption-{n:02d}", None) for n in range(20)])
            self.assertEqual(steps[-4:], [("terminal", None), ("terminal-enter", "ENTER"),
                                          ("terminal-escape", "ESC"), ("terminal-held", None)])

    def test_caption_mask_checks_explicit_black_and_ignores_only_skips(self):
        from fd2_ending_evidence import caption_match
        from PIL import Image
        part = dict(at=(2, 4), index=19, image=Image.new("RGB", (2, 1)),
                    mask=Image.frombytes("L", (2, 1), bytes((0, 255))))
        frame = Image.new("RGB", (320, 200))
        frame.putpixel((2, 4), (253, 8, 21))
        frame.putpixel((3, 4), (0, 0, 3))
        self.assertEqual(caption_match(frame, part)["checked_pixels"], 1)
        frame.putpixel((3, 4), (0, 0, 4))
        self.assertIsNone(caption_match(frame, part))
        part["mask"].paste(0, (0, 0, 2, 1))
        self.assertIsNone(caption_match(frame, part))

    def test_terminal_victory_hides_only_commander(self):
        from fd2_stage_settlement import META, STRIDE, UNITS, fixture, ROUTES
        data = bytearray(0x59cb)
        data[META:META+10] = bytes((1, 27, 29, 16, 17, 22, 22, 6, 5, 30))
        data[UNITS+5:UNITS+9] = bytes((0, 2, 50, 0))
        data[UNITS+11] = data[0x8a3+11] = 100
        data[UNITS+STRIDE+5:UNITS+STRIDE+9] = bytes((0, 2, 52, 9))
        data[UNITS+STRIDE+64] = 1
        commander = UNITS+20*STRIDE
        data[commander+7:commander+9] = bytes((126, 126))
        data[commander+64] = 100
        data[-4:] = sum(data[:-4]).to_bytes(4, "little")
        _, win = fixture(data, data, ROUTES["stage29-six"])
        self.assertEqual([i for i in range(len(data)-4) if data[i] != win[i]], [commander+5])
        _, loss = fixture(data, data, ROUTES["stage29-six"], 1)
        self.assertEqual(loss[commander+5], 0)
        self.assertEqual(loss[UNITS+STRIDE+5], 1)
        with self.assertRaisesRegex(ValueError, "missing stage 29 commander"):
            fixture(win, win, ROUTES["stage29-six"])

    def test_stage24_restart_uses_measured_camera_and_screen_cell(self):
        from fd2_settlement_evidence import META, restart_focus, restart_step
        state = bytearray(0x59cb)
        for count in (25, 27):
            state[META:META+10] = bytes((1, 62, 24, 5, 37, 8, 43, 3, 6, count))
            self.assertEqual(restart_focus(state), (76, 148))
            self.assertEqual(restart_step(state), ("UP", (76, 124)))
            state[META+3], state[META+7] = 6, 2
            with self.assertRaisesRegex(AssertionError, "restart focus"):
                restart_focus(state)

    def test_chest58_branch_keys_only_ack_waiting_prompt(self):
        from fd2_chest58_evidence import LinkedChests
        oracle = LinkedChests.__new__(LinkedChests)
        for mode, reply, ack in (("cancel", "ESC", None), ("no", "ENTER", None),
                                 ("full", "ENTER", "ENTER"), ("take", "ENTER", "ENTER")):
            oracle.choice = mode
            steps = list(oracle.steps())
            self.assertEqual(steps[-3:], [("armed", None), ("result", reply), ("acted", ack)])
            self.assertEqual(("refuse", "RIGHT") in steps, mode == "no")

    def test_chest58_keeps_original_input_and_other_bags(self):
        from unittest.mock import patch
        import fd2_chest58_evidence as ch
        data = bytearray(0x59cb)
        base = ch.UNITS
        data[ch.META:ch.META+10] = bytes((1, 57, 25, 9, 1, 15, 4, 6, 3, 4))
        data[base:base+2] = bytes((15, 4))
        data[base+6] = 2
        data[base+10:base+26] = bytes((64, 10, 0, 2)) + bytes((128, 0))*6
        data[base+80+10] = 128
        data[-4:] = sum(data[:-4]).to_bytes(4, "little")
        path = self.folder()/"fixture.sav"
        path.write_bytes(data)
        with self.assertRaisesRegex(ValueError, "unknown linked chest"):
            ch.prepare_chest(path, 0, "take")
        with patch.object(ch, "FIXTURE", ch.sha(path)), patch.object(ch, "decode_save", return_value=bytes(data)):
            raw, plain, meta = ch.prepare_chest(path, 2, "cancel")
            self.assertEqual((raw, plain, meta["changes"]), (data, data, []))
            raw, plain, meta = ch.prepare_chest(path, 3, "full")
            self.assertEqual(plain[base:base+2], bytes((14, 5)))
            self.assertEqual(plain[base+10:base+26], data[base+10:base+14]+bytes((0, 192))*6)
            self.assertEqual(plain[base+26:0x30a3], data[base+26:0x30a3])
            self.assertEqual(int.from_bytes(plain[-4:], "little"), sum(plain[:-4]))
            self.assertEqual(path.read_bytes(), data)
            self.assertEqual(meta["item"], 61)

    def test_terminal_pair_rejects_lost_input_or_changed_save(self):
        from unittest.mock import patch
        from fd2_ending_evidence import ending_steps
        from fd2_stage_settlement import ROUTES, paired_terminal
        case = "stage26-five"
        route = ROUTES[case]
        source = dict(case=case, stage=26, dialogue_pages=31, roster=27,
                      terminal=True, fixture_sha256="input")
        names = ["title", "continue-selected", "restored", "focused", "selected", "armed", "story-00",
                 *(name for name, _ in ending_steps(31))]
        frames = dict(paired=len(names), original_only=[], sdl_only=[], different=[])
        side = dict(result="terminal_wait", checkpoints=len(names), held=1, save_sha256="input")
        report = dict(source=source, frames=frames, same_result=True, differences={}, original=side, sdl=side.copy())
        points = [dict(name=name, time=i) for i, name in enumerate(names)]
        session = dict(checkpoints=points, source=source, pre_start_save="input",
                       measured_save_sha256="input", exe_sha256="app")
        path = self.folder()/"pair.json"
        path.write_text(json.dumps(report), encoding="utf8")
        with patch("fd2_stage_settlement.checked_session", return_value=session):
            self.assertEqual(paired_terminal(path, report, route)["frames"], 64)
            points[-3]["name"] = "terminal-escape"
            with self.assertRaisesRegex(ValueError, "sequence"):
                paired_terminal(path, report, route)
            points[-3]["name"] = names[-3]
            report["sdl"]["save_sha256"] = "different"
            with self.assertRaisesRegex(ValueError, "changed ending"):
                paired_terminal(path, report, route)

    def test_sea_is_drawn_before_terrain_and_range(self):
        from unittest.mock import patch
        from PIL import Image
        import struct
        from fd2_wait_evidence import sea_tiles
        import run_original_result as result
        media = self.folder()
        (media/"FDOTHER.DAT").touch()
        sheet = struct.pack("<HH", 320, 200) + bytes(4*x % 256 for x in range(320))*200
        tile = Image.new("P", (24, 24))
        tile.putpalette([v for v in range(256) for _ in range(3)])
        tile.putpixel((1, 0), 200)
        with patch("fd2_wait_evidence.archive_entry", return_value=sheet):
            waves = list(sea_tiles(media, tile, (28, 28)))
            with self.assertRaisesRegex(ValueError, "background"):
                list(sea_tiles(media, tile, (316, 28)))
        self.assertEqual(len(waves), 16)
        self.assertEqual([im.getpixel((0, 0)) for im in waves[:4]], [104, 100, 100, 96])
        self.assertTrue(all(im.getpixel((1, 0)) == 200 for im in waves))
        probe = dict(position=(28, 28), actor_position=(28, 52),
                     ranges=[([9, i], layer) for i, layer in enumerate(waves)])
        frame = Image.new("RGB", (320, 200))
        frame.paste(waves[-1].convert("RGB"), (28, 28))
        with patch.object(result, "focused_actor", return_value={"focus_screen": [28, 52]}):
            self.assertEqual(result.selection_state(frame, {}, None, probe)["range_lut"], [9, 15])
            frame.putpixel((29, 28), (204, 200, 200))
            self.assertIsNone(result.selection_state(frame, {}, None, probe))

    def test_chest58_rejects_mixed_wave_and_wrong_frame(self):
        from unittest.mock import patch
        from PIL import Image
        import fd2_chest58_evidence as ch
        obj = ch.LinkedChests.__new__(ch.LinkedChests)
        obj.box, obj.choice, obj.focus = 2, "take", (148, 76)
        obj.cursors = [[object()], [object()]]
        layers = [Image.new("RGB", (24, 24), (10*i, 0, 0)) for i in range(16)]
        obj.chests = [((24*i, 4), [layers, layers]) for i in range(5)]
        frame = Image.new("RGB", (320, 200))
        with patch.object(ch, "match_indexed", return_value={"ok": True}):
            self.assertEqual(obj.board(frame, False)["wave"], 0)
            frame.paste(layers[1], (24, 4))
            self.assertIsNone(obj.board(frame, False))
        media = self.folder()
        (media/"DATO.DAT").touch()
        with patch("fd2_opening_oracle.archive_entry", return_value=b""):
            with self.assertRaisesRegex(ValueError, "frame index"):
                ch.portraits(media, 0, [], True, frames=(4,))

    def test_defeat_never_decodes_an_unrecruited_speaker(self):
        from unittest.mock import patch
        import fd2_stage_settlement as stage
        route = stage.ROUTES["stage25-six"]
        with patch.object(stage, "build_pages", side_effect=ValueError("missing member 31")) as build:
            for slot in (1, 2):
                info = dict(fragment=6, recruit=None)
                self.assertEqual(stage.settlement_pages(route, slot, {}, [], {}, info), [])
                self.assertEqual(info, dict(fragment=None, recruit=None, defeat_slot=slot))
            build.assert_not_called()
            with self.assertRaisesRegex(ValueError, "member 31"):
                stage.settlement_pages(route, None, {}, [], {}, {})
        # 两个判负条件同时成立时按片段去重解码，仍按实际出现的三页核对次序。
        route = stage.ROUTES["opcode7-chapter13"]
        info = {}
        with patch.object(stage, "build_pages", side_effect=[[{"fragment": 10}], [{"fragment": 2}]*2]):
            pages = stage.settlement_pages(route, "15+59", {}, [], {}, info)
            self.assertEqual([p["fragment"] for p in pages], [10, 2, 2])
            self.assertEqual(info["defeat_fragments"], [10, 2, 2])
        with patch.object(stage, "build_pages", side_effect=[[{"fragment": 10}], [{"fragment": 2}]]):
            with self.assertRaisesRegex(ValueError, "wrong defeat story"):
                stage.settlement_pages(route, "15+59", {}, [], {}, {})

    def test_wave_report_retains_non_wave_and_out_of_tolerance_pixels(self):
        from fd2_chest58_evidence import wave_difference
        from PIL import Image
        left = Image.new("RGB", (4, 1))
        right = Image.new("RGB", (4, 1))
        target = Image.new("RGB", (4, 1))
        # 相位变化、范围外、颜色超过容差、只有背景变化而原图未变。
        for i, value in enumerate((23, 1, 24, 0)):
            right.putpixel((i, 0), (value, 0, 0))
        for i in (0, 2, 3):
            target.putpixel((i, 0), (20, 0, 0))
        self.assertEqual(wave_difference((left, right), (left, target)),
                         dict(pixels=3, consistent=1, residual=2, bbox=(1, 0, 3, 1)))

    def test_replayed_entry_keeps_the_recorded_dosbox_input_and_output(self):
        from copy import deepcopy
        from fd2_stage_settlement import recorded_entry, sha
        data = dict(source=dict(case="stage20-five-unique", fixture_sha256="before"),
                    original=dict(measurement=dict(stage=21), save_sha256="after", report_sha256="dos"),
                    sdl=dict(report_sha256="old"))
        with tempfile.TemporaryDirectory() as root:
            folder = Path(root)/"entry-stage20-five-unique-01"
            folder.mkdir()
            archive = folder/"pair.json"
            archive.write_text(json.dumps(data), encoding="utf-8")
            current = Path("replays")/folder.name/"pair.json"
            data["sdl"]["report_sha256"] = "new"
            self.assertEqual(recorded_entry(current, data, Path(root)), sha(archive))
            for group, field in (("source", "fixture_sha256"), ("original", "save_sha256"),
                                 ("original", "report_sha256"), ("original", "measurement")):
                changed = deepcopy(data)
                del changed[group][field]
                with self.assertRaisesRegex(ValueError, "different original"):
                    recorded_entry(current, changed, Path(root))

    def test_story_items_require_the_original_receipt_and_deployed_owner(self):
        from unittest.mock import patch
        import fd2_stage_settlement as stage
        name = "stage20-five-unique"
        rows = [dict(case=name, phase=phase, comparison=phase, roster=5, input="slot")
                for phase in ("settle", "entry")]
        manual = bytearray(0x59cb)
        active = manual.copy()
        for slot, text_id in enumerate((0, 21, 9, 4, 30)):
            for data, offset in ((manual, stage.SLOT_BASE), (active, 0x8a3)):
                start = offset+slot*stage.STRIDE
                data[start+8] = text_id
                data[start+11] = 209+slot
        left = dict(directory="original", save_sha256="slot")
        right = dict(directory="sdl", save_sha256="slot")
        report = dict(source={}, original=left, sdl=right)
        for row in rows:
            row["file"] = row["phase"]
        with (patch.object(stage, "sha", side_effect=str),
              patch.object(stage, "load_json", return_value=report),
              patch.object(stage, "decode_save", side_effect=lambda f: manual if f.name == "settle" else active),
              patch.object(stage, "checked_session", return_value={"source": right}) as receipt):
            with self.assertRaisesRegex(ValueError, "duplicate"):
                stage.item_chain(rows*2, ["settle", "entry"]*2)
            with self.assertRaisesRegex(ValueError, "unrelated receipt"):
                stage.item_chain(rows, ["settle", "entry"])
            receipt.return_value = {"source": left}
            with self.assertRaisesRegex(ValueError, "wrong material"):
                stage.item_chain(rows, ["settle", "entry"])
            active[stage.UNITS:stage.UNITS+400] = active[0x8a3:0x8a3+400]
            with self.assertRaisesRegex(ValueError, "missing item record .*restart"):
                stage.item_chain(rows, ["settle", "entry"])

    def test_item26_distinguishes_reserves_and_first_nonplayer(self):
        from verify_fd2_event_gates import item26_vectors, META, STRIDE, UNITS
        from fd2_stage_settlement import quest_items
        state = bytearray(0x59cb)
        state[META:META+3] = bytes((1, 63, 26))
        state[META+9] = 30
        for base in (UNITS, 0x8a3):
            for slot in range(17):
                state[base+slot*STRIDE+8] = slot
                state[base+slot*STRIDE+10:base+slot*STRIDE+26] = bytes((128, 95))*8
            state[base+10:base+16] = bytes((64, 10, 64, 154, 0, 100))
            state[base+15*STRIDE+10] = 0
            state[base+15*STRIDE+11] = 55
        source = state.copy()
        cases = dict(item26_vectors(state))
        self.assertEqual(source, state)
        for name, expected in (("active15", (15, 15)), ("reserve", (None, 16)), ("active16", (16, None)),
                               ("last_bag_slot", (0, 0)), ("empty_slot", (None, None))):
            actual = cases[name]
            self.assertEqual(actual[UNITS+10:UNITS+14], bytes((64, 10, 64, 154)))
            self.assertEqual(int.from_bytes(actual[-4:], "little"), sum(actual[:-4]))
            for base, actor in zip((UNITS, 0x8a3), expected):
                self.assertEqual(quest_items(actual[base:], 17), [] if actor is None else [(actor, 100)])
        self.assertEqual(cases["last_bag_slot"][UNITS+25], 100)
        self.assertEqual(cases["empty_slot"][UNITS+24:UNITS+26], bytes((128, 100)))
        state[0x8a3+16*STRIDE+8] = 15
        with self.assertRaisesRegex(ValueError, "reserve member"):
            list(item26_vectors(state))

    def test_ending_caption_uses_written_colors_instead_of_title_palette(self):
        from fd2_ending_evidence import caption_resource, caption_match
        from run_original_comparison import require_content
        from PIL import Image
        image = Image.new("RGB", (60, 60))
        for i in range(10):
            image.paste((10*i, 15*i, 25*i), (6*i, 0, 6*i+6, 60))
        part = dict(at=(20, 40), index=1, image=image, mask=Image.new("L", (60, 60), 255))
        frame = Image.new("RGB", (320, 200))
        self.assertIsNone(caption_match(frame, part))
        frame.paste(image, (20, 40))
        with self.assertRaises(ValueError):
            require_content(frame)
        caption_resource(part, 1)
        self.assertEqual(caption_match(frame, part)["checked_pixels"], 3600)
        frame.putpixel((79, 99), (0, 0, 0))
        self.assertIsNone(caption_match(frame, part))
        with self.assertRaisesRegex(ValueError, "position or order"):
            caption_resource(part, 2)
        part["mask"].paste(0, (0, 0, 60, 12))
        with self.assertRaisesRegex(ValueError, "incomplete"):
            caption_resource(part, 1)

    def test_pair79_rejects_wrong_source(self):
        from verify_fd2_event_gates import pair79_start, META, STRIDE, UNITS
        image, state = bytearray(0x52000), bytearray(0x59cb)
        start = 0x51b91+4*79
        image[start:start+4] = (0x3623c).to_bytes(4, "little")
        state[META:META+3] = bytes((5, 87, 28))
        state[0x30a3+21] = 84
        state[9:12] = bytes((5, 79, 0))
        self.assertEqual(pair79_start(image, state), (0x3623c, 84))
        for data, offset in ((image, start), (state, META+1), (state, 0x30a3+21), (state, 9),
                             (state, 11), (state, UNITS+86*STRIDE+5)):
            data[offset] ^= 1
            with self.assertRaisesRegex(ValueError, "unverified random pair"):
                pair79_start(image, state)
            data[offset] ^= 1

    def test_late_tails_keep_prefix_and_check_terminal(self):
        from fd2_late_event_evidence import tail_contract, verify_tail_step, META, STRIDE, UNITS
        state = bytearray(0x59cb)
        state[META+1] = 22
        for i in range(22):
            state[UNITS+STRIDE*i+52] = 0x9c
            state[UNITS+STRIDE*i+64] = 1
        calls, writes = tail_contract(state, 84)
        self.assertEqual(calls, [])
        self.assertEqual(writes, [(0x90000+STRIDE*i+52, 1, 0x90) for i in range(16, 22)])
        state[UNITS+STRIDE*3+64] = 0
        with self.assertRaisesRegex(ValueError, "unexpected counter"):
            tail_contract(state, 71)
        state[0x30a3+19] = 1
        calls, writes = tail_contract(state, 71)
        self.assertEqual(writes, [(0x90000+STRIDE*i+64, 2, 0) for i in (20, 21)] +
                         [(0x90000+STRIDE*i+5, 1, 1) for i in (3, 20, 21)] + [(0x93000+19, 1, 2)])
        self.assertEqual(calls, [["story", 2]])
        after = dict(stage=27, events=[2])
        step = dict(input="fixture.sav", sha256="a", terminal="victory", calls=[[71, 0, 20, 0]],
                    leaves=[calls], bindings=["stage.027.action.071"], after=after)
        row = dict(stage=27, actions=[71], manifest="b", notices_match=True, steps=[step])
        verify_tail_step(row, "b", "a", 71, 20, calls, after)
        for change in (dict(after=dict(stage=27, events=[1])), dict(leaves=[]), dict(sha256="c"),
                       dict(calls=[[71, 0, 21, 0]]), dict(terminal=None)):
            with self.assertRaisesRegex(AssertionError, "terminal mismatch"):
                verify_tail_step(dict(row, steps=[dict(step, **change)]), "b", "a", 71, 20, calls, after)

    def test_teleport82_reuses_both_coordinates_and_stops_at_four(self):
        from fd2_late_event_evidence import teleport_contract
        for state, actors in enumerate(((23, 27, 28), (22, 29, 30), (21, 31, 32), (20,)), 1):
            steps, writes = teleport_contract(state)
            self.assertEqual(steps[:3], [["pan", 16, 1], ["story", 2+state], ["pan", 16, 14]])
            self.assertEqual([v[1] for v in steps if v[0] == "group"], [] if state == 4 else [state])
            self.assertEqual(writes[1][2], 11 if state == 4 else 0)
            self.assertEqual([v[1:] for v in steps if v[0] == "teleport_begin"],
                             [[a, x, 18, x, 18] for a, x in zip(actors, (22, 21, 23))])
            self.assertEqual(steps.count(["call_teleport"]), len(actors))
        for index in (0, 5):
            with self.assertRaisesRegex(ValueError, "unknown event state"):
                teleport_contract(index)

    def test_story_ground_and_actor_require_exact_sources(self):
        from analyze_fd2_story_frames import Scene, Stances, rebuild, shared_stances
        from PIL import Image
        from types import SimpleNamespace
        scene = Scene.__new__(Scene)
        # 合成两色地图，无地形遮挡、状态板、叠放角色或水面切换。
        scene.field = SimpleNamespace(stage=0, layout={})
        scene.stacks = {}
        scene.panels = []
        scene.cursor = scene.water = None
        scene.index = {}
        actors = Stances.__new__(Stances)
        actors.sprites = {}
        scene.covers = {}
        first, second = [Image.new("RGB", (320, 200), (color, 0, 0)) for color in (8, 16)]
        scene.planes = {((9, 5), 0): [first, second]}
        left, right = [Image.new("RGB", (320, 200)) for _ in range(2)]
        for frame, layer in ((left, first), (right, second)):
            frame.paste(layer.crop((4, 4, 316, 112)), (4, 4))
            for x in (4, 315):
                frame.paste(layer.crop((x, 112, x+1, 196)), (x, 112))
        page = dict(border_position=(5, 112), arrow_position=None, portrait_position=None)

        def result():
            return rebuild(scene, actors, page, left, right)["remaining"]

        self.assertEqual(result(), 0)
        right.putpixel((11, 124), (4, 0, 0))
        self.assertEqual(result(), 1)
        right.putpixel((11, 124), (0, 0, 0))
        right.putpixel((4, 189), (0, 0, 0))
        self.assertGreater(result(), 1)
        right.putpixel((4, 189), (16, 0, 0))
        scene.planes[(9, 4), 0] = [first, second]
        self.assertGreater(result(), 1)
        self.assertTrue(shared_stances({(4, 4): [60, 62]}, {(4, 4): [61]}))
        self.assertFalse(shared_stances({(4, 4): [62]}, {(4, 4): [63]}))
        self.assertFalse(shared_stances({(4, 4): [62]}, {(4, 5): [62]}))

    def test_credit_cards_require_full_frame_and_allow_identical_poses(self):
        from fd2_ending_evidence import match_role
        from analyze_fd2_opening_frames import rgb
        from PIL import Image
        card = Image.new("P", (320, 200))
        card.putpalette([0, 0, 0, 200, 0, 0]+[0]*762)
        card.putpixel((159, 130), 1)
        variants = [((0, i, 38), card) for i in (1, 3)]
        actual = rgb(card)
        self.assertEqual(match_role(actual, variants), [(0, 1, 38), (0, 3, 38)])
        actual.putpixel((159, 130), (0, 0, 0))
        with self.assertRaisesRegex(ValueError, "unrecognized credit"):
            match_role(actual, variants)
        with self.assertRaisesRegex(ValueError, "invalid credit"):
            match_role(actual.crop((0, 0, 320, 199)), variants)

    def test_parallax_size_does_not_loosen_title_bounds(self):
        from run_original_comparison import decode_image
        raw = bytes((206, 1, 1, 0)) + bytes((63, 77))*7 + bytes((13, 2))
        with self.assertRaisesRegex(ValueError, "尺寸"):
            decode_image(raw)
        self.assertEqual(decode_image(raw, max_size=(462, 122)).size, (462, 1))
        with self.assertRaisesRegex(ValueError, "未消费"):
            decode_image(raw+bytes(1), max_size=(462, 122))

    def test_stage_music_logs_require_order_available_and_current(self):
        from verify_fd2_stage_music import expected, requests
        image = bytearray(0x53000)
        image[0x51e63+26] = 4
        image[0x51e63+27] = 19
        image[0x523e7+27] = 1
        self.assertEqual(expected(image, 25, "entry", False),
                         [(26, 10, "town"), (26, -1, "town-enter"), (26, 4, "entry")])
        self.assertEqual(expected(image, 26, "entry", False), [(27, 19, "entry")])
        normal = [(26, -1, "continue-stop"), (26, 4, "continue"), (26, -1, "victory")]
        self.assertEqual(expected(image, 26, "settle", False), normal)
        self.assertEqual(expected(image, 26, "settle", True),
                         normal+[(26, 4, "source"), (26, -1, "source"), (26, 18, "source")])
        with self.assertRaisesRegex(ValueError, "not playable"):
            expected(image, 29, "entry", False)
        with self.assertRaisesRegex(ValueError, "missing ending"):
            expected(image, 29, "settle", False)
        line = "music request: stage=26 track=4 reason=continue available=1 result=0 current=4 loop=0"
        two = line.replace("continue", "continue-stop").replace("=4", "=-1")+"\n"+line
        self.assertEqual(requests(two), normal[:2])
        self.assertNotEqual(requests(line+"\n"+two), normal[:2])
        for malformed in ("", line.replace("available=1", "available=0"), line.replace("current=4", "current=3"),
                          line.replace("result=0", "result=-1"), line.replace("loop=0", "loop=1")):
            with self.assertRaises(ValueError):
                requests(malformed)

    def test_story_phase_intersection_never_changes_the_index(self):
        from analyze_fd2_story_frames import ground_phase, terrain_index
        from PIL import Image
        a = Image.new("RGB", (320, 200), (0, 4, 8))
        b = Image.new("RGB", (320, 200), (4, 0, 8))
        c = a.copy()
        c.paste(b.crop((0, 22, 320, 200)), (0, 22))
        table = terrain_index([a, b, a], 112)
        self.assertIsNone(ground_phase(c, table))
        self.assertEqual(ground_phase(a, table), [0, 2])
        self.assertEqual(ground_phase(b, table), [1])
        c.paste((1, 2, 3), (0, 0, 320, 200))
        c.paste(a.crop((4, 4, 28, 22)), (4, 4))
        self.assertIsNone(ground_phase(c, table))

    def test_water_split_rejects_nonadjacent_or_mixed_rows(self):
        from analyze_fd2_story_frames import water_split
        from PIL import Image
        colors = [(n, n, n) for n in range(16)]
        flat = Image.new("RGB", (2, 8), colors[15])
        coords = [(x, y, 8) for x in range(2) for y in (0, 1, 5, 6)]
        self.assertIsNone(water_split(flat, coords, colors))
        flat.paste(colors[0], (0, 5, 2, 8))
        self.assertEqual(water_split(flat, coords, colors), (7, 2, 5))
        flat.putpixel((1, 6), colors[15])
        self.assertIsNone(water_split(flat, coords, colors))
        flat.paste(colors[15], (0, 6, 2, 7))
        self.assertIsNone(water_split(flat, coords, colors))
        flat.paste(colors[1], (0, 5, 2, 8))
        self.assertIsNone(water_split(flat, coords, colors))

    def test_story_upper_wave_requires_single_forward_step(self):
        from analyze_fd2_story_frames import upper_split_layers
        from PIL import Image
        phases = [Image.new("RGB", (320, 200), (0, 0, i)) for i in range(16)]
        other = Image.new("RGB", (320, 200), (10, 0, 0))
        planes = phases+[other]*240
        frame = phases[2].copy()
        frame.paste(phases[3].crop((0, 28, 320, 200)), (0, 28))
        (key, layer), = upper_split_layers(frame, planes)
        self.assertEqual(key, (2, 3, 28, 28))
        self.assertEqual(layer.tobytes(), frame.tobytes())
        frame.putpixel((5, 26), (3, 0, 0))
        self.assertEqual(list(upper_split_layers(frame, planes)), [])
        frame.paste(phases[5].crop((0, 0, 320, 28)), (0, 0))
        self.assertEqual(list(upper_split_layers(frame, planes)), [])

    def test_stage10_requires_checked_original_handoff(self):
        from unittest.mock import patch
        from fd2_stage_settlement import route_source, sha
        d = self.folder().resolve()
        original = d/"original"
        original.mkdir()
        f = original/"stage10-entry-measured.SAV"
        f.write_bytes(b"source")
        info = dict(original=dict(directory=str(original)), sdl=dict(directory=str(d)))
        (d/"pair.json").write_text(json.dumps(info), encoding="utf8")
        valid = dict(case="opcode32-chapter10", phase="entry", stage=10, roster=13, details=dict(unresolved=0),
                     file=f.name, output=sha(f), comparison="a"*64)
        with patch("fd2_stage_settlement.paired_result", return_value=valid):
            self.assertEqual(route_source(d, "stage10-entry"), (f, valid["comparison"]))
            f.write_bytes(b"modified")
            with self.assertRaisesRegex(ValueError, "changed original"):
                route_source(d, "stage10-entry")
        for bad in (dict(phase="restart"), dict(details=dict(unresolved=1)), dict(stage=9), dict(roster=12)):
            with patch("fd2_stage_settlement.paired_result", return_value=dict(valid, **bad)):
                with self.assertRaisesRegex(ValueError, "handoff"):
                    route_source(d, "stage10-entry")

    def test_controlled_branch_and_slot_boundary(self):
        from fd2_stage_settlement import META, ROUTES, SLOT_BASE, STRIDE, UNITS, StageVictory, fixture
        from fd2_transition_oracle import ROSTER_SIZE, write_manual_slot
        before = bytearray(0x59cb)
        before[META:META+10] = bytes((2, 15, 2, 3, 18, 6, 22, 3, 4, 6))
        for i in range(6):
            before[UNITS+i*STRIDE+6] = 2
        ally = UNITS+6*STRIDE
        before[ally+5:ally+9] = bytes((4, 1, 2, 2))
        before[-4:] = sum(before[:-4]).to_bytes(4, "little")
        encrypted = bytes(x ^ 0x45 for x in before)
        with self.assertRaisesRegex(ValueError, "recruitment branch"):
            fixture(before, encrypted, ROUTES["opcode9-hidden"])
        oracle = StageVictory.__new__(StageVictory)
        oracle.route = ROUTES["opcode9-visible"]
        encoded, changed = fixture(before, encrypted, oracle.route)
        self.assertEqual(bytes(x ^ 0x45 for x in encoded), changed)
        self.assertEqual(changed[:ally+STRIDE], before[:ally+STRIDE])
        self.assertEqual(changed[ally+STRIDE+5], 1)
        roster = bytearray(ROSTER_SIZE)
        roster[6*STRIDE+8] = 2
        state = dict(stage=3, count=7, roster=bytes(roster), resource=0, options=bytes(4))
        measured = write_manual_slot(changed, state, 0)
        self.assertEqual(oracle.manual_state(changed, measured), state)
        for offset in (SLOT_BASE-1, SLOT_BASE+6*STRIDE+8, SLOT_BASE+8*STRIDE, SLOT_BASE+ROSTER_SIZE):
            bad = bytearray(measured)
            bad[offset] ^= 1
            bad[-4:] = sum(bad[:-4]).to_bytes(4, "little")
            with self.assertRaises(AssertionError):
                oracle.manual_state(changed, bad)


if __name__ == "__main__":
    unittest.main()
