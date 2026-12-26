"""无窗口 DOSBox-X 协议、原版帧和两端比对的拒绝路径，不需要启动模拟器。"""
from io import BytesIO
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests/platform/windows"))
import dosbox_replay as replay
import dosbox_vga as vga

try:
    import PIL
except ImportError:
    PIL = None


def dac():
    return ["VGA DAC palette (RGB):"] + [
        f"{n:02x}: 000000 3f0000 003f00 00003f-010101 020202 030303 040404 "
        for n in range(0, 256, 8)]


class Protocol(unittest.TestCase):
    def test_palette_all_rows_in_order(self):
        rows = dac()
        self.assertEqual(vga.palette(rows)[:6], bytes([0, 0, 0, 63, 0, 0]))
        for bad in [rows[:-1], [*rows, rows[-1]], [rows[0], rows[2], *rows[2:]],
                    [rows[0], rows[1].replace("3f0000", "400000"), *rows[2:]]]:
            with self.assertRaises(ValueError):
                vga.palette(bad)

    def test_real_bios_wait_and_flat_protected_view(self):
        self.assertTrue(vga.real_mode({"CR0": 0x10, "EFLAGS": 0x206}))
        self.assertTrue(vga.real_mode({"CR0": 0x11, "EFLAGS": 0x20202}))
        self.assertFalse(vga.real_mode({"CR0": 0x11, "EFLAGS": 0x206}))
        desc = dict(base=0, limit=0xffffffff, type=0x12, flags="10011")
        self.assertTrue(vga.flat_data(desc))
        for change in (dict(base=1), dict(limit=0xaf9fe), dict(flags="10000"), dict(type=0x1a)):
            self.assertFalse(vga.flat_data({**desc, **change}))

    def test_checked_display_geometry(self):
        mode = ["mode=M_VGA disp-start=0h real-start=0h scanlen=40 chained=1 pel-pan=0 byte-skip=0"]
        draw = ["width=320 height=400 resizing=0 addrline-total=2 has-split=0"]
        colors = ["bits=6 pel_mask=ffh"]
        self.assertTrue(vga.mode13(mode, draw, colors))
        for field in ("disp-start=1h", "chained=0", "has-split=1", "width=640", "bits=8"):
            self.assertFalse(vga.mode13(mode, draw, colors+[field]))

    def test_only_guest_scancodes(self):
        self.assertEqual(vga.keyboard_commands("UP", True),
                         ["EXEC OUTB 64 D2", "EXEC OUTB 60 E0", "EXEC OUTB 64 D2", "EXEC OUTB 60 C8"])
        self.assertEqual(vga.keyboard_commands("ENTER", False), ["EXEC OUTB 64 D2", "EXEC OUTB 60 1C"])
        with self.assertRaises(KeyError):
            vga.keyboard_commands("END", True)
        with self.assertRaises(ValueError):
            vga.OwnedRPC({}).request("EXEC OUTB 64 D2")

    def test_replies_must_match_and_all_succeed(self):
        for second in (b"BEGIN 3 OK\nEND 3\n", b"BEGIN 2 ERR\nEND 2\n", b"BEGIN 2 OK\n"):
            rpc = vga.Guest({"requests": []})
            rpc._owner = Mock()
            rpc.connection = Mock()
            rpc.stream = BytesIO(b"BEGIN 1 OK\nEND 1\n" + second)
            with self.assertRaises(ValueError):
                rpc._exchange_group(vga.keyboard_commands("ESC", False))
            rpc.connection.sendall.assert_called_once()
        with self.assertRaises(ValueError):
            rpc._exchange_group(["PING", "PING\nEXEC QUIT"])
        rpc.connection.sendall.assert_called_once()

    def test_cache_rejects_missing_key_and_extra_output(self):
        commands = vga.keyboard_commands("UP", False) + vga.keyboard_commands("UP", True)
        requests = [dict(id=str(i), command=command, response=[], ok=True)
                    for i, command in enumerate(commands, 1)]
        keys = [dict(key="UP", first_request=1, last_request=len(commands), down=True, up=True)]
        vga.verify_commands(requests, keys)
        for altered in (requests[:-1], requests[::-1], [*requests, dict(requests[-1], id="9")],
                        [dict(requests[0], ok=False), *requests[1:]],
                        [dict(requests[0], command="EXEC OUTB 60 01"), *requests[1:]]):
            with self.assertRaises(ValueError):
                vga.verify_commands(altered, keys)

    def test_changing_dac_or_registers_rejects_sample(self):
        guest = vga.Guest({})
        guest.selector = 0
        regs = ["f000 178 cfc8 21e0 1f0178 10 206"]
        with tempfile.TemporaryDirectory() as folder:
            guest.work = Path(folder)
            for after, colors in ((["f000 178 cfc9 21e0 1f0178 10 206"], dac()), (regs, dac()[:-1])):
                def exchange(commands):
                    self.assertIn("EXEC MEMDUMPBIN A000:0 FA00 FRAME.BIN", commands)
                    (guest.work / "FRAME.BIN").write_bytes(bytes(64000))
                    return [regs, [], [], [], dac(), ["Memory dump binary success."], colors, after]
                with patch.object(guest, "_exchange_group", exchange):
                    self.assertIsNone(guest.sample())
                    self.assertFalse((guest.work / "FRAME.BIN").exists())

    def test_output_guard_before_writes(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory).resolve()
            with patch.object(replay, "RUNS", root / "game" / "new"):
                with self.assertRaises(ValueError):
                    replay.protect_outputs([root / "game"])
            self.assertFalse(list(root.iterdir()))

    def test_no_blind_key_when_frame_missing(self):
        guest = Mock()
        guest.sample.return_value = None
        with patch.object(replay.time, "monotonic", side_effect=[0, 1, 131]), patch.object(replay.time, "sleep"):
            with self.assertRaises(TimeoutError):
                replay.observe_title(guest, "fd2", None, [])
        guest.key.assert_not_called()

    @unittest.skipUnless(PIL, "Pillow required")
    def test_palette_changes_and_truncation(self):
        data = vga.palette(dac()) + bytes([1]) + bytes(63999)
        self.assertEqual(replay.rgba(data)[:4], b"\xff\0\0\xff")
        self.assertNotEqual(replay.rgba(data), replay.rgba(data[:3] + b"\x3e" + data[4:]))
        for bad in (data[:-1], data + b"\0", b"\x40" + data[1:]):
            with self.assertRaises(ValueError):
                replay.rgba(bad)

    @unittest.skipUnless(PIL, "Pillow required")
    def test_no_missing_reordered_or_substituted_action(self):
        from dosbox_physical import pairs
        original = [("physical-attack", b"a"), ("physical-impact", b"b"), ("reward", b"c")]
        self.assertEqual(len(pairs(original, [b"a", b"x", b"b", b"c"])), 3)
        for samples, frames in [(original[1:], [b"b", b"c"]), (original, [b"b", b"a", b"c"]),
                                (original, [b"a", b"x", b"c"]), (original[:-1], [b"a", b"b"])]:
            with self.assertRaises(ValueError):
                pairs(samples, frames)
