from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from release_notes import release_notes


class ReleaseNotesTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.fdps = self.root / "CHANGELOG-fdps.md"
        self.fdps.write_text("## [Unreleased]\n\n- FDPS candidate\n", encoding="utf-8")
        (self.root / "CHANGELOG.md").write_text(
            "## [Unreleased]\n\n## [1.0.0] - 2026-01-01\n\n- FD2 release\n\n[1.0.0]: link\n", encoding="utf-8")

    def test_candidate_uses_own_unreleased_or_dated_notes(self):
        self.assertEqual(release_notes(self.root, "fdpssdl", "1.0.0"), "- FDPS candidate\n")
        self.assertEqual(release_notes(self.root, "fd2sdl", "1.0.0"), "- FD2 release\n")

    def test_tag_requires_own_dated_notes_even_if_other_game_has_same_version(self):
        with self.assertRaisesRegex(ValueError, "Missing CHANGELOG-fdps.md"):
            release_notes(self.root, "fdpssdl", "1.0.0", "fdpssdl-v1.0.0")
        self.fdps.write_text(self.fdps.read_text(encoding="utf-8") +
                             "\n## [1.0.0] - 2026-01-02\n\n- FDPS release\n\n## [0.9.0]\nolder\n", encoding="utf-8")
        self.assertEqual(release_notes(self.root, "fdpssdl", "1.0.0", "fdpssdl-v1.0.0"), "- FDPS release\n")

    def test_wrong_product_version_and_legacy_tags_are_rejected(self):
        for tag in ("fdpssdl-v1.0.0", "fd2sdl-v1.0.1", "v1.0.0"):
            with self.subTest(tag=tag), self.assertRaisesRegex(ValueError, "Expected tag"):
                release_notes(self.root, "fd2sdl", "1.0.0", tag)
