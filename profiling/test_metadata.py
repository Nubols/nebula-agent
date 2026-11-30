import shutil
import subprocess
import tempfile
from pathlib import Path
import unittest

from metadata import git_metadata


class SourceIdentityTests(unittest.TestCase):
    def test_archive_has_unknown_identity(self):
        with tempfile.TemporaryDirectory() as directory:
            self.assertEqual(git_metadata(directory), {"revision": "unknown", "status": None})

    @unittest.skipUnless(shutil.which("git"), "Git needed for checkout identity checks")
    def test_checkout_identity_and_nested_archive(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            def git(*args):
                return subprocess.check_output(["git", "-C", directory, *args], text=True,
                                               stderr=subprocess.DEVNULL).strip()
            git("init", "--quiet")
            (root / "source.txt").write_text("fixture")
            git("add", "source.txt")
            git("-c", "user.name=Fixture", "-c", "user.email=fixture@example.test",
                "commit", "--quiet", "-m", "fixture")
            self.assertEqual(git_metadata(root), {"revision": git("rev-parse", "HEAD"), "status": ""})
            (root / "source.txt").write_text("modified fixture")
            self.assertEqual(git_metadata(root)["status"], " M source.txt")
            archive = root / "nested-archive"
            archive.mkdir()
            self.assertEqual(git_metadata(archive), {"revision": "unknown", "status": None})


if __name__ == "__main__":
    unittest.main()
