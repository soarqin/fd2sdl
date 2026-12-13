"""结算翻页需要匹配的按键和完整的两页，演出调用必须严格有序。"""
from copy import deepcopy
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
from audit_fd2_story_timing import measure, same_reference, summarize
from audit_fd2_flow_trace import inventory
from verify_fd2_scene_waits import check_flashes, check_movie, check_transition_finish


class TimingTest(unittest.TestCase):
    def setUp(self):
        checkpoints = [dict(name=f"story-{i:02}", time=t, pid=77, raw_sha256="f"*64,
                            text=dict(ok=True, bad_pixels=0)) for i,t in enumerate((1, 2.35))]
        delivery = dict(ok=True, backend="PostMessageW HWND", kind="key", key_down_sent=True, key_up_sent=True,
                        foreground_guard_ok=True, noactivate_verified=True, pid=77,
                        down_tick_ms=1025, up_tick_ms=1160)
        key = dict(pid=77, key="ENTER", delivery=delivery, post_release_settle_ms=250)
        self.report = dict(checkpoints=checkpoints, processes=[dict(pid=77)], inputs=[key])

    def test_delivery_before_retry(self):
        self.report["checkpoints"].insert(1, dict(name="story-01-wgc-retry-1", error="blank"))
        pages, elapsed = measure(self.report)
        self.assertEqual([p[0] for p in pages], ["story-00","story-01"])
        self.assertEqual(elapsed, [dict(down=1025, up=1160, recognized=2350,
                                        elapsed=1325, retries=1, release_wait=250)])

    def test_invalid_key_or_owner(self):
        for patch in (dict(pid=71), dict(key_up_sent=False), dict(up_tick_ms=2351),
                      dict(foreground_guard_ok=False), dict(noactivate_verified=False),
                      dict(down_tick_ms=2500), dict(backend="other")):
            r = deepcopy(self.report)
            r["inputs"][0]["delivery"].update(patch)
            with self.assertRaises(ValueError):
                measure(r)
        for keys in ([], self.report["inputs"]*2):
            with self.assertRaises(ValueError):
                measure(dict(self.report, inputs=keys))

    def test_bad_page_or_missing_retry(self):
        for values in (dict(name="story-03"), dict(raw_sha256=""), dict(pid=78),
                       dict(text=dict(ok=True, bad_pixels=1))):
            r = deepcopy(self.report)
            r["checkpoints"][-1].update(values)
            with self.assertRaises(ValueError):
                measure(r)
        self.report["checkpoints"].insert(1, dict(name="story-01-wgc-retry-2", error="blank"))
        with self.assertRaises(ValueError):
            measure(self.report)

    def test_prior_comparison_is_separate(self):
        times = {k:dict(retries=0) for k in ("current", "prior", "original")}
        route = dict(inputs=dict(original="a"),
                     samples=[dict(times=times, delta=d, prior_delta=p)
                              for d,p in [(500,520),(600,-600),(-700,-650),(800,400)]])
        result = summarize([route])
        self.assertEqual((result["above_500"],result["same_direction_above_500"]), (3,1))
        with self.assertRaises(ValueError):
            summarize([route,route])

    def test_legacy_ending_requires_the_same_raw_report(self):
        old = dict(source=dict(terminal=True), original=dict(report_sha256="a", save_sha256="b"))
        new = deepcopy(old)
        new["original"]["cards"] = {"credits-first": 1, "credits-last": 2}
        self.assertTrue(same_reference(new, old))
        for key in ("report_sha256", "save_sha256"):
            altered = deepcopy(old)
            altered["original"][key] = "other"
            self.assertFalse(same_reference(new, altered))
        prior = deepcopy(new)
        prior["original"]["cards"]["credits-first"] = 0
        self.assertFalse(same_reference(new, prior))
        new["source"]["terminal"] = old["source"]["terminal"] = False
        self.assertFalse(same_reference(new, old))

    def test_cinematic_order_and_wait(self):
        expected = [("cin_present", []), ("delay_ticks", [3]), ("clear_keys", [])]
        nodes = {0:dict(op="text", args=[9], on=dict(next=1)), 4:dict(op="text", args=[10])}
        nodes.update({i:dict(op=op, args=args, on=dict(next=i+1)) for i,(op,args) in enumerate(expected,1)})
        self.assertEqual(len(check_movie(nodes,expected)), 3)
        for wrong in (expected[::-1], expected[:-1], [expected[0],("delay_ticks",[2]),expected[2]]):
            with self.assertRaises(ValueError):
                check_movie(nodes,wrong)

    def test_credits_restart_fragment_and_nested_delay(self):
        scene = {0: dict(op="text", args=[10], on=dict(next=1)),
                 1: dict(op="call_transition_finish", args=[], on=dict(next=2)),
                 2: dict(op="text", args=[0])}
        expected = [("call_transition_finish", [])]
        self.assertEqual(len(check_movie(scene, expected, 10, following=0)), 1)
        with self.assertRaises(ValueError):
            check_movie(scene, expected, 10)
        tail = {"delay_initial": dict(op="delay", args=[500], on=dict(next="part")),
                "part": dict(op="palette_add", args=[0, 255, 0], on=dict(next="done")),
                "done": dict(op="end")}
        events = [("delay", [500]), ("palette_add", [0, 255, 0])]
        self.assertEqual(check_transition_finish(tail, events), 2)
        for bad in (events[:-1], events[::-1], [("delay", [4]), events[-1]]):
            with self.assertRaises(ValueError):
                check_transition_finish(tail, bad)

    def test_stage26_flash_waits_are_not_brightness_steps(self):
        # sub_25052(80, ms) 从 80 到 0 每级均等待，包括最后一次写入。
        nodes = inventory()[1]["stage.source.victory.026"][2]
        expected = []
        for ms, pause in ((5, 0), (4, 500), (3, 250), (2, 100), (2, 50), (2, 0)):
            for level in range(80, -1, -1):
                expected.extend([("palette_add", [0, 255, level]), ("delay", [ms])])
            if ms == 5:
                expected.append(("text", [12]))
            if pause:
                expected.append(("delay", [pause]))
        events = check_flashes(nodes, expected)
        self.assertEqual(len(events), 977)
        self.assertEqual(sum(e["arguments"][0] for e in events if e["operation"] == "delay"), 2358)
        for index in (1, 161, 162, 325, 976):
            altered = deepcopy(nodes)
            altered[events[index]["node"]]["args"] = [0]
            with self.assertRaises(ValueError):
                check_flashes(altered, expected)


if __name__ == "__main__":
    unittest.main()
