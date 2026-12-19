# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest


spec = importlib.util.spec_from_file_location(
    "durable_problems", Path(__file__).with_name("test-durable-problems.py"))
fixture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixture)


class DurableProblemPathsTest(unittest.TestCase):
    def test_returns_resolved_media_paths(self):
        with TemporaryDirectory() as directory:
            root = Path(directory) / "Music"
            root.mkdir()
            one = root / "one.mp3"
            one.touch()
            two = root / "two.mp3"
            two.touch()
            alias = root / "copy.mp3"
            alias.symlink_to(two)
            self.assertEqual(fixture.checked_media_paths(root, one, alias), (one, two))

    def test_rejects_a_nonexistent_path_before_use(self):
        with TemporaryDirectory() as directory:
            root = Path(directory)
            with self.assertRaises(FileNotFoundError):
                fixture.checked_media_paths(root, root / "missing.mp3")


if __name__ == "__main__":
    unittest.main()
