"""实际测试只调用替身，不切换显示状态。"""
from pathlib import Path
import sys
import unittest
from unittest.mock import Mock, call, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fd2_display_requirement as display


def snapshot(state):
    return dict(session_query_ok=True, same_as_active_console=True, SM_REMOTESESSION=0,
                console_display=dict(ok=True, state=state), session_display=dict(ok=True, state=state))


@patch.object(display.sys, "platform", "win32")
class DisplayTest(unittest.TestCase):
    def setUp(self):
        self.api = Mock()
        self.api.desktop.return_value = {"ok": True}
        self.api.snapshot.return_value = snapshot(0)
        self.api.thread_id.return_value = 123
        self.api.set_state.return_value = {"return_value": display.ES_CONTINUOUS}
        mock_api = patch.object(display, "_windows_calls", return_value=self.api)
        mock_api.start()
        self.addCleanup(mock_api.stop)

    def test_default_never_holds_or_wakes_the_display(self):
        for state in (0, 1):
            self.api.snapshot.return_value = snapshot(state)
            record = {}
            with display.windows_display_requirement(record):
                self.assertFalse(record["requested"])
            self.assertTrue(display.display_restored(record))
            self.assertFalse(record["released"])
            self.assertFalse(display.display_restored(dict(record, wake_requested=True)))
        self.api.set_state.assert_not_called()
        self.api.reset_idle.assert_not_called()

    def test_locked_desktop_stops_before_body(self):
        self.api.desktop.return_value = {"ok": False}
        record = {}
        with self.assertRaises(RuntimeError), display.windows_display_requirement(record):
            self.fail("locked desktop")
        self.api.set_state.assert_not_called()
        self.assertFalse(display.display_restored(record))

    def test_failed_hold_does_not_inject_mouse_input(self):
        record = {}
        with self.assertRaises(RuntimeError), display.windows_display_requirement(record, hold_display=True):
            self.fail("display remained off")
        self.api.reset_idle.assert_not_called()
        self.assertEqual(self.api.set_state.call_args_list, [call(display.REQUIRED_FLAGS), call(display.ES_CONTINUOUS)])
        self.assertTrue(record["released"])

    def test_explicit_hold_released_on_interrupt(self):
        self.api.snapshot.return_value = snapshot(1)
        record = {}
        with self.assertRaises(KeyboardInterrupt), display.windows_display_requirement(record, hold_display=True):
            raise KeyboardInterrupt
        self.assertEqual(record["release"]["thread_id"], record["owner_thread_id"])
        self.assertTrue(display.display_restored(record))
