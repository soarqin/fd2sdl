"""四槽读回必须换槽，拒绝混淆的关号和跨步骤的旧文件。"""
from pathlib import Path
import sys
import unittest

try:
    from PIL import Image
except ModuleNotFoundError:
    Image = None

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/"tools"))
from fd2_manual_interop import project, read_slot, route
from fd2_save_checks import FILE_SIZE, ROSTER_SIZE, SLOT_BASE, SLOT_STRIDE, write_manual_slot


class ManualInteropTest(unittest.TestCase):
    def setUp(self):
        self.seed = bytes(FILE_SIZE)
        for slot, stage in enumerate((4, 1, 5, 11)):
            state = dict(stage=stage, count=slot+1, roster=bytes([stage])*ROSTER_SIZE,
                         resource=stage*100, options=bytes([1, 0, slot, 1]))
            self.seed = write_manual_slot(self.seed, state, slot)

    def test_all_transfers(self):
        plain = self.seed
        for slot in range(4):
            title, middle, hotel, end = project(plain, slot)
            self.assertEqual(read_slot(middle, (slot+1)%4), title)
            self.assertEqual(read_slot(end, slot), hotel)
            self.assertEqual(hotel["stage"], (5, 11, 5, 11)[slot])
            self.assertEqual(end[:SLOT_BASE], self.seed[:SLOT_BASE])
            for i in ((slot+2)%4, (slot+3)%4):
                offset = SLOT_BASE+i*SLOT_STRIDE
                self.assertEqual(end[offset:offset+SLOT_STRIDE-4], plain[offset:offset+SLOT_STRIDE-4])
            steps = list(route(slot))
            self.assertEqual([i for _, _, kind, i in steps if kind == "write"], [(slot+1)%4, slot])
            self.assertEqual(len(steps), len({s[0] for s in steps}))
            plain = end

    def test_no_repeated_start_or_wrong_index(self):
        for slot in (-1, 1, 2, 3, 4):
            with self.assertRaises(ValueError):
                project(self.seed, slot)
        with self.assertRaises(ValueError):
            list(route(4))

    def test_ambiguous_inputs(self):
        for source in (0, 2):
            with self.assertRaisesRegex(ValueError, "ambiguous"):
                project(write_manual_slot(self.seed, read_slot(self.seed, source), 3), 0)

    def test_reject_edited_tail(self):
        changed = bytearray(self.seed)
        changed[-5] ^= 1
        with self.assertRaises(ValueError):
            project(bytes(changed), 0)

    @unittest.skipUnless(Image is not None, "眨眼画面比对需要 Pillow")
    def test_blink_needs_both_exact_faces_and_unchanged_surroundings(self):
        from verify_fd2_manual_interop import blink_frames
        a, b = (Image.new("RGB", (80, 80), color) for color in ("black", "white"))
        template = dict(portrait_position=(10, 10), portraits=(a, b))
        left = Image.new("RGB", (320, 200))
        right = left.copy()
        right.paste(b, (10, 10))
        self.assertEqual(blink_frames(left, right, template), [0, 3])
        right.putpixel((0, 0), (1, 2, 3))
        self.assertIsNone(blink_frames(left, right, template))
        right.putpixel((0, 0), (0, 0, 0))
        left.putpixel((11, 10), (1, 2, 3))
        self.assertIsNone(blink_frames(left, right, template))


if __name__ == "__main__":
    unittest.main()
