"""原版字节区间并集及替身边界。测试不需要游戏资源。"""
from importlib.util import find_spec
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from original_coverage import footprints, summarize
from original_trace import trace

BASE = 0x10000
IDENTITY = dict(game="fd2", base=BASE, size=16)


def observed(*spans):
    return dict(identity=IDENTITY, starts=1, instructions=[[BASE+offset, size] for offset, size in spans])


class CoverageTest(unittest.TestCase):
    def test_union_is_independent_of_completion_order(self):
        cases = {"fd2-callbacks": dict(status="passed", trace=observed((1, 2), (4, 2))),
                 "failed": dict(status="failed", trace=observed((6, 1))),
                 "previous": dict(status="passed", trace=observed((0, 2), (4, 2)))}
        tables = {"events": [BASE, BASE, BASE+1, BASE+6]}
        row = summarize(IDENTITY, cases, tables)
        self.assertEqual(row, summarize(IDENTITY, dict(reversed(cases.items())), tables))
        self.assertEqual((row["passed"], row["total"]), (2, 3))
        self.assertEqual((row["baseline_instructions"], row["baseline_bytes"]), (2, 4))
        self.assertEqual((row["new_instructions"], row["new_bytes"]), (1, 1))
        self.assertEqual((row["instructions"], row["code_bytes"]), (3, 5))
        self.assertEqual(row["entry_tables"]["events"],
                         dict(slots=4, distinct=3, previous=1, hit=2, missing=[3]))

    def test_invalid_evidence_is_rejected(self):
        for data in (observed(), observed((1, 0)), observed((0, 16)), observed((15, 2)),
                     observed((-1, 1)), observed((1, 1), (1, 1)),
                     dict(observed((1, 1)), starts=0), dict(observed((1, 1)), identity={"game": "fdps"})):
            with self.subTest(data=data), self.assertRaises(ValueError):
                footprints(data, IDENTITY)


@unittest.skipUnless(find_spec("unicorn"), "Unicorn is optional for ordinary builds")
class SamplingTest(unittest.TestCase):
    def setUp(self):
        import unicorn
        self.image = bytes(BASE) + b"\x90"*16
        self.cpu = unicorn.Uc(unicorn.UC_ARCH_X86, unicorn.UC_MODE_32)
        self.cpu.mem_map(BASE, 4096)
        self.cpu.mem_write(BASE, self.image[BASE:])

    def test_skip_replaced_and_stopped_instructions(self):
        from unicorn import UC_HOOK_CODE
        from unicorn.x86_const import UC_X86_REG_EIP

        def replace(cpu, pc, size, _):
            if pc == BASE+1:
                cpu.reg_write(UC_X86_REG_EIP, BASE+2)
            if pc == BASE+3:
                cpu.emu_stop()

        with trace(self.image, IDENTITY) as report:
            self.cpu.emu_start(BASE, BASE+1)
            self.cpu.hook_add(UC_HOOK_CODE, replace)
            self.cpu.emu_start(BASE, BASE+5)
        self.assertEqual(report["starts"], 2)
        self.assertEqual(report["instructions"], [(BASE, 1), (BASE+2, 1)])

    def test_reject_modified_code(self):
        self.cpu.mem_write(BASE, b"\x40")
        with self.assertRaisesRegex(ValueError, "modified code"):
            with trace(self.image, IDENTITY):
                self.cpu.emu_start(BASE, BASE+1)
