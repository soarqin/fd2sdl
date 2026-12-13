"""首战 END、增援与画面判定的离线反例，无需原版文件。"""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
try:
    from PIL import Image
except ModuleNotFoundError:
    Image = None
try:
    import numpy as np
except ModuleNotFoundError:
    np = None


def checksum(data):
    data[-4:] = sum(data[:-4]).to_bytes(4, "little")
    return bytes(data)


@unittest.skipUnless(Image is not None, "WGC 画面对照需要 Pillow")
class TurnEvidenceTest(unittest.TestCase):
    def test_battle_recording_rejects_wrong_scenario_before_reading_media(self):
        from types import SimpleNamespace
        from run_original_battle_animation import core_keys, recorded_core
        entry = dict(kind="original", scenario="player-magic0")
        with patch("run_original_battle_animation.read_json", return_value=entry):
            with self.assertRaisesRegex(ValueError, "场景不符"):
                recorded_core(Path("recording"), SimpleNamespace(scenario="physical-full-hit"), {})
        for name in ("physical-full-hit", "player-magic0", "player-heal13"):
            keys = core_keys(name)
            self.assertEqual(keys.count("HOST_W"), 2)
            start = keys.index("HOST_W")
            self.assertEqual(keys[start:start+3], ["HOST_W", "ENTER", "HOST_W"])
            self.assertEqual(keys[:start].count("UP"), 2 if name == "player-heal13" else 1)

    def test_battle_recording_always_releases_its_own_mount(self):
        from run_original_battle_animation import run
        released = []

        def fail(args, stack, report):
            stack.callback(released.append, "mount")
            raise ValueError("capture failed")

        with patch("run_original_battle_animation.run_with_mounts", side_effect=fail):
            with self.assertRaisesRegex(ValueError, "capture failed"):
                run(None)
        self.assertEqual(released, ["mount"])

    @unittest.skipUnless(np is not None, "音效序列测试需要 NumPy")
    def test_battle_audio_counts_all_prefix_peaks_in_order(self):
        from verify_fd2_battle_recordings import cue_sequence
        rng = np.random.default_rng(9)
        a, b = rng.normal(size=(2, 256))
        silent = np.zeros(200)
        samples = {"a": a, "b": b}
        expected = ["a"] + ["b"] * 7

        def observe(keys):
            blocks = [samples[k] for k in keys]
            data = np.concatenate([part for sound in blocks for part in (sound, silent)][:-1])
            return cue_sequence(data, samples, expected, 48000)

        result = observe(expected)
        self.assertTrue(result["complete"])
        self.assertEqual([row["frame"] for row in result["matches"]],
                         [456 * i for i in range(8)])
        self.assertFalse(observe(expected[:-1])["complete"])
        self.assertFalse(observe(expected + ["b"])["complete"])
        self.assertFalse(observe(expected[::-1])["complete"])
        self.assertFalse(cue_sequence(np.zeros(2000), samples, expected, 48000)["matches"])

    @unittest.skipUnless(np is not None, "音效序列测试需要 NumPy")
    def test_battle_audio_keeps_ambiguous_nearby_candidates(self):
        from verify_fd2_battle_recordings import cue_sequence
        a, b = np.random.default_rng(29).normal(size=(2, 256))
        result = cue_sequence(a, {"a": a, "b": a + .02 * b}, ["a"], 48000)
        self.assertEqual(len(result["matches"]), 1)
        self.assertFalse(result["matches"][0]["supported"])
        self.assertFalse(result["complete"])

    def test_animation_reference_requires_distinct_new_directories(self):
        from run_original_battle_animation import capture_directories
        base = Path(__file__).resolve().parent
        original = base / "read-only-media"
        output = base / "animation-new"
        reference = base / "reference-new"
        self.assertEqual(capture_directories(original, output),
                         {"original": output / "original", "sdl": output / "sdl"})
        self.assertEqual(capture_directories(original, output, reference),
                         {"original": reference, "sdl": output / "sdl"})
        for bad in (output, output / "also-output", original, original / "nested", base):
            with self.subTest(path=bad), self.assertRaises(ValueError):
                capture_directories(original, output, bad)
        with self.assertRaises(ValueError):
            capture_directories(original, original / "sdl", reference)
        with self.assertRaises(FileExistsError):
            capture_directories(original, output, Path(__file__))

    def test_animation_wavs_cannot_cross_reference_and_candidate(self):
        from run_original_battle_animation import verify_core
        root = Path(__file__).resolve().parents[1]
        ref = Path(__file__).resolve().parent
        report = dict(collection_passed=True, final_guards=dict(source=True),
                      independent_frame_pairing=dict(ok=True), cases=[])
        for kind, wrong_source in (("original", root / "run_original_battle_animation.py"),
                                   ("sdl", Path(__file__).resolve())):
            report["cases"].append(dict(kind=kind, guards=dict(source=True), collection_passed=True,
                business_sequence_completed=True, collection_completed=True,
                processes=[dict(cleaned=True, forced_cleanup=False, exit_code=0)],
                audio_capture=dict(wav=dict(path=str(wrong_source)))))
        with patch("run_original_battle_animation.sha") as digest:
            result = verify_core(report, {}, root, reference_output=ref)
        digest.assert_not_called()
        self.assertEqual(set(result["errors"]), {"original", "sdl"})
        self.assertFalse(result["ok"])

    def test_counter_focus_requires_unique_complete_sprite_and_camera(self):
        from analyze_fd2_opening_frames import Field, rgb
        from verify_fd2_reinforcements import counter_cursor

        def tile(color, height):
            image = Image.new("P", (24, height), color)
            image.putpalette([v for v in range(64) for _ in range(3)] + [0]*576)
            return image

        field = Field.__new__(Field)
        field.camera = lambda frame: (5, 11)
        field.ground = lambda x, y, size: tile(8, size)
        field.assets = {"leader_cursors": [tile(i+2, 30) for i in range(3)]}
        field.icons_by_pose = {(0, 0, i): tile(i+2, 24) for i in range(3)}
        frame = Image.new("RGB", (320, 200))
        frame.paste(rgb(tile(8, 30)), (100, 22))
        frame.paste(rgb(tile(3, 24)), (100, 22))
        self.assertFalse(counter_cursor(field, frame, (9, 12))["cursor"])
        frame.paste(rgb(tile(3, 30)), (100, 22))
        self.assertEqual(counter_cursor(field, frame, (9, 12)),
                         dict(position=[100, 22], camera=[5, 11], cursor=True, phase=1))
        damaged = frame.copy()
        damaged.putpixel((123, 51), (255, 0, 0))
        with self.assertRaises(AssertionError):
            counter_cursor(field, damaged, (9, 12))
        with self.assertRaises(AssertionError):
            counter_cursor(field, frame, (9, 16))
        field.assets["leader_cursors"][0] = tile(3, 30)
        with self.assertRaises(AssertionError):
            counter_cursor(field, frame, (9, 12))
        field.camera = lambda image: None
        with self.assertRaises(AssertionError):
            counter_cursor(field, frame, (9, 12))

    def test_counter_save_only_accepts_zero_initialized_new_unit_bytes(self):
        from run_original_end_turn import META, STRIDE, UNITS
        from verify_fd2_reinforcements import counter_save_matches

        plain = bytearray(0x59cb)
        plain[META:META+3] = bytes((6, 23, 0))
        new = UNITS+18*STRIDE
        sdl = checksum(plain)
        plain[new+40] = 27
        self.assertTrue(counter_save_matches(5, checksum(plain), sdl))
        self.assertFalse(counter_save_matches(5, sdl, checksum(plain)))
        for offset in (new+39, new+49, new-STRIDE+40, new+5*STRIDE+40, META+10):
            corrupt = bytearray(plain)
            corrupt[offset] = 1
            self.assertFalse(counter_save_matches(5, checksum(corrupt), sdl))
        plain[META:META+3] = bytes((8, 27, 0))
        original = checksum(plain)
        self.assertTrue(counter_save_matches(7, original, original))
        plain[new+40] = 0
        self.assertFalse(counter_save_matches(7, original, checksum(plain)))
        plain[-4] ^= 1
        self.assertFalse(counter_save_matches(7, plain, plain))

    def test_village_restarts_keep_the_arrivals_and_do_not_replay_their_dialogue(self):
        from fd2_reinforcement_evidence import VILLAGE_TURNS, village_arrivals

        meta = bytes((1, 5, 40, 3, 6, 1)) + bytes((255, 255, 0))*15
        first = list(range(21))
        full = first + list(range(21, 27))
        rosters, waits = village_arrivals(meta, first, full, ["arrival"])
        for n in VILLAGE_TURNS:
            self.assertEqual(rosters[n], first if n <= 3 else full)
            self.assertEqual(waits[n-1], ["arrival"] if n == 4 else [])
        for i in range(3, 51):
            altered = bytearray(meta)
            altered[i] ^= 1
            with self.assertRaises(ValueError):
                village_arrivals(altered, first, full, [])
        for wrong in (full[:-1], full+[27], full[::-1]):
            with self.assertRaises(ValueError):
                village_arrivals(meta, first, wrong, [])

    def test_victory_inputs_follow_unique_local_report_digests(self):
        import json
        import tempfile
        from fd2_settlement_evidence import sha, victory_inputs

        root = Path(__file__).resolve().parents[2]/"build/test-artifacts/runs"
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root, prefix="victory-chain-") as run:
            opening, first, later, last, reference, duplicate = [
                Path(run)/s for s in ("start", "end", "a", "b", "win", "copy")]
            for folder in (opening, first, later, last, reference, duplicate):
                folder.mkdir()
                (folder/"report.json").write_text(folder.name, encoding="utf8")
            record = dict(opening_sha256=sha(opening/"report.json"), first_end_sha256=sha(first/"report.json"),
                          turn_reports=[sha(p/"report.json") for p in (later, last)], turn=11,
                          directory="do-not-follow")
            (reference/"report.json").write_text(json.dumps(dict(source=record)), encoding="utf8")
            self.assertEqual(victory_inputs(reference), (opening, first, [later, last], last/"turn-011.SAV"))
            (duplicate/"report.json").write_bytes((last/"report.json").read_bytes())
            with self.assertRaisesRegex(ValueError, "ambiguous"):
                victory_inputs(reference)
            (duplicate/"report.json").unlink()
            (later/"report.json").write_text("modified", encoding="utf8")
            with self.assertRaisesRegex(ValueError, "missing"):
                victory_inputs(reference)

    def test_final_full_panels_require_both_names_bars_and_values(self):
        from verify_fd2_final_strikes import panel_pair

        frame = Image.new("RGB", (320, 200))
        table = {}
        for where, value in (((0, 154), (18, 27)), ((171, 4), (13, 47))):
            panel = Image.new("RGB", (149, 42), (*value, 1))
            frame.paste(panel, where)
            table[panel.tobytes()] = value
        self.assertEqual(panel_pair(frame, table), (27, 13, 47))
        for point in ((0, 154), (148, 195), (126, 175), (171, 4), (319, 45), (192, 26)):
            wrong = frame.copy()
            wrong.putpixel(point, (0, 0, 0))
            self.assertIsNone(panel_pair(wrong, table))

    def test_strike_timeline_requires_order_hp_and_the_last_saved_state(self):
        from run_original_end_turn import META, STRIDE, UNITS
        from verify_fd2_final_strikes import possibilities, timeline

        before = bytearray(0x59cb)
        before[META] = 10
        for raw, hp in ((18, 66), (13, 47), (26, 36)):
            before[UNITS+raw*STRIDE+64] = hp
        after = before.copy()
        for raw, hp in ((18, 21), (13, 33), (26, 0)):
            after[UNITS+raw*STRIDE+64] = hp
        after[UNITS+26*STRIDE+5] = 1
        pairs = [(66, 13, 47), (27, 13, 47), (27, 13, 33), (27, 26, 36),
                 (21, 26, 36), (21, 26, 12), (21, 26, 0)]
        frames = [dict(panel=p, frame=i) for i, p in enumerate(pairs)]
        hits = timeline(before, after, frames)
        self.assertEqual([h["before"]-h["after"] for h in hits], [39, 14, 6, 24, 12])
        for bad in (frames[1:], frames[:-1], frames[:2]+frames[3:], frames[:3]+frames[4:],
                    frames[:1]+[dict(panel=pairs[1], frame=0)]+frames[2:]):
            with self.assertRaises(AssertionError):
                timeline(before, after, bad)
        after[UNITS+26*STRIDE+5] = 0
        with self.assertRaises(AssertionError):
            timeline(before, after, frames)
        self.assertEqual(possibilities([{7: 12, 8: 33}, {12: 40, 8: 33}, {33: 4}]), [2, 1, 0])

    def test_single_end_cannot_be_both_a_victory_and_a_round_banner(self):
        from types import SimpleNamespace
        from verify_fd2_reinforcements import route
        from fd2_settlement_evidence import Settlement

        pages = SimpleNamespace(pages=[None]*16)
        oracle = SimpleNamespace(after_first_page=lambda: Settlement.after_first_page(pages))
        end = dict(turn=10, story=[], rewards=[], victory=True)
        commands = list(route([end], settlement=oracle))
        self.assertEqual(commands[7:9], [("end-010-response-00", "ENTER"), ("story-01", "ENTER")])
        self.assertEqual(commands[-7:], [("story-15", "ENTER"), ("town", "ENTER"), ("greeting", "ENTER"),
                                         ("save-selected", "RIGHT"), ("picker", "ENTER"), ("saved", "ENTER"),
                                         ("reopened", "ENTER")])
        with self.assertRaises(AssertionError):
            list(route([end]))
        for altered in ([dict(end, defeat=True)], [dict(end, next_turn=11)], [end, end]):
            with self.assertRaises(AssertionError):
                list(route(altered, settlement=oracle))

    def test_after_last_arrival_keeps_roster_and_rejects_late_triggers(self):
        from fd2_reinforcement_evidence import after_arrivals, STAGE0_TURNS

        header = bytearray((0, 4, 30, 3, 0, 1, 4, 1, 0, 5, 2, 0, 6, 3, 1))
        header.extend(bytes((255, 255, 0))*12)
        roster, pages = {7: [(1, 68)]*27}, {6: [1, 2]}
        after_arrivals(header, roster, pages)
        self.assertEqual(pages[6], [1, 2])
        for turn in (t for t in STAGE0_TURNS if t > 7):
            self.assertEqual(pages[turn-1], [])
            self.assertEqual(roster[turn], roster[7])
            self.assertIsNot(roster[turn], roster[7])
        for offset in (1, 15, 48, 50):
            altered = header.copy()
            altered[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                after_arrivals(altered, roster, {})
        with self.assertRaises(ValueError):
            after_arrivals(header, {7: roster[7][:-1]}, {})

    def test_late_end_verifies_each_unit_including_defeated_and_unused_bytes(self):
        from fd2_reinforcement_evidence import META, UNITS, STRIDE, verify_reward_writes

        before = bytearray(0x59cb)
        before[META:META+3] = bytes((7, 3, 0))
        enemy = UNITS+STRIDE
        hidden = enemy+STRIDE
        before[UNITS+6], before[hidden+5] = 2, 1
        before[UNITS+64], before[UNITS+66] = 12, 52
        before[enemy+64], before[enemy+66] = 8, 28
        after = before.copy()
        after[UNITS+64], after[UNITS+60] = 14, 78
        after[enemy], after[enemy+5], after[enemy+64] = 1, 1, 0
        changes = verify_reward_writes(before, after, [])
        self.assertEqual([r["raw"] for r in changes], [0, 1])
        self.assertEqual(changes[1]["hp"], [8, 0])
        self.assertTrue(changes[1]["removed"])
        for offset in (UNITS, UNITS+14, UNITS+33, UNITS+61, UNITS+76, enemy+5, enemy+40,
                       enemy+48, enemy+60, enemy+64, hidden+5, hidden+64):
            wrong = after.copy()
            wrong[offset] ^= 1
            with self.subTest(offset=hex(offset)), self.assertRaises(AssertionError):
                verify_reward_writes(before, wrong, [])
        after[UNITS+64] = 53
        with self.assertRaisesRegex(AssertionError, "HP"):
            verify_reward_writes(before, after, [])

    def test_counter_rewards_require_matching_hp_removal_and_experience(self):
        from run_original_end_turn import UNITS, STRIDE
        from verify_fd2_strikes import counter_rewards

        save = bytearray(0x59cb)
        rows = []
        for source, target, hp, exp in ((0, 4, 18, 15), (0, 8, 0, 42), (0, 10, 8, 0), (12, 11, 6, 33)):
            start = UNITS+target*STRIDE
            save[start+64] = hp
            save[start+5] = int(hp == 0)
            save[UNITS+source*STRIDE+60] += exp
            rows.append(dict(case=f"stage0-{source}-to-{target}",
                             outcomes=[dict(hp=hp, reward=exp, count=3), dict(hp=hp, reward=exp, count=1)]))
        actual = counter_rewards(rows, save)
        self.assertEqual([row["exp"] for row in actual], [57, 33])
        self.assertEqual(actual[0]["contributions"][1]["seeds"], 4)
        for raw, offset in ((0, 60), (12, 60), (8, 5), (10, 5), (11, 64), (4, 65)):
            altered = save.copy()
            altered[UNITS+raw*STRIDE+offset] ^= 1
            with self.subTest(raw=raw, offset=offset), self.assertRaises(AssertionError):
                counter_rewards(rows, altered)
        rows[0]["outcomes"][0]["reward"] += 1
        with self.assertRaises(AssertionError):
            counter_rewards(rows, save)

    def test_reinforcement_templates_follow_the_story_order(self):
        from verify_fd2_opening_records import stage0_arrivals

        metadata = bytearray(131+26*23)
        metadata[2] = 23
        metadata[131+21+26*8::26] = bytes((7, 3, 4, 4, 4, 4, 5, 5, 5, 5, 5, 6, 6, 6, 6))
        self.assertEqual(stage0_arrivals(metadata, 4), (12, [9, 8]))
        self.assertEqual(stage0_arrivals(metadata, 5), (14, [10, 11, 12, 13]))
        self.assertEqual(stage0_arrivals(metadata, 6), (18, [14, 15, 16, 17, 18]))
        self.assertEqual(stage0_arrivals(metadata, 7), (23, [19, 20, 21, 22]))
        with self.assertRaises(ValueError):
            stage0_arrivals(metadata, 8)
        for index in (10, 14):
            altered = metadata.copy()
            altered[131+21+26*index] ^= 1
            with self.subTest(index=index), self.assertRaises(AssertionError):
                stage0_arrivals(altered, 5)

    def test_arrival_only_recognizes_the_observed_turn_seven_removal(self):
        from verify_fd2_opening_records import arrival_changes

        new = bytearray(80)
        new[6:9] = bytes((1, 68, 68))
        new[64] = 36
        gone = new.copy()
        gone[5], gone[64] = 1, 0
        self.assertIsNone(arrival_changes(7, 23, new, new, set()))
        self.assertEqual(arrival_changes(7, 23, new, gone, set()),
                         dict(raw=23, flags=[0, 1], hp=[36, 0]))
        for turn, raw in ((6, 23), (7, 24)):
            with self.assertRaises(AssertionError):
                arrival_changes(turn, raw, new, gone, set())
        for offset in (5, 6, 7, 60, 64, 65):
            corrupted = gone.copy()
            corrupted[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(AssertionError):
                arrival_changes(7, 23, new, corrupted, set())

    def test_reaching_the_same_turn_does_not_prove_the_same_result(self):
        from verify_fd2_reinforcements import same_outcome

        last = dict(turn=3, story_waits=9, rewards=[], hp=[42, 0, 0, 65, 0],
                    villagers=[dict(raw=7, flags=0, hp=20)], save_sha256="turn4")
        normal = dict(result="saved_turn_4", turns=[last])
        self.assertTrue(same_outcome(normal, dict(normal, turns=[dict(last, series_frames=800)])))
        for patch_ in (dict(rewards=[[134, 0, [11, 13, 15], 8]]), dict(save_sha256="other"),
                       dict(villagers=[dict(raw=7, flags=1, hp=0)]), dict(hp=[42, 0, 0, 65, 1])):
            self.assertFalse(same_outcome(normal, dict(normal, turns=[dict(last, **patch_)])))
        self.assertFalse(same_outcome(normal, dict(normal, turns=[])))
        self.assertFalse(same_outcome(normal, dict(normal, result="defeat_returned_title")))

    def test_villagers_only_hide_the_designated_allies(self):
        from fd2_save_checks import villager_fixture
        from run_original_end_turn import UNITS, META, STRIDE

        data = bytearray(0x59cb)
        data[META:META+10] = bytes((1, 21, 1, 9, 13, 19, 14, 10, 1, 5))
        data[UNITS:UNITS+2] = bytes((20, 14))
        data[UNITS+6] = 2
        for i in range(5, 11):
            at = UNITS+i*STRIDE
            data[at+6:at+8] = bytes((1, 133+i%2))
            data[at+64] = 10
        source = checksum(data)
        encrypted = bytes(x ^ 0x55 for x in source)
        for survivor in (None, 5, 10):
            blob, plain, changes = villager_fixture(source, encrypted, survivor=survivor)
            self.assertEqual([row["offset"] for row in changes if row["offset"] < 0x59c7],
                             [UNITS+i*STRIDE+5 for i in range(5, 11) if i != survivor])
            self.assertEqual(bytes(x ^ 0x55 for x in blob), plain)
            self.assertEqual(checksum(bytearray(plain)), plain)
        for offset in (UNITS+5, UNITS+5*STRIDE+5, UNITS+6*STRIDE+6, UNITS+10*STRIDE+7, META+2):
            altered = data.copy()
            altered[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaises(ValueError):
                villager_fixture(checksum(altered), encrypted)

    def test_village_pages_must_cover_exactly_the_new_losses(self):
        from fd2_reinforcement_evidence import verify_reward_writes
        from run_original_end_turn import UNITS, META, STRIDE

        source = bytearray(0x59cb)
        source[META+2] = 1
        for raw in range(5, 11):
            source[UNITS+raw*STRIDE+7] = 133+raw%2
            source[UNITS+raw*STRIDE+50] = raw+6
        measured = source.copy()
        for raw in (5, 7):
            measured[UNITS+raw*STRIDE+5] = 1
        pages = [[134, 0, [11, 13, 15], 8], [134, 0, [11], 8]]
        verify_reward_writes(source, measured, pages)
        for bad in (pages[:1], [pages[1]]*2, [pages[0], [133, 0, [12, 14], 10]]):
            with self.assertRaises(AssertionError):
                verify_reward_writes(source, measured, bad)
        measured[UNITS+5*STRIDE+64] = 10
        with self.assertRaises(AssertionError):
            verify_reward_writes(source, measured, pages)

    def test_village_reward_uses_first_free_slot_and_preserves_other_bytes(self):
        from fd2_village_evidence import VillageVictory, victory_fixture, projection
        from fd2_transition_oracle import SLOT_BASE, SLOT_STRIDE, write_manual_slot
        from run_original_end_turn import UNITS, META, STRIDE

        source = bytearray(0x59cb)
        source[META:META+10] = bytes((4, 27, 1, 9, 8, 19, 14, 10, 6, 5))
        source[UNITS:UNITS+2] = bytes((20, 14))
        source[UNITS-1] = 0x77
        for raw, unit in enumerate([0, 9, 4, 30, 1]+[134, 133]*3+[96]*16):
            at = UNITS+raw*STRIDE
            source[at+6:at+9] = bytes((2 if raw < 5 else 1 if raw < 11 else 0, unit, unit))
            source[at+64] = source[at+66] = 42
            source[at+10:at+26] = bytes((0, 192))*8
        first_hole = UNITS+STRIDE+14
        source[first_hole:first_hole+4] = bytes((128, 17, 128, 42))
        member = bytearray(STRIDE)
        member[6:9] = bytes((2, 8, 8))
        for lost, full in ((False, False), (False, True), (True, False)):
            at = UNITS+7*STRIDE
            source[at+5], source[at+64] = (1, 0) if lost else (0, 42)
            original = checksum(source)
            encrypted = bytes(x ^ 0x57 for x in original)
            enc, before, spec = victory_fixture(original, encrypted, full)
            self.assertEqual(bytes(x ^ 0x57 for x in enc), before)
            self.assertEqual(len(spec["survivors"]), 5 if lost else 6)
            self.assertEqual(spec["filled"], [[1, 2], [1, 3]] if full else [])
            self.assertEqual(before[UNITS+11*STRIDE+5:UNITS+27*STRIDE:STRIDE], bytes([1])*16)
            self.assertEqual(before[at:at+STRIDE], original[at:at+STRIDE])
            state, fragment, recipient = projection(before, member, bytes(215*23))
            self.assertEqual((fragment, recipient), (7 if lost else 6, None if lost or full else 1))
            saved = write_manual_slot(before, state, 0)
            inventory = SLOT_BASE+STRIDE+14
            self.assertEqual(saved[inventory:inventory+4], bytes(
                (0, 192, 0, 192) if full else (128, 17, 128, 42) if lost else (0, 198, 128, 42)))
            oracle = VillageVictory.__new__(VillageVictory)
            oracle.expected = state
            changed = bytearray(saved)
            changed[SLOT_BASE+5*STRIDE+40] = 121
            oracle.manual_state(before, checksum(changed))
            for offset in (0, META, UNITS, inventory, inventory+1, SLOT_BASE+40, SLOT_BASE+5*STRIDE+49,
                           SLOT_BASE+6*STRIDE, SLOT_BASE+SLOT_STRIDE):
                bad = changed.copy()
                bad[offset] ^= 1
                with self.subTest(offset=offset), self.assertRaises(AssertionError):
                    oracle.manual_state(before, checksum(bad))
        with self.assertRaises(ValueError):
            victory_fixture(original, encrypted, True)
        source[UNITS+7*STRIDE+64] = 1
        with self.assertRaises(ValueError):
            victory_fixture(checksum(source), encrypted, False)

    def test_stage_two_deploy_requires_its_own_roster_camera_and_untouched_tail(self):
        from fd2_settlement_evidence import restart_focus
        from fd2_transition_oracle import SLOT_BASE, check_entry_measurement
        from run_original_end_turn import UNITS, META, STRIDE

        before = bytearray(0x59cb)
        before[UNITS+15*STRIDE] = 155
        before[SLOT_BASE+7] = 159
        saved = before.copy()
        saved[0] = 2
        saved[META:META+10] = bytes((1, 15, 2, 3, 18, 6, 22, 3, 4, 6))
        saved[UNITS:UNITS+2] = bytes((7, 22))
        state = dict(stage=2, count=6, roster=bytes(0xa00), resource=0, options=bytes(4))
        actors = [dict(raw_actor=i, unit_id=0, text_id=0, side=0, position=[7, 22] if i == 0 else [0, 0],
                       direction=0, hidden=False, acted=False) for i in range(15)]
        geometry = dict(stage=2, actors=actors, first_focus_world=[7, 22], camera=[3, 18])
        records = [(bytes(saved[UNITS+i*STRIDE:UNITS+(i+1)*STRIDE]), bytes([1])*STRIDE) for i in range(15)]
        metadata = bytes(saved[:1171])

        def check(data):
            return check_entry_measurement(data, before, state, geometry, dict(inferred_camera=[3, 18]),
                                           metadata, records)

        self.assertEqual(check(saved)["active_count"], 15)
        self.assertEqual(restart_focus(saved), (76, 100))
        for offset in (10, 0x8a3, UNITS+14*STRIDE+44, UNITS+15*STRIDE, 0x30a3,
                       META+1, META+2, META+3, META+5, META+9, META+10, META+18, SLOT_BASE+7):
            changed = saved.copy()
            changed[offset] ^= 1
            with self.subTest(at=hex(offset)), self.assertRaises(AssertionError):
                check(changed)
            if META <= offset < META+10:
                with self.assertRaises(AssertionError):
                    restart_focus(changed)
        geometry["actors"] = actors[:-1]
        with self.assertRaises(AssertionError):
            check(saved)

    def test_east_wait_requires_the_verified_walk_and_preserves_the_destination(self):
        from fd2_wait_evidence import route, wait_save
        from run_original_end_turn import UNITS, META
        from verify_fd2_reinforcements import walk_source

        self.assertEqual([key for _, key in route(east=True)], [
            "RIGHT", "ENTER", None, "RIGHT", "RIGHT", "ENTER", "DOWN", "ENTER", "LEFT"])
        data = bytearray(0x59cb)
        data[META] = 4
        data[UNITS:UNITS+2] = bytes((9, 12))
        data[UNITS+6] = 2
        wait_save(data, east=True)
        for at in (META, UNITS, UNITS+1, UNITS+5, UNITS+6):
            bad = data.copy()
            bad[at] ^= 1
            with self.assertRaises(AssertionError):
                wait_save(bad, east=True)
        receipt = dict(directory="walk", walk_frames=88, result="saved_turn_3",
                       report_sha256="actions", turns=[dict(turn=2, save_sha256="measured")])
        with patch("verify_fd2_reinforcements.verify", return_value=(receipt, {})):
            saved, verified = walk_source(Path("walk"), None, None, None)
            self.assertEqual(saved, Path("walk/turn-003.SAV"))
            self.assertEqual(verified["save_sha256"], "measured")
            receipt.pop("walk_frames")
            with self.assertRaises(AssertionError):
                walk_source(Path("walk"), None, None, None)

    def test_neighbor_requires_full_sprite_full_tile_and_matching_actor(self):
        from fd2_reinforcement_evidence import check_neighbor, neighbor_oracle, overlap_match
        from run_original_battle_menu import match_indexed

        tile, sprite = Image.new("P", (24, 24), 1), Image.new("P", (24, 24))
        for image in (tile, sprite):
            image.putpalette([0, 0, 0, 32, 48, 64, 128, 132, 136]+[0]*759)
        sprite.paste(2, (2, 1, 22, 23))
        frame = Image.new("RGB", (320, 200))
        frame.paste(tile.convert("RGB"), (52, 28))
        frame.paste((128, 132, 136), (54, 47, 74, 69))
        self.assertTrue(overlap_match(frame, tile, (52, 28), sprite))
        for point in ((52, 28), (53, 50), (54, 47), (73, 68)):
            wrong = frame.copy()
            wrong.putpixel(point, (255, 255, 255))
            with self.subTest(point=point):
                self.assertFalse(overlap_match(wrong, tile, (52, 28), sprite))
        target = dict(world=[10, 12], focus_screen=[52, 28], below=96)
        cursor = tile.copy()
        assets = dict(palette=cursor.getpalette(), cursor=cursor)
        with patch("fd2_reinforcement_evidence.sheet_frame", return_value=sprite):
            frames = neighbor_oracle(target, assets, {"icons": None}).cursor_frames
        self.assertEqual([n for n, _ in frames], [0, 1, 2])
        self.assertFalse(match_indexed(frame, cursor, (52, 28))["ok"])
        for _, combo in frames:
            self.assertEqual(combo.size, (24, 42))
            self.assertTrue(match_indexed(frame, combo, (52, 28))["ok"])
        actor = dict(unit=96, flags=0, position=[10, 13])
        check_neighbor(target, dict(units=[actor]))
        for bad in ([], [dict(actor, flags=1)], [dict(actor, unit=97)],
                    [actor, dict(actor, position=[10, 12])]):
            with self.assertRaises(AssertionError):
                check_neighbor(target, dict(units=bad))

    def test_resume_rechecks_each_preceding_original_and_rejects_defeat(self):
        from verify_fd2_reinforcements import resume_source

        def receipt(turn):
            return dict(directory=str(turn), result=f"saved_turn_{turn+1}", report_sha256="record",
                        turns=[dict(turn=turn, save_sha256=str(turn+1))])

        old, new = Path("north"), Path("east")
        with patch("verify_fd2_reinforcements.verify", side_effect=[(receipt(2), {}), (receipt(3), {})]) as check:
            file, last = resume_source([old, new], Path("first-end.SAV"), None, None)
            self.assertEqual(check.call_args_list[1].args[:4], (new, "original", None, old/"turn-003.SAV"))
            self.assertEqual((file, last["restart_turn"]), (new/"turn-004.SAV", 4))
        with patch("verify_fd2_reinforcements.verify", return_value=(dict(receipt(2), result="defeat_returned_title"), {})):
            with self.assertRaises(AssertionError):
                resume_source([old], None, None, None)

    def test_wait_route_includes_cancel_and_disabled_save(self):
        from fd2_wait_evidence import route, wait_save
        from run_original_end_turn import UNITS, META
        from verify_fd2_reinforcements import route as turns

        walk = list(route())
        self.assertEqual([key for _, key in walk], [
            "RIGHT", "ENTER", None, "UP", "UP", "ENTER", "ESC", "UP", "UP", "ENTER",
            "DOWN", "ENTER", "LEFT", "ENTER", "ENTER", "LEFT", "ESC", "ESC"])
        turn = dict(turn=2, story=[], rewards=[], save_target=dict(key="LEFT"))
        self.assertEqual(list(turns([turn], walk=True))[3:3+len(walk)], walk)
        self.assertEqual(list(turns([turn]))[3], ("end-002-menu", "ENTER"))
        data = bytearray(0x59cb)
        data[META] = 3
        data[UNITS:UNITS+2] = bytes((7, 12))
        data[UNITS+6] = 2
        wait_save(data)
        for at, value in ((META, 2), (UNITS+1, 14), (UNITS+5, 1), (UNITS+5, 128),
                          (UNITS+6, 1), (UNITS+7, 9)):
            wrong = data.copy()
            wrong[at] = value
            with self.subTest(at=at, value=value), self.assertRaises(AssertionError):
                wait_save(wrong)

    def test_settlement_slot_preserves_other_slots_and_active_bytes(self):
        from fd2_settlement_evidence import manual_state, differences
        from fd2_transition_oracle import ROSTER_SIZE, SLOT_BASE, SLOT_STRIDE, write_manual_slot
        from run_original_end_turn import META, UNITS, STRIDE

        data = bytearray(0x59cb)
        data[META+10:META+18] = bytes((232, 3, 0, 0, 0, 1, 1, 1))
        data[UNITS-1] = 0x55
        data[SLOT_BASE+SLOT_STRIDE] = 0x81
        roster = data[0x8a3:UNITS]
        for i, (raw, identity) in enumerate(zip((0, 1, 2, 3, 12), (0, 9, 4, 30, 1))):
            roster[i*STRIDE+6:i*STRIDE+9] = bytes((2, identity, identity))
            data[UNITS+raw*STRIDE+6:UNITS+raw*STRIDE+9] = bytes((2, identity, identity))
        data[UNITS+66] = roster[66] = roster[64] = 42
        before = checksum(data)
        state = dict(stage=1, count=5, roster=bytes(roster), resource=1000, options=bytes((1, 0, 1, 1)))
        saved = write_manual_slot(before, state, 0)
        self.assertEqual(manual_state(before, saved), state)
        self.assertEqual(differences(before, before), [])
        for at in (0, META, UNITS, SLOT_BASE+7, SLOT_BASE+64, SLOT_BASE+STRIDE+8, SLOT_BASE+ROSTER_SIZE-1,
                   SLOT_BASE+ROSTER_SIZE, SLOT_BASE+ROSTER_SIZE+2, SLOT_BASE+ROSTER_SIZE+6,
                   SLOT_BASE+ROSTER_SIZE+10, SLOT_BASE+SLOT_STRIDE, SLOT_BASE+3*SLOT_STRIDE):
            changed = bytearray(saved)
            changed[at] ^= 1
            with self.subTest(at=hex(at)), self.assertRaises(AssertionError):
                manual_state(before, checksum(changed))
        with self.assertRaises(AssertionError):
            manual_state(before, saved[:-1]+bytes((saved[-1] ^ 1,)))

    def test_scroll_pairing_keeps_missing_frames_and_palette_errors(self):
        from analyze_fd2_intro_scroll import compare

        # 在插入段两侧只用确实采到的相同位置。切入前同一帧重复时取最后一次。
        a = [dict(y=y, palette=101, elapsed_100ns=t*10000)
             for y, t in ((26, 1), (26, 5), (25, 10), (24, 47))]
        b = [dict(d) for d in (a[0], a[-1])]
        b[0]["palette"] = 102
        result = compare(a, b)
        self.assertEqual(result["common"], 2)
        self.assertEqual(result["different_palettes"], [26])
        self.assertIn(25, result["sdl"]["missing"])
        self.assertEqual(result["windows"][-2], dict(y=25, measured=True, original_ms=42,
                                                     sdl_ms=46, delta_ms=-4))
        self.assertFalse(compare(a, b[:1])["windows"][-2]["measured"])
        with self.assertRaisesRegex(AssertionError, "no paired"):
            compare(a, [])
        for wrong in ([a[0], a[0]], [a[-1], dict(a[0], elapsed_100ns=1000000)]):
            with self.assertRaisesRegex(AssertionError, "out-of-order"):
                compare(wrong, b)

    def test_truncated_capture_cannot_be_used_as_complete(self):
        from run_original_battle_animation import series_index

        for limit in (1, 3601, 600.5):
            with self.assertRaises(ValueError):
                series_index(Path.cwd(), {}, {}, 42, frame_limit=limit)
        for reason in ("time_limit", "frame_limit"):
            summary = dict(ok=True, backend="WGC-HWND-session", pid=42, hwnd="0x42",
                           ready_published=True, session_started=True, stop_reason=reason,
                           hresult=0, color_filter=False)
            with self.assertRaisesRegex(AssertionError, "stop"):
                series_index(Path.cwd(), summary, {"hwnd": "0x42"}, 42, frame_limit=3600)

    def test_first_end_preserves_non_position_bytes(self):
        from fd2_turn_evidence import META, STRIDE, UNITS, verify_turn_two

        data = bytearray(0x59cb)
        data[META:META+10] = bytes((1, 12, 0, 0, 13, 6, 14, 6, 1, 4))
        data[UNITS:UNITS+2] = bytes((7, 14))
        data[UNITS+9*STRIDE+5] = 1
        data[0x59c6] = 0xa7
        before = checksum(data)
        data[META] = 2
        for i in (4, 5, 6, 7, 8, 10, 11):
            data[UNITS+i*STRIDE] = i
        self.assertEqual(len(verify_turn_two(before, checksum(data))["moves"]), 7)
        for offset in (0x59c6, 937, 0x8a3, 0x30a3, UNITS+1, UNITS+9*STRIDE, UNITS+4*STRIDE+64,
                       META+3, META+9, META+10, META):
            altered = data.copy()
            altered[offset] ^= 1
            with self.subTest(offset=hex(offset)), self.assertRaises(AssertionError):
                verify_turn_two(before, checksum(altered))
        for x in (0, 24):
            data[UNITS+4*STRIDE] = x
            with self.assertRaisesRegex(AssertionError, "movement"):
                verify_turn_two(before, checksum(data))

    def test_ai_and_music_order(self):
        from fd2_turn_evidence import verify_sdl_sequence

        def music(track, reason):
            return f"music request: stage=0 track={track} reason={reason} available=1"

        lines = [music(-1, "continue-stop"), music(19, "continue"),
                 "field end turn: turn=1 phase=2 remaining=4",
                 "field phase: turn=1 phase=1 remaining=0",
                 music(-1, "phase-stop"), music(12, "enemy"),
                 "field phase: turn=1 phase=0 remaining=7"]
        lines.extend(f"field result query: stage=0 result=0 caller=ai actor={i}" for i in (4, 5, 6, 7, 8, 10, 11))
        lines.extend([music(-1, "phase-stop"), music(19, "player"), "field phase: turn=2 phase=2 remaining=4"])
        self.assertEqual(verify_sdl_sequence("\n".join(lines))["actors"][-1], 11)
        for i in (2, 4, 7, 12, -1):
            with self.subTest(index=i), self.assertRaises(AssertionError):
                verify_sdl_sequence("\n".join(lines[:i] + lines[i+1:] if i >= 0 else lines[:-1]))
        lines[7], lines[8] = lines[8], lines[7]
        with self.assertRaisesRegex(AssertionError, "AI order"):
            verify_sdl_sequence("\n".join(lines))

    def test_reinforcement_order_and_unrelated_bytes(self):
        from fd2_reinforcement_evidence import STRIDE, UNITS, META, check_turn

        actors = [(2, i) for i in (0, 9, 4, 30)] + [(0, 96)]*8 + [(2, 1), (0, 100)]
        data = dict(rosters={3: actors[:12], 4: actors})
        saved = bytearray(0x59cb)
        saved[META:META+10] = bytes((3, 12, 0, 0, 11, 8, 14, 8, 3, 4))
        for i, pair in enumerate(actors[:12]):
            saved[UNITS+i*STRIDE+6:UNITS+i*STRIDE+8] = bytes(pair)
            if i < 4:
                saved[0x8a3+i*STRIDE+7] = pair[1]
        before = checksum(saved)
        self.assertEqual(check_turn(before, 3, data)["focus"], [8, 14])
        saved[META:META+2] = bytes((4, 14))
        saved[META+9] = 5
        saved[0x8a3+4*STRIDE+7] = 1
        for i in (12, 13):
            saved[UNITS+i*STRIDE+6:UNITS+i*STRIDE+8] = bytes(actors[i])
        self.assertEqual(check_turn(checksum(saved), 4, data, before)["roster"], 5)
        for offset in (UNITS+12*STRIDE+7, UNITS+13*STRIDE+6, UNITS+14*STRIDE, 937, 0x8a3+4*STRIDE+7,
                       0, 0x8a3+3*STRIDE, 0x30c2, META+1, META+7, META+9, 0x312b, 0x59c6):
            altered = saved.copy()
            altered[offset] ^= 1
            with self.subTest(offset=hex(offset)), self.assertRaises(AssertionError):
                check_turn(checksum(altered), 4, data, before)

    def test_counter_wait_requires_order_and_legal_growth(self):
        from fd2_reinforcement_evidence import CounterReward

        def page(_original, _assets, _actor, events):
            return [events[-1]]

        def match(frame, expected, _assets):
            if frame == (expected["fragment"], expected["value"]):
                return dict(fragment=frame[0])

        with patch("fd2_reinforcement_evidence.reward_pages", page), \
                patch("fd2_reinforcement_evidence.reward_match", match):
            reward = CounterReward(None, {}, [6, 8, 4, 6, 2, 3, 8, 12, 0, 0, 255], 0, 42)
            self.assertIsNone(reward.accept((490, 7)))
            self.assertIsNotNone(reward.accept((489, 0)))
            self.assertTrue(reward.pending)
            for frame in ((489, 0), (490, 8), (490, 5), (491, 4)):
                self.assertIsNone(reward.accept(frame))
            for frame in ((490, 7), (491, 4), (492, 2), (493, 11)):
                self.assertIsNotNone(reward.accept(frame))
            self.assertFalse(reward.pending)
            self.assertIsNone(reward.accept((493, 11)))

    def test_one_unrelated_pixel_cannot_be_explained_by_idle_phase(self):
        from analyze_fd2_opening_frames import explain
        from verify_fd2_reinforcements import compare_frames

        left = Image.new("RGB", (320, 200))
        right = left.copy()
        right.putpixel((12, 8), (1, 2, 3))
        options = {i: [((12, 8), image.crop((12, 8, 13, 9)))] for i, image in enumerate((left, right))}
        self.assertEqual(explain(left, right, [("idle", options)])["remaining_pixels"], 0)
        right.putpixel((319, 199), (1, 0, 0))
        self.assertEqual(explain(left, right, [("idle", options)])["remaining_pixels"], 1)
        result = compare_frames({"a": left, "b": left}, {"a": right, "c": right})
        self.assertEqual(result["different"][0]["pixels"], 2)
        self.assertEqual((result["original_only"], result["sdl_only"]), (["b"], ["c"]))

    def test_level_and_herb_must_match_saved_records(self):
        from fd2_reinforcement_evidence import META, UNITS, verify_reward_writes

        before = bytearray(0x59cb)
        before[META+1] = 1
        before[UNITS+6:UNITS+8] = bytes((2, 1))
        before[UNITS+10:UNITS+26] = bytes((64, 32, 64, 128)) + bytes((128, 255))*6
        after = before.copy()
        after[UNITS+14:UNITS+16] = bytes((0, 192))
        after[UNITS+0x21] = 1
        after[UNITS+0x37] = 7
        events = [[1, 0, 432, 192], [1, 42, 489, 0], [1, 42, 490, 7]]
        verify_reward_writes(before, after, events)
        gold = after.copy()
        gold[META+10:META+14] = (1000).to_bytes(4, "little")
        verify_reward_writes(before, gold, [[1, 0, 435, 1000]])
        with self.assertRaisesRegex(AssertionError, "gold"):
            verify_reward_writes(before, gold, events)
        for offset in (11, 14, 15, 17, 0x21, 0x37, 0x38):
            wrong = after.copy()
            wrong[UNITS+offset] ^= 1
            with self.subTest(offset=hex(offset)), self.assertRaises(AssertionError):
                verify_reward_writes(before, wrong, events)

    def test_retreat_requires_four_waits_and_ally_side_change(self):
        from fd2_reinforcement_evidence import (BattleNotices, META, STRIDE, UNITS, reward_key,
                                                verify_reward_writes)

        pages = [dict(fragment=7, portrait_id=i, token_offset=k, border_position=(5, 2))
                 for i, k in ((1, 15), (3, 45), (1, 61), (3, 94))]
        notices = BattleNotices(None, {"dialog_top": None}, dict(retreat=pages), 6)
        records = []
        with patch("fd2_reinforcement_evidence.match_indexed", return_value=dict(ok=True)), \
                patch("fd2_reinforcement_evidence.page_match",
                      side_effect=lambda k, page, _: page if page["token_offset"] == k else None):
            for k in (15, 45, 61, 94):
                records.append(reward_key(notices.accept(k)))
                if k != 94:
                    self.assertTrue(notices.pending)
                    self.assertIsNone(notices.accept(k))
        self.assertFalse(notices.pending)
        before = bytearray(0x59cb)
        before[META+1] = 14
        first, ally = UNITS+12*STRIDE, UNITS+13*STRIDE
        before[first+6:first+8] = bytes((2, 1))
        before[ally+6:ally+8] = bytes((2, 3))
        before[ally+64] = 54
        after = before.copy()
        after[first+5] = 1
        after[ally+6] = 1
        verify_reward_writes(before, after, records)
        verify_reward_writes(after, after, [])
        for bad in ([], records[:-1], records[::-1], records*2):
            with self.assertRaisesRegex(AssertionError, "retreat"):
                verify_reward_writes(before, after, bad)
        for offset in (first+5, first+7, ally+6, ally+7):
            wrong = after.copy()
            wrong[offset] ^= 1
            with self.subTest(offset=offset), self.assertRaisesRegex(AssertionError, "retreat"):
                verify_reward_writes(before, wrong, records)
        both_hidden = before.copy()
        both_hidden[first+5] = both_hidden[ally+5] = 1
        with self.assertRaisesRegex(AssertionError, "retreat"):
            verify_reward_writes(before, both_hidden, records)
        with self.assertRaisesRegex(AssertionError, "retreat"):
            verify_reward_writes(after, after, records)

    def test_scanline_diagnosis_rejects_ambiguous_or_unrelated_pixels(self):
        from analyze_fd2_opening_frames import explain, scanline_variants

        patches = [Image.new("RGB", (24, 24), color) for color in ("red", "green", "blue")]
        options = scanline_variants(patches, (4, 4))
        original = Image.new("RGB", (320, 200))
        original.paste(patches[0], (4, 4))
        candidate = original.copy()
        original.paste(patches[1].crop((0, 0, 24, 8)), (4, 4))
        result = explain(original, candidate, [("sprite", options)])
        self.assertEqual(result["remaining_pixels"], 0)
        self.assertEqual(result["changes"][0]["original"], "1 to 0 at row 8")
        duplicated = dict(options, ambiguous=options[0])
        self.assertEqual(explain(original, candidate, [("sprite", duplicated)])["remaining_pixels"], 192)
        candidate.putpixel((4, 24), (1, 2, 3))
        self.assertEqual(explain(original, candidate, [("sprite", options)])["remaining_pixels"], 193)

    def test_water_requires_one_complete_phase_per_frame(self):
        from analyze_fd2_opening_frames import Field

        field = Field.__new__(Field)
        field.colors = [(i, 0, 0) for i in range(16)]
        field.water_pixels = lambda *_: [(0, 0, 15), (1, 0, 0)]
        src = Image.new("RGB", (2, 1))
        src.putpixel((0, 0), field.colors[15])
        dst = Image.new("RGB", (2, 1))
        dst.putpixel((1, 0), field.colors[1])
        predicted = src.copy()
        result = field.apply_water(None, None, src, dst, predicted)
        self.assertEqual((result["original"], result["sdl"]), (0, 1))
        self.assertEqual(predicted.tobytes(), dst.tobytes())
        dst.putpixel((0, 0), field.colors[1])
        self.assertIsNone(field.apply_water(None, None, src, dst, predicted))

    def test_no_input_permitted_during_automatic_return(self):
        from fd2_opening_evidence import check_window_steps

        receipt = dict(pid=1, backend="PostMessageW HWND", hwnd="0x1234", ok=True, down_tick_ms=1000, key_down_sent=True,
                       key_up_sent=True, foreground_guard_ok=True, noactivate_verified=True)
        events = [dict(pid=1, key="ENTER", time=1, delivery=receipt)]
        steps = [("armed", None), ("defeat", "ENTER"), ("game-over", None), ("title", None)]
        points = [dict(kind="checkpoint", pid=1, name=name, time=2*i) for i, (name, _) in enumerate(steps)]
        points[0]["series_frame"] = dict(arrival_tick_ms=950)
        points[1]["series_frame"] = dict(arrival_tick_ms=1100)
        report = dict(kind="original", processes=[dict(pid=1, cleaned=True, forced_cleanup=False, exit_code=0)],
                      checkpoints=points, inputs=events)
        rows = [dict(**events[0], accepted=True, transport_ok=True)]
        self.assertEqual(check_window_steps(report, rows, steps), points)
        points[1]["series_frame"]["arrival_tick_ms"] = 990
        with self.assertRaisesRegex(AssertionError, "stale WGC"):
            check_window_steps(report, rows, steps)
        points[1]["series_frame"]["arrival_tick_ms"] = 1100
        points[0]["series_frame"]["arrival_tick_ms"] = 1010
        with self.assertRaisesRegex(AssertionError, "not ready"):
            check_window_steps(report, rows, steps)
        points[0]["series_frame"]["arrival_tick_ms"] = 950
        points[-1]["time"] = points[-2]["time"]
        with self.assertRaisesRegex(AssertionError, "non-increasing"):
            check_window_steps(report, rows, steps)
        points[-1]["time"] = 6
        events.append(dict(events[0], time=5))
        rows.append(dict(rows[0], time=5))
        with self.assertRaises(AssertionError):
            check_window_steps(report, rows, steps)

    def test_restart_only_uses_the_last_finished_save(self):
        from verify_fd2_reinforcements import saved_prefix

        points = [dict(name="end-002-save-saved-browse", time=10), dict(name="end-003-menu", time=12)]
        events = [dict(time=9), dict(time=10)]
        report = dict(kind="sdl", collected=False, error="incomplete", checkpoints=points, inputs=events,
                      turns=[dict(turn=2, next_turn=3, output_sha256="saved"), dict(turn=3, input_sha256="saved")])
        earlier, rows = saved_prefix(report, events)
        self.assertEqual(earlier["checkpoints"], points[:1])
        self.assertEqual((rows, earlier["inputs"]), (events[:1], events[:1]))
        self.assertFalse(earlier["collected"])
        self.assertEqual(len(report["turns"]), 2)
        for bad in (dict(report, kind="original"), dict(report, collected=True),
                    dict(report, turns=report["turns"][:1]), dict(report, error="")):
            with self.assertRaises(AssertionError):
                saved_prefix(bad, events)
        report["turns"][1]["input_sha256"] = "different"
        with self.assertRaises(AssertionError):
            saved_prefix(report, events)
