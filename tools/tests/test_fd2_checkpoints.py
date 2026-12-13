"""逐关清单和事件回执的合成反例，不需原版资源或图形设备。"""
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT/"tools"))
try:
    import PIL
except ModuleNotFoundError:
    PIL = None


@unittest.skipUnless(PIL, "原版回执解析需要 Pillow")
class Checkpoints(unittest.TestCase):
    def folder(self):
        out = ROOT/"build/test-artifacts/runs"
        out.mkdir(exist_ok=True, parents=True)
        temp = tempfile.TemporaryDirectory(prefix="fd2-index-", dir=out)
        self.addCleanup(temp.cleanup)
        return Path(temp.name)

    def graph(self):
        return dict(id="repeat", entry="start", entries={"cancel": "escape"}, nodes=[
            dict(id="start", op="choose", args=[2], on={"yes": "start", "no": "end", "error": "end"}),
            dict(id="escape", op="cancel", args=[], on={"next": "end"}),
            dict(id="end", op="end", args=[], on={}),
            dict(id="lost", op="unreachable", args=[], on={})])

    def test_distinguish_choices_and_errors_across_multiple_entries(self):
        from audit_fd2_checkpoints import flow_scope
        result = flow_scope(self.graph())
        self.assertEqual(result["nodes"], 3)
        self.assertEqual(result["disconnected"], ["lost"])
        self.assertEqual(result["decisions"][0]["exits"], {"yes": "start", "no": "end"})
        self.assertEqual(result["errors"], [["start", "end"]])
        self.assertEqual(result["terminals"], ["end"])

    def test_reject_duplicate_and_dangling_node(self):
        from audit_fd2_checkpoints import flow_scope
        graph = self.graph()
        graph["nodes"].append(graph["nodes"][0])
        with self.assertRaisesRegex(ValueError, "duplicate"):
            flow_scope(graph)
        graph = self.graph()
        graph["entries"]["cancel"] = "absent"
        with self.assertRaisesRegex(ValueError, "missing target"):
            flow_scope(graph)

    def test_linked_actions_preserve_order(self):
        from audit_fd2_checkpoints import recording_codes
        self.assertEqual(recording_codes("opcode26-25-linked-chapter7", {}), [26, 25])
        self.assertEqual(recording_codes("opcode65-66", {}), [65, 66])
        self.assertEqual(recording_codes("chapter29-drops", dict(attacks=[dict(opcode=i) for i in [73, 77, 78]])),
                         [73, 77, 78])
        with self.assertRaises(ValueError):
            recording_codes("unknown", {})

    def test_archive_rejects_duplicate_escape_and_content_change(self):
        from audit_fd2_checkpoints import manifest, sha
        out = self.folder()
        digests = {}
        for name in ("fixture.sav", "report.json"):
            (out/name).write_bytes(name.encode())
            digests[name] = sha(out/name)
        sums = out/"SHA256SUMS"
        lines = [f"{digest}  {name}\n" for name, digest in digests.items()]
        sums.write_text("".join(lines), encoding="utf-8")
        self.assertEqual(manifest(out), digests)
        for change in (lines[0], "0"*64+"  ../outside\n"):
            sums.write_text("".join(lines)+change, encoding="utf-8")
            with self.assertRaises(ValueError):
                manifest(out)
        sums.write_text("".join(lines), encoding="utf-8")
        (out/"fixture.sav").write_bytes(b"changed")
        with self.assertRaises(ValueError):
            manifest(out)

    def test_duplicate_pages_keep_new_occurrence(self):
        from verify_fd2_event_checkpoints import acknowledgements
        pages = [["story", 4, x] for x in [15, 25, 15, 25]]
        acks = [dict(signature=p, key="ENTER", choice_no=False) for p in pages]
        report = dict(dialogue_pages=pages, resource_acknowledgements=acks)
        self.assertEqual(acknowledgements(report), [["story", 4], ["story", 4]])
        acks[0]["choice_no"] = True
        with self.assertRaisesRegex(ValueError, "answer"):
            acknowledgements(report)
        acks[0]["choice_no"] = False
        acks.pop()
        with self.assertRaisesRegex(ValueError, "order"):
            acknowledgements(report)

    def test_nested_loot_binds_item_and_not_only_fragment(self):
        from verify_fd2_event_checkpoints import acknowledgements
        ack = dict(signature=["loot", 4, 432, 13, 13], choice_no=False, key="ENTER")
        report = dict(dialogue_pages=[], resource_acknowledgements=[ack])
        self.assertEqual(acknowledgements(report), [["loot", 432, 13]])
        ack["signature"][-1] = 11
        with self.assertRaises(ValueError):
            acknowledgements(report)

    def test_victory_requires_stage_dialogue_and_unchanged_save(self):
        from verify_fd2_event_checkpoints import terminal_reason
        end = dict(name="victory-fragment8", kind="resource_proven_opening_wait",
                   stage=26, fragment=8, text=dict(ok=True))
        report = dict(checkpoints=[end], unchanged_save_through_victory=True)
        self.assertEqual(terminal_reason(report, 26, 64), "victory")
        for altered in [dict(stage=25), dict(fragment=7), dict(text=dict(ok=False)), dict(name="other")]:
            with self.assertRaises(ValueError):
                terminal_reason(dict(report, checkpoints=[dict(end, **altered)]), 26, 64)
        with self.assertRaises(ValueError):
            terminal_reason(dict(report, unchanged_save_through_victory=False), 26, 64)

    def test_disabled_save_is_not_victory(self):
        from verify_fd2_event_checkpoints import terminal_reason
        report = dict(save_disabled=True, checkpoints=[dict(name="turn-002-secondary-disabled", kind="menu")])
        self.assertEqual(terminal_reason(report, 4, 19), "save-disabled")
        with self.assertRaises(ValueError):
            terminal_reason(report, 26, 64)

    def test_late_unacknowledged_page_and_wrong_order(self):
        from verify_fd2_event_checkpoints import late_notices
        points = [dict(name="boss-story-page-"+str(i), signature=["story", 8, n]) for i, n in enumerate([43, 50])]
        acks = [dict(signature=points[0]["signature"], choice_no=False, key="ENTER")]
        report = dict(checkpoints=points, resource_acknowledgements=acks)
        self.assertEqual(late_notices(report, [83]), [["story", 8]])
        points.reverse()
        with self.assertRaises(ValueError):
            late_notices(report, [83])

    def test_gate_requires_all_recorded_banners(self):
        from verify_fd2_event_checkpoints import META, callback_sequence
        source = bytearray(META+3)
        source[META] = 1
        report = dict(case="cell-75-schedule", checkpoints=[dict(name="move-selection", cursor=dict(raw_actor=1))],
                      native_round_banners=[dict(turn=t) for t in range(2, 6)])
        calls = callback_sequence(report, source, [75], 0)
        self.assertEqual([v[0] for v in calls], [75]+[74, 76]*4)
        self.assertEqual(sum(v[3] for v in calls), 4)
        report["native_round_banners"].pop()
        with self.assertRaises(ValueError):
            callback_sequence(report, source, [75], 0)

    def test_wrong_target_or_drop_cannot_prepare_kill(self):
        from verify_fd2_event_checkpoints import META, STRIDE, UNITS, trigger
        source = bytearray(META+3)
        source[META:META+3] = bytes([1, 2, 26])
        target = UNITS+STRIDE
        source[target:target+2] = bytes([2, 3])
        source[target+49:target+52] = bytes([2, 64, 0])
        source[target+64] = 1
        report = dict(checkpoints=[dict(name="move-selection", cursor=dict(raw_actor=0)),
                                  dict(name="target-final", cursor=dict(raw_actor=1, world=[2, 3]))])
        self.assertEqual(trigger(report, source, [64], 0), (0, 1, 0))
        with self.assertRaises(ValueError):
            trigger(report, source, [65], 0)
        source[target+64] = 2
        with self.assertRaises(ValueError):
            trigger(report, source, [64], 0)

    def test_distinguish_fields_at_different_commit_points(self):
        from verify_fd2_event_checkpoints import compare_state
        old = dict(stage=1, roster=3, events=[], schedule=[], inventory=["e0"], units=[[2, 7, 4, 1, 90]])
        new = dict(old, events=[1], inventory=["00"], units=[[2, 7, 1, 1, 0], [0, 1, 0, 0, 1]])
        self.assertFalse(compare_state(old, old))
        self.assertEqual(compare_state(old, new), dict(hp=[[0, 90, 0]], flags=[[0, 4, 1]], count=[1, 2],
                                                      inventory=[["e0"], ["00"]], events=[[], [1]]))

    def test_merge_rejects_repeated_results_wrong_stage_and_wrong_input(self):
        from audit_fd2_checkpoints import observations
        path = self.folder()/"test.json"
        key = "stage.000.action.065"
        another = "stage.001.action.065"
        ref = dict(manifest_sha256="m", fixture_sha256="sha", stage=0, actions=[65], issues=[], saves=[])
        data = dict(recordings=dict(case=ref), stages=[dict(routes=[key]), dict(routes=[another])])
        step = dict(input="fixture.sav", sha256="sha", bindings=[key])
        row = dict(steps=[step], actions=[65], manifest="m", stage=0, actual=[], expected=[], notices_match=True)
        result = dict(probe_sha256="a"*64, failures={}, cases=dict(case=row))
        path.write_text(json.dumps(result), encoding="utf-8")
        self.assertEqual(observations(data, [path])["missing_bindings"], [another])
        with self.assertRaisesRegex(ValueError, "duplicate"):
            observations(data, [path, path])
        for change in (dict(bindings=[another]), dict(sha256="changed")):
            row["steps"] = [dict(step, **change)]
            path.write_text(json.dumps(result), encoding="utf-8")
            with self.assertRaises(ValueError):
                observations(data, [path])


if __name__ == "__main__":
    unittest.main()
