"""分支存证不能把预检、重复消息或同一张图的另一条绑定当成新出口。"""
import json
from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
try:
    import PIL
except ModuleNotFoundError:
    PIL = None


@unittest.skipUnless(PIL, "原版清单解析依赖 Pillow")
class FlowTrace(unittest.TestCase):
    good = "FD2FLOW\tcommon_event_advance\tstage.016.result\troster\tbranch_roster_text\t1\tdone"

    @classmethod
    def setUpClass(cls):
        import audit_fd2_flow_trace
        cls.trace = audit_fd2_flow_trace
        _, cls.routes, _ = cls.trace.inventory()

    def test_missing_wrong_or_projected_branch(self):
        for old, new in (("common_event_advance", "common_event_preflight_identity"),
                         ("\t1\t", "\t2\t"), ("\t1\t", "\t8\t"),
                         ("branch_roster_text", "branch_actor"), ("done", "failed")):
            with self.subTest(new=new), self.assertRaises(ValueError):
                self.trace.parse(self.good.replace(old, new), self.routes)

    def test_result_fixture_is_separate(self):
        root = ROOT/"build/test-artifacts/runs"
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root) as folder:
            log = Path(folder)/"fixture.log"
            raw = "58: Test command: C:/tests/fd2_field_play_result_test.exe\n58: " + self.trace.STORY_FAILURE
            log.write_text(raw+"\n"+self.good+"\n", encoding="utf8")
            result = self.trace.audit([(log, {"kind": "log"})])
            self.assertEqual(len(result["fixtures"]), 1)
            self.assertFalse(result["errors"])
            self.assertEqual(result["summary"]["common_event"]["observed"], 1)
            with self.assertRaises((KeyError, ValueError)):
                self.trace.audit([(log, {"kind": "stage"})])
            log.write_text(raw.replace("58: FD2FLOW", "59: FD2FLOW")+"\n"+self.good, encoding="utf8")
            with self.assertRaises((KeyError, ValueError)):
                self.trace.audit([(log, {"kind": "log"})])

    def test_attribution_and_repeated_rows(self):
        root = ROOT / "build/test-artifacts/runs"
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root) as folder:
            log = Path(folder) / "probe.log"
            log.write_text("test: " + self.good + "\n" + self.good + "\n", encoding="utf8")
            sources = [(log, {"kind": "log"})]
            report = self.trace.audit(sources)
            self.assertEqual(report["summary"]["common_event"]["observed"], 1)
            hit, = [c for c in report["choices"] if c["evidence"]]
            self.assertEqual(hit["port"], "yes")
            self.assertEqual(hit["flow"], "common.result.source_020872")
            self.assertEqual(hit["evidence"], [dict(binding="stage.016.result", caller="common_event_advance", log=0)])
            with self.assertRaises(ValueError):
                self.trace.audit(sources*2)
            log.write_text("no events\n", encoding="utf8")
            with self.assertRaises(ValueError):
                self.trace.audit(sources)

    def test_window_identity_cleanup_and_stage_pair(self):
        root = ROOT / "build/test-artifacts/runs"
        root.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=root) as name:
            folder = Path(name).resolve()
            game, log = folder/"game", folder/"game.log"
            game.write_bytes(b"candidate")
            digest = self.trace.sha(game)
            log.write_text(self.good, encoding="utf8")
            proc = dict(command=[str(game), "--no-config"], log=str(log), settings_identity="none",
                        exit_code=0, cleaned=True, forced_cleanup=False)
            report = folder/"report.json"
            session = dict(kind="sdl", collected=True, original_unchanged=True,
                           exe_sha256=digest, processes=[proc])
            report.write_text(json.dumps(session), encoding="utf8")
            source = self.trace.window_log(folder, game, digest)
            self.assertEqual(source, (log, dict(kind="window", game=digest, report=self.trace.sha(report))))
            pair = folder/"pair.json"
            pair.write_text(json.dumps(dict(original=dict(directory="reference"),
                sdl=dict(directory=str(folder), report_sha256=self.trace.sha(report)))), encoding="utf8")
            stage = self.trace.capture(pair, game, digest)
            self.assertEqual(stage[1]["kind"], "stage")
            with self.assertRaises(ValueError):
                self.trace.audit([stage, source])
            report.write_text(json.dumps(session, indent=2), encoding="utf8")
            with self.assertRaises(ValueError):
                self.trace.capture(pair, game, digest)
            for change in (dict(cleaned=False), dict(forced_cleanup=True), dict(exit_code=None),
                           dict(log="other.log"), dict(command=[str(game)]), dict(settings_identity="user")):
                report.write_text(json.dumps(dict(session, processes=[{**proc, **change}])), encoding="utf8")
                with self.subTest(change=change), self.assertRaises(ValueError):
                    self.trace.window_log(folder, game, digest)
            for change in (dict(kind="original"), dict(original_unchanged=False), dict(collected=False),
                           dict(exe_sha256="different")):
                report.write_text(json.dumps({**session, **change}), encoding="utf8")
                with self.subTest(change=change), self.assertRaises(ValueError):
                    self.trace.window_log(folder, game, digest)
