#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests of scripts/check: its functions, and complete checks of a tiny project."""
import contextlib
import importlib.machinery
import importlib.util
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True
SCRIPT = str(Path(__file__).resolve().parent.parent / "scripts/check")
loader = importlib.machinery.SourceFileLoader("check", SCRIPT)
check = importlib.util.module_from_spec(importlib.util.spec_from_loader("check", loader))
loader.exec_module(check)

LISTING = {"tests": [{"name": "a"}, {"name": "b", "properties": [{"name": "TIMEOUT", "value": 5}]},
                     {"name": "ipod", "properties": [{"name": "LABELS", "value": ["real-device"]}]}]}
CMAKE_LISTS = """cmake_minimum_required(VERSION 3.28)
project(tiny NONE)
include(CTest)
option(IPUT_BUILD_APP "" ON)
if(EXISTS "${PROJECT_SOURCE_DIR}/broken-build")
    add_custom_target(broken ALL COMMAND "${CMAKE_COMMAND}" -E false)
endif()
add_test(NAME content COMMAND grep -q good "${PROJECT_SOURCE_DIR}/content")
add_test(NAME steady COMMAND "${CMAKE_COMMAND}" -E true)
if(IPUT_BUILD_APP)
    add_test(NAME iput-preview-player-dummy COMMAND "${CMAKE_COMMAND}" -E true)
endif()
"""


class Case(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()

    def write(self, name, text=""):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        return path

    def git(self, *args):
        subprocess.run(["git", "-C", str(self.root / "project"), "-c", "user.name=t", "-c",
                        "user.email=t@example.invalid", "-c", "commit.gpgsign=false", *args],
                       check=True, stdout=subprocess.DEVNULL)


class Files(Case):
    def test_worktree_with_git(self):
        self.write("project/.gitignore", "build*/\n")
        self.write("project/gone")
        self.write("project/tracked")
        self.git("init", "--quiet")
        self.git("add", "-A")
        self.write("project/new")
        self.write("project/build-check/src/tracked")
        (self.root / "project/gone").unlink()
        self.assertEqual(check.worktree_files(self.root / "project"), [".gitignore", "new", "tracked"])

    def test_worktree_without_git(self):
        for name in ("a", "build/x", "sub/build/y", "sub/__pycache__/z"):
            self.write(f"project/{name}")
        self.assertEqual(check.worktree_files(self.root / "project"), ["a", "sub/build/y"])

    def test_copy(self):
        for name in ("same", "changed", "mode", "dir/file"):
            self.write(f"old/{name}", name)
        (self.root / "old/link").symlink_to("same")
        names = ["changed", "dir/file", "link", "mode", "same"]
        old, new = self.root / "old", self.root / "new"
        self.write("new/extra/file")
        self.write("new/dir", "a file where a folder belongs")
        self.write("new/same/file", "a folder where a file belongs")
        check.copy_files(old, names, new)
        self.assertEqual(sorted(str(path.relative_to(new)) for path in new.rglob("*")),
                         ["changed", "dir", "dir/file", "link", "mode", "same"])
        self.assertEqual(os.readlink(new / "link"), "same")
        for name in names:
            os.utime(new / name, (1, 1), follow_symlinks=False)
        self.write("old/changed", "chanGed")
        (old / "mode").chmod(0o755)
        check.copy_files(old, names, new)
        kept = [name for name in names if (new / name).lstat().st_mtime == 1]
        self.assertEqual(kept, ["dir/file", "link", "same"])
        self.assertEqual((new / "changed").read_text(), "chanGed")
        self.assertEqual((new / "mode").stat().st_mode & 0o777, 0o755)

    def test_revision(self):
        project, target = self.root / "project", self.root / "project/checks/src"
        self.write("project/file", "committed")
        self.git("init", "--quiet")
        self.git("add", "-A")
        self.git("commit", "--quiet", "-m", "one")
        self.write("project/file", "edited")
        for revision, text in (("WORKTREE", "edited"), ("HEAD", "committed"), ("WORKTREE", "edited")):
            check.copy_revision(project, revision, target, self.root)
            self.assertEqual((target / "file").read_text(), text)
            self.assertEqual([path.name for path in target.iterdir()], ["file"])


class Selection(Case):
    def test_select(self):
        self.assertEqual(check.select_tests("ALL\n", LISTING), ["a", "b"])
        self.assertEqual(check.select_tests("b\nipod\n", LISTING), ["b"])
        self.assertEqual(check.select_tests("", LISTING), [])
        with self.assertRaises(check.CheckError):
            check.select_tests("a\nc\n", LISTING)

    def test_problems(self):
        junit = self.write("junit.xml", '<testsuite><testcase name="a" status="run"/>'
                           '<testcase name="b" status="fail"/><testcase name="c" status="notrun"/>'
                           '</testsuite>')
        self.assertEqual(check.suite_problems(junit, ["a", "b", "c", "d"]),
                         ["b failed", "c did not run", "d did not run"])

    def test_logs(self):
        folders = [check.new_logs(self.root / "logs") for _ in range(check.KEPT_LOGS + 3)]
        self.assertEqual(sorted((self.root / "logs").iterdir()), folders[3:])

    def test_options(self):
        def options(full, *tools):
            with mock.patch.object(check.shutil, "which", lambda name: name if name in tools else None):
                return check.Check(self.root, full).options()
        quick, full = options(False, "ccache", "mold"), options(True, "ccache", "mold")
        self.assertIn("-DCMAKE_CXX_COMPILER_LAUNCHER=env;CCACHE_BASEDIR=" + f"{self.root};ccache", quick)
        self.assertIn("-DCMAKE_LINKER_TYPE=MOLD", quick)
        self.assertIn("-DCMAKE_CXX_FLAGS_RELEASE=-O1 -DNDEBUG", quick)
        for plain in (full, options(False)):
            self.assertIn("-DCMAKE_CXX_COMPILER_LAUNCHER=", plain)
            self.assertIn("-DCMAKE_LINKER_TYPE=DEFAULT", plain)
        self.assertFalse([option for option in full if "FLAGS" in option], "--full keeps the normal flags")

    def test_preview(self):
        names = ["iput-preview-player-dummy", "iput-preview-player-dummy-queue",
                 "iput-preview-player-no-audio-device", "iput-preview-player-dummyish"]
        self.assertEqual([name for name in names if check.is_preview(name)], names[:2])

    def test_cpus(self):
        self.assertEqual(check.split_cpus({3, 1, 2, 0}), ([0, 1, 2, 3], []))
        self.assertEqual(check.split_cpus(range(8)), ([0, 1, 2, 3, 4, 5], [6, 7]))


class CompleteCheck(Case):
    def setUp(self):
        super().setUp()
        self.write("project/CMakeLists.txt", CMAKE_LISTS)
        self.write("project/content", "good")

    def check(self, *args):
        output = io.StringIO()
        with mock.patch.object(check, "PROJECT", self.root / "project"), \
                mock.patch.object(sys, "argv", ["check", *args]), \
                mock.patch.dict(os.environ, IPUT_CHECK_DIR=str(self.root / "checks"),
                                IPUT_CACHE_TESTS="1"), \
                contextlib.redirect_stdout(output):
            code = check.main()
        return code, output.getvalue()

    def select(self, script):
        self.write("project/scripts/affected-tests", f"#!/bin/sh\n{script}\n").chmod(0o755)

    def test_pass(self):
        code, output = self.check("WORKTREE")
        self.assertEqual(code, 0, output)
        for line in ("app: 3 of 3 tests", "cli: 2 of 2 tests", "preview-test", "PASSED"):
            self.assertIn(line, output)

    def test_app_variant_always_has_the_app(self):
        for default in ("OFF", "ON"):  # the second build finds the first one's cache
            self.write("project/CMakeLists.txt", CMAKE_LISTS.replace(
                'option(IPUT_BUILD_APP "" ON)', f'option(IPUT_BUILD_APP "" {default})'))
            code, output = self.check("WORKTREE")
            self.assertEqual(code, 0, output)
            self.assertIn("app: 3 of 3 tests", output)
            self.assertIn("cli: 2 of 2 tests", output)

    def test_failed_test(self):
        self.write("project/content", "bad")
        code, output = self.check("WORKTREE")
        self.assertEqual(code, 1)
        self.assertIn("FAILED app: content failed\nFAILED cli: content failed", output)

    def test_failed_build(self):
        self.write("project/broken-build")
        code, output = self.check("WORKTREE")
        self.assertEqual(code, 1)
        self.assertIn("FAILED app: the build failed\nFAILED cli: the build failed", output)
        self.assertNotIn("app-tests", output)

    def test_selection(self):
        self.write("project/content", "bad")
        self.select("echo steady")
        code, output = self.check("WORKTREE")
        self.assertEqual(code, 0, output)
        self.assertIn("app: 1 of 3 tests", output)
        code, output = self.check("--full", "WORKTREE")
        self.assertEqual(code, 1, "--full must run what the selection leaves out")
        self.assertIn("FAILED app: content failed", output)

    def test_environment(self):
        self.write("project/CMakeLists.txt", CMAKE_LISTS + 'add_test(NAME env COMMAND sh -c '
                   '"echo $TMPDIR $IPUT_CACHE_TESTS >\\"$0\\"" "${PROJECT_BINARY_DIR}/env")\n')
        self.select('echo "$TMPDIR $IPUT_CACHE_TESTS" >"$1/selection"; echo env')
        code, output = self.check("WORKTREE")
        self.assertEqual(code, 0, output)
        build = self.root / "checks/app"
        self.assertEqual((build / "selection").read_text(), f"{self.root}/checks/tmp 1\n")
        self.assertEqual((build / "env").read_text(), (build / "selection").read_text())
        code, output = self.check("--full", "WORKTREE")
        self.assertEqual(code, 0, output)
        self.assertEqual((self.root / "checks/app-full/env").read_text(), f"{self.root}/checks/tmp\n")

    def test_failed_selection(self):
        self.select("echo steady; exit 1")
        code, output = self.check("WORKTREE")
        self.assertEqual(code, 1)
        self.assertIn("FAILED scripts/affected-tests failed", output)

    def test_unknown_revision(self):
        self.git("init", "--quiet")
        code, output = self.check("no-such-commit")
        self.assertEqual(code, 1)
        self.assertNotIn("app-build", output)


if __name__ == "__main__":
    unittest.main()
