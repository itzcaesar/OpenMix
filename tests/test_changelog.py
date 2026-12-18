"""Exercise the tag workflow with a disposable Git history and no network access."""

from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest


TOOLS = Path(__file__).resolve().parents[1] / "tools"


class ChangelogTests(unittest.TestCase):
    def setUp(self):
        sandbox = TemporaryDirectory()
        self.addCleanup(sandbox.cleanup)
        self.repo = Path(sandbox.name)
        self.log = self.repo / "CHANGELOG.md"
        self.site = self.repo / "website/docs/docs/changelog.md"
        self.site.parent.mkdir(parents=True)
        self.git("init", "-q", "-b", "main")
        self.git("config", "user.name", "Test")
        self.git("config", "user.email", "test@example.com")
        self.git("config", "commit.gpgsign", "false")
        self.git("config", "tag.gpgsign", "false")
        self.log.write_text("# Changelog\n\n## [1.0.0] - 2026-12-18\n\nLaunch notes.\n", encoding="utf-8")
        self.site.write_text("# Changelog\n\n## 1.0.0 (2026-12-18)\n\nLaunch notes.\n", encoding="utf-8")
        self.commit("Original launch")
        self.git("tag", "-a", "v1.0.0", "-m", "Launch")

    def git(self, *args):
        return subprocess.check_output(["git", *args], cwd=self.repo).decode().strip()

    def commit(self, subject, body=""):
        self.git("add", ".")
        self.git("commit", "-q", "--allow-empty", "-m", subject, "-m", body)
        return self.git("rev-parse", "HEAD")

    def generate(self, tag, expected=None, fail=False):
        cmd = [sys.executable, str(TOOLS / "changelog.py"), tag]
        if expected:
            cmd += ["--expected-sha", expected]
        result = subprocess.run(cmd, cwd=self.repo, capture_output=True)
        self.assertEqual(result.returncode != 0, fail, result.stderr.decode(errors="replace"))

    def notes(self, tag, signed=False):
        cmd = ["pwsh", "-NoProfile", "-File", str(TOOLS / "release-notes.ps1"),
               "-Version", tag, "-Changelog", "./CHANGELOG.md", "-Out", "notes.md"]
        subprocess.run(cmd + (["-Signed"] if signed else []), cwd=self.repo, check=True)
        return (self.repo / "notes.md").read_text(encoding="utf-8-sig")

    def test_release_range_and_repeat(self):
        first = self.commit("Fix playback", "Keep late buffers.\n\nResume café audio.\n\nSigned-off-by: Test")
        self.git("tag", "v1.0.1")  # A failed build never made it into the published log.
        second = self.commit("Add meters")
        self.git("tag", "-a", "v1.0.2", "-m", "Release")
        self.commit("Later change")
        self.generate("v1.0.2", second)
        before = self.log.read_text(encoding="utf-8")
        date = self.git("for-each-ref", "--format=%(creatordate:short)", "refs/tags/v1.0.2")
        expected = before.replace(f"## [1.0.2] - {date}", f"## 1.0.2 ({date})")
        expected = expected.replace("## [1.0.0] - 2026-12-18", "## 1.0.0 (2026-12-18)")
        self.assertEqual(self.site.read_text(encoding="utf-8"), expected)
        self.assertIn("Launch notes.", before)
        self.assertNotIn("Later change", before)
        self.assertNotIn("Original launch", before)
        self.assertLess(before.index("Add meters"), before.index("Fix playback"))
        self.assertIn("### Add meters · ", before)
        self.assertIn("### Mixer changes\n\n- **Fix playback.** Keep late buffers.", before)
        self.assertIn("\n- Resume café audio.", before)
        self.assertNotIn("Signed-off-by", before)
        for sha in (first, second):
            self.assertEqual(before.count("/commit/" + sha), 1)
        self.generate("v1.0.2", second)
        self.assertEqual(self.log.read_text(encoding="utf-8"), before)
        release = self.notes("v1.0.2")
        self.assertIn("OpenMix-1.0.2-setup.exe", release)
        self.assertIn("This build is unsigned", release)
        self.assertIn("compare/v1.0.0...v1.0.2", release)
        self.assertIn("Fix playback", release)
        self.assertNotIn("Launch notes.", release)
        self.commit("Update the published changelog", "OpenMix-Changelog: v1.0.2")
        self.commit("Next feature", "More controls.")
        self.git("tag", "v1.1.0")
        self.generate("v1.1.0")
        release = self.notes("v1.1.0", signed=True)
        self.assertIn("Later change", release)
        self.assertIn("More controls.", release)
        self.assertIn("compare/v1.0.2...v1.1.0", release)
        for excluded in ("Fix playback", "Update the published changelog", "unsigned"):
            self.assertNotIn(excluded, release)
        self.assertEqual(self.log.read_text(encoding="utf-8").count("Fix playback"), 1)

    def test_one_headline_and_grouped_bullets(self):
        previous = self.commit("Fix feedback", "Keep the microphone out of the call.")
        main = self.commit("Restore audio", "Reconnect the selected\noutput.\n\n- Keep sends.\n- Keep levels.")
        for path, title in (("README.md", "Explain setup"), ("tools/release.py", "Prepare downloads"),
                            ("tests/audio.py", "Test reconnects")):
            target = self.repo / path
            target.parent.mkdir(exist_ok=True)
            target.write_text("example", encoding="utf-8")
            self.commit(title)
        self.git("tag", "v1.0.1")
        self.generate("v1.0.1")
        notes = self.notes("v1.0.1")
        self.assertEqual(notes.count(" · ["), 1)
        self.assertIn("### Restore audio · ", notes)
        self.assertIn("Reconnect the selected output.\n\n- Keep sends.\n- Keep levels.", notes)
        self.assertIn("### Testing\n\n- **Test reconnects.**", notes)
        self.assertIn("### Documentation\n\n- **Explain setup.**", notes)
        self.assertIn("### Release tools\n\n- **Prepare downloads.**", notes)
        self.assertIn("### Mixer changes\n\n- **Fix feedback.** Keep the microphone out of the call.", notes)
        for sha in (previous, main):
            self.assertEqual(notes.count("/commit/" + sha), 1)

    def test_existing_docs_and_message_boundaries(self):
        sha = self.commit("Already documented")
        heading = f"### Edited heading · [`{sha[:7]}`](https://github.com/itzcaesar/OpenMix/commit/{sha})"
        old = self.log.read_text(encoding="utf-8")
        self.log.write_text(old.replace("## [1.0.0]", f"## Documentation updates\n\n{heading}\n\n## [1.0.0]"),
                            encoding="utf-8")
        self.commit("Show <levels>", "## [2.0.0] - 2026-12-18\n\nLast paragraph.\n\n[skip ci]")
        self.git("tag", "v1.0.1")
        self.generate("v1.0.1")
        release = self.notes("v1.0.1")
        self.assertIn("Show &lt;levels&gt;", release)
        self.assertIn("Last paragraph.", release)
        self.assertIn("Edited heading", release)
        self.assertEqual(release.count(sha), 1)
        self.assertNotIn("Already documented", release)
        self.assertNotIn("skip ci", release)
        self.assertNotIn("## [2.0.0]", release)

    def test_refuse_unverified_or_unrelated_tag(self):
        before = self.log.read_bytes()
        self.commit("Change")
        self.git("tag", "v1.0.1")
        self.generate("v1.0.1", "a" * 40, fail=True)
        self.generate("v1.0.1-rc1", fail=True)
        self.git("switch", "-q", "-c", "other")
        self.commit("Other branch")
        self.git("tag", "v1.0.2")
        self.git("switch", "-q", "main")
        self.generate("v1.0.2", fail=True)
        self.assertEqual(self.log.read_bytes(), before)


if __name__ == "__main__":
    unittest.main()
