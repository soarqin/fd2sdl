"""不依赖游戏资源的实窗时间、归属和重名判据。"""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))


class EventSeries(unittest.TestCase):
    def test_identity_dimensions_and_sequence_are_required(self):
        from audit_fd2_event_series import verify_rows
        owner = dict(pid=88, hwnd="0xa", client_width=640, client_height=400)
        ready = dict(owner, ready=True, first_index=0, wgc_timestamp_100ns=123)
        summary = dict(owner, ok=True, backend="WGC-HWND-session", session_started=True,
                       ready_published=True, frames=2, stop_reason="stop",
                       first_wgc_timestamp_100ns=123, last_wgc_timestamp_100ns=123)
        rows = [dict(owner, index=i, file=f"frame{i:05d}.png", wgc_timestamp_100ns=123,
                     arrival_tick_ms=10+i) for i in range(2)]
        self.assertEqual(verify_rows(ready, summary, rows, 88, "0xa"), (640, 400))
        for bad in (dict(index=2), dict(file="frame00000.png"), dict(pid=90), dict(hwnd="0xb"),
                    dict(client_height=480), dict(arrival_tick_ms=9), dict(wgc_timestamp_100ns=122)):
            with self.assertRaises(ValueError):
                verify_rows(ready, summary, [rows[0], dict(rows[1], **bad)], 88, "0xa")
        for bad in (dict(frames=3), dict(ok=False), dict(ready_published=False), dict(stop_reason="error")):
            with self.assertRaises(ValueError):
                verify_rows(ready, dict(summary, **bad), rows, 88, "0xa")

    def test_identical_image_outside_current_input_does_not_count(self):
        from audit_fd2_event_series import link_points
        report = dict(inputs=[dict(key="ENTER", delivery=dict(down_tick_ms=115))],
                      checkpoints=[dict(name="before", time=.110), dict(name="attack", time=.120),
                                   dict(name="after-wgc-retry-1", time=.125), dict(name="after", time=.130)])
        samples = [(0, 112, "a"), (1, 115, "a"), (2, 116, "b"), (3, 119, "a"), (4, 120, "a"),
                   (5, 121, "a"), (6, 131, "a")]
        result = link_points(report, {"attack": "a", "after": "a"}, samples)
        self.assertEqual([v["indices"] for v in result], [[3, 4], [5]])
        self.assertEqual(link_points(report, {"after": "b"}, samples), [])
        with self.assertRaisesRegex(ValueError, "missing checkpoint"):
            link_points(report, {"unknown": "a"}, samples)
        report["checkpoints"].append(dict(name="after", time=.140))
        with self.assertRaisesRegex(ValueError, "repeated checkpoint"):
            link_points(report, {"after": "a"}, samples)
        report["checkpoints"][-1]["time"] = .129
        with self.assertRaisesRegex(ValueError, "disordered"):
            link_points(report, {"after": "a"}, samples)
