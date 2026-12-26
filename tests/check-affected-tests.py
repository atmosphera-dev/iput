#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests of scripts/affected-tests. usage: check-affected-tests.py SCRIPT BUILD_DIR"""
import importlib.machinery
import importlib.util
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time
import unittest
from unittest import mock

SCRIPT, BUILD = (os.path.abspath(sys.argv.pop(1)) for _ in range(2))
loader = importlib.machinery.SourceFileLoader("affected_tests", SCRIPT)
affected = importlib.util.module_from_spec(importlib.util.spec_from_loader(loader.name, loader))
loader.exec_module(affected)
Unknown = affected.Unknown


def trace_of(*lines, pid="7"):
    trace = affected.Trace()
    trace.add_process(pid, lines)
    return trace


class ReadsTraces(unittest.TestCase):
    def test_paths(self):
        trace = trace_of(
            'execve("/usr/bin/sh", ["sh", "-c", "a, b) = 0"], 0x7f /* 9 vars */) = 0',
            'openat(AT_FDCWD</w>, "a/b", O_RDONLY|O_CLOEXEC) = 3</w/a/b>',
            'newfstatat(AT_FDCWD</w>, "c", {st_mode=S_IFREG|0644, st_size=3, ...}, 0) = 0',
            'openat(4</other>, "../d", O_RDONLY) = 5</d>',
            'openat(AT_FDCWD</w>, "handle", O_RDONLY|O_PATH) = 6</w/handle>',
            "set_robust_list(0x7f, 24) = 0",
            'readlink("e", 0x7f, 4096) = -1 EINVAL (Invalid argument)',
            'newfstatat(AT_FDCWD</w>, "gone", 0x7f, 0) = -1 ENOENT (No such file or directory)',
            r'access("/w/\321\204 \"q\", x", F_OK) = 0',
            'newfstatat(3</w/a/b>, "", {st_mode=S_IFREG|0644, ...}, AT_EMPTY_PATH) = 0')
        self.assertEqual(trace.reads, {
            "/usr/bin/sh": False, "/w/a/b": True, "/w/c": False, "/other/../d": True,
            "/w/handle": False,
            "/w/e": False, '/w/\u0444 "q", x': False})
        self.assertEqual(trace.missing, {"/w/gone"})
        self.assertEqual(trace.writes, set())

    def test_follows_the_working_directory(self):
        with self.assertRaisesRegex(Unknown, "unknown directory"):
            trace_of('access("x", R_OK) = 0', 'chdir("/w") = 0')
        trace = trace_of('access("x", R_OK) = 0',
                         'openat(AT_FDCWD</w>, "/y", O_RDONLY) = 3</y>', 'chdir("sub") = 0',
                         'access("z", R_OK) = 0', 'fchdir(3</else>) = 0', 'access("q", R_OK) = 0')
        self.assertEqual(set(trace.reads), {"/w/x", "/y", "/w/sub", "/w/sub/z", "/else/q"})

    def test_writes(self):
        trace = trace_of(
            'mkdir("/t/new", 0700) = 0', 'mkdir("/t/old", 0700) = -1 EEXIST (File exists)',
            'openat(AT_FDCWD</w>, "/t/x", O_RDWR|O_CREAT|O_EXCL, 0600) = 3</t/x>',
            'openat(AT_FDCWD</w>, "/t/y", O_WRONLY|O_CREAT|O_TRUNC, 0600) = 3</t/y>',
            'rename("/t/y", "/t/z") = 0', 'unlinkat(AT_FDCWD</w>, "/t/x", 0) = 0',
            'symlinkat("target", AT_FDCWD</w>, "link") = 0')
        self.assertEqual(trace.created, {"/t/new", "/t/x"})
        self.assertEqual(trace.writes, {"/t/new", "/t/x", "/t/y", "/t/z", "/w/link"})
        self.assertEqual(set(trace.reads), {"/t/old"})

    def test_sockets(self):
        trace = trace_of(
            'bind(3<socket:[1]>, {sa_family=AF_UNIX, sun_path="/t/bus"}, 110) = 0',
            'connect(4<socket:[2]>, {sa_family=AF_UNIX, sun_path="/t/bus"}, 110) = 0',
            'connect(4<socket:[2]>, {sa_family=AF_UNIX, sun_path=@"abstract"}, 110) = 0',
            'connect(4<socket:[2]>, {sa_family=AF_UNIX, sun_path="/no"}, 110) = -1 ENOENT (No)')
        self.assertEqual((trace.binds, trace.connects, trace.missing),
                         ({"/t/bus"}, {"/t/bus", "@abstract"}, {"/no"}))
        with self.assertRaisesRegex(Unknown, "AF_INET"):
            trace_of('connect(4<socket:[2]>, {sa_family=AF_INET, sin_port=htons(80)}, 16) = 0')

    def test_anything_unexpected_is_unknown(self):
        for line in ("unshare(CLONE_NEWNS) = 0", "io_uring_setup(8, {...}) = 3",
                     'newcall("/x") = 0', "garbage", 'access("/x"..., R_OK) = 0'):
            with self.subTest(line), self.assertRaises(Unknown):
                trace_of(line)

    def test_killed_inside_a_call(self):
        trace = trace_of('openat(AT_FDCWD</w>, "a", O_RDONLY <unfinished ...>) = ?')
        self.assertEqual(trace.refused, {"/w/a"})
        trace = trace_of('newfstatat(AT_FDCWD</w>, "a" <detached ...>', "???( <detached ...>")
        self.assertEqual(trace.refused, {"/w/a"})


class InTree(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(os.path.realpath(directory.name))
        affected.REPOSITORY[:] = [str(self.root)]
        affected.fingerprint.cache_clear()

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
        old = time.time() - 60
        os.utime(path, (old, old))
        return str(path)

    def inputs(self, *lines):
        affected.fingerprint.cache_clear()
        # Files written by this very test count as unchanged "during the test".
        with mock.patch.object(affected, "changed_since", return_value=False):
            return affected.inputs_of(trace_of(*lines), time.time_ns())

    def changed(self, inputs):
        affected.fingerprint.cache_clear()
        passed = {"definition": {}, "context": {}, "inputs": inputs}
        return affected.difference(passed, {}, {})


class FindsInputs(InTree):
    def test_content_listing_and_missing_files(self):
        file = self.write("a/file", "one")
        inputs = self.inputs(
            f'openat(AT_FDCWD</>, "{file}", O_RDONLY) = 3<{file}>',
            f'openat(AT_FDCWD</>, "{self.root}/a", O_RDONLY|O_DIRECTORY) = 3<{self.root}/a>',
            f'access("{self.root}/a/later", R_OK) = -1 ENOENT (No such file or directory)')
        self.assertIsNone(self.changed(inputs))
        self.write("a/file", "two")
        self.assertEqual(self.changed(inputs), f"{file} changed")
        self.write("a/file", "one")
        self.assertIsNone(self.changed(inputs))
        os.chmod(file, 0o755)
        self.assertEqual(self.changed(inputs), f"{file} changed")
        os.chmod(file, 0o644)
        self.write("a/later", "")
        self.assertIn(self.changed(inputs),
                      (f"{self.root}/a changed", f"{self.root}/a/later changed"))

    def test_hashes_without_newer_python(self):
        """hashlib.file_digest() needs Python 3.11."""
        text = "abc" * 100
        file = self.write("file", text)
        with mock.patch.object(affected.hashlib, "file_digest", create=True,
                               side_effect=AttributeError):
            for chunk in (7, 300, 1 << 20):
                with mock.patch.object(affected, "HASH_CHUNK", chunk):
                    self.assertEqual(affected.file_hash(file),
                                     affected.hashlib.sha256(text.encode()).hexdigest())
            self.inputs(f'access("{file}", R_OK) = 0')

    def test_a_file_only_looked_at_counts_by_content(self):
        file = self.write("file", "one")
        inputs = self.inputs(f'access("{file}", R_OK) = 0')
        self.write("file", "two")
        self.assertEqual(self.changed(inputs), f"{file} changed")

    def test_links(self):
        self.write("one", "same")
        self.write("two", "same")
        link = self.root / "link"
        link.symlink_to("one")
        inputs = self.inputs(f'access("{link}", R_OK) = 0')
        link.unlink()
        link.symlink_to("two")
        self.assertEqual(self.changed(inputs), f"{link} changed")

    def test_own_files_are_no_inputs(self):
        gone = f"{self.root}/work.X1"
        inputs = self.inputs(
            f'mkdir("{gone}", 0700) = 0', f'access("{gone}/x", R_OK) = -1 ENOENT (No)',
            f'openat(AT_FDCWD</>, "{gone}/x", O_WRONLY|O_CREAT, 0600) = 3<{gone}/x>',
            f'bind(3<socket:[1]>, {{sa_family=AF_UNIX, sun_path="{gone}/bus"}}, 110) = 0',
            f'connect(3<socket:[1]>, {{sa_family=AF_UNIX, sun_path="{gone}/bus"}}, 110) = 0',
            'openat(AT_FDCWD</>, "/proc/self/maps", O_RDONLY) = 3</proc/7/maps>',
            'openat(AT_FDCWD</>, "/dev/fd/62", O_RDONLY) = 3</pipe>',
            'openat(AT_FDCWD</>, "/proc/7/stat", O_RDONLY) = 3</proc/7/stat>',
            'openat(AT_FDCWD</>, "/dev/null", O_RDWR) = 3</dev/null>')
        self.assertEqual(inputs, {})

    def test_no_access(self):
        inputs = self.inputs(f'mkdir("{self.root}/no", 0700) = -1 EACCES (Permission denied)',
                             f'access("{self.root}/no", F_OK) = -1 ENOENT (No)')
        self.assertIsNone(self.changed(inputs))
        self.write("no/file", "")
        self.assertEqual(self.changed(inputs), f"{self.root}/no changed")

    def test_unknown_inputs(self):
        kept = self.write("kept", "")
        for line, reason in (
                (f'openat(AT_FDCWD</>, "{kept}", O_WRONLY|O_CREAT, 0600) = 3<{kept}>', "writes"),
                (f'mkdir("{self.root}", 0700) = 0', "writes"),
                (f'unlink("{kept}") = 0', "writes"),
                ('connect(3<socket:[1]>, {sa_family=AF_UNIX, sun_path="/run/x"}, 110) = 0',
                 "connects"),
                (f'access("{kept}", R_OK) = -1 ENOENT (No)', "appeared"),
                (f'access("{self.root}/gone", R_OK) = 0', "disappeared")):
            with self.subTest(line), self.assertRaisesRegex(Unknown, reason):
                self.inputs(line)

    def test_a_file_changed_during_the_test(self):
        started = time.time_ns()
        file = self.write("file", "")
        with self.assertRaisesRegex(Unknown, "changed during"):
            affected.inputs_of(trace_of(f'access("{file}", R_OK) = 0'), started)


class KeepsPasses(InTree):
    TEST = {"name": "t", "command": ["t"], "properties": [
        {"name": "TIMEOUT", "value": 3.0}, {"name": "ENVIRONMENT", "value": ["A=1"]}]}

    def setUp(self):
        super().setUp()
        self.file = self.write("file", "one")
        self.passes = affected.Passes(self.root / "build")

    def keep(self):
        self.passes.keep("t", {
            "definition": affected.definition(self.TEST), "context": {"environment": {"B": "1"}},
            "inputs": self.inputs(f'access("{self.file}", R_OK) = 0')})

    def valid(self, test=TEST, environment=None):
        affected.fingerprint.cache_clear()
        return self.passes.valid("t", test, {"environment": environment or {"A": "0", "B": "1"}})

    def test_valid_until_an_input_changes(self):
        self.assertEqual(self.valid(), (None, "no recorded pass"))
        self.keep()
        self.assertTrue(self.valid()[0])
        self.assertEqual(self.valid(environment={"B": "2"}), (None, "environment changed"))
        self.assertEqual(self.valid({**self.TEST, "command": ["t", "x"]}),
                         (None, "its CTest entry changed"))
        self.write("file", "two")
        self.assertEqual(self.valid(), (None, f"{self.file} changed"))
        self.keep()
        self.assertTrue(self.valid()[0])
        self.write("file", "one")
        self.assertTrue(self.valid()[0])
        self.passes.set_aside("t")
        self.assertEqual(self.valid(), (None, "no recorded pass"))
        self.passes.put_back("t")
        self.assertTrue(self.valid()[0])

    def test_only_plain_exit_codes_count(self):
        self.assertIsNone(affected.cannot_cache(self.TEST))
        test = {**self.TEST, "properties": [
            {"name": "FIXTURES_REQUIRED", "value": ["source-tree"]},
            {"name": "DEPENDS", "value": ["source-tree-before"]}]}
        self.assertIsNone(affected.cannot_cache(test))
        test["properties"][1]["value"].append("other")
        self.assertEqual(affected.cannot_cache(test), "has DEPENDS")
        for name in ("WILL_FAIL", "SKIP_RETURN_CODE", "PASS_REGULAR_EXPRESSION", "DEPENDS"):
            test = {**self.TEST, "properties": [{"name": name, "value": "1"}]}
            self.assertEqual(affected.cannot_cache(test), f"has {name}")
        test = {**self.TEST, "properties": [{"name": "LABELS", "value": ["untraced"]}]}
        self.assertIn("timing", affected.cannot_cache(test))


class Selects(InTree):
    def names(self, valid, tests="abc", **replaced):
        """The printed lines when the tests in `valid` (name -> age) have a valid pass."""
        def of(_, name, test, context):
            if name not in valid:
                return None, "changed"
            return mock.Mock(**{"stat.return_value.st_mtime_ns": valid[name]}), {}
        replaced = {"is_built": True, "set_repository": None, "machine": {},
                    "read_tests": {name: {"name": name} for name in tests}, **replaced}
        with mock.patch.object(affected.Passes, "valid", of), \
                mock.patch.object(affected.shutil, "which", return_value="/usr/bin/strace"), \
                mock.patch.multiple(affected, **{
                    name: mock.Mock(side_effect=value if isinstance(value, Exception) else None,
                                    return_value=value) for name, value in replaced.items()}), \
                mock.patch("sys.stderr"), mock.patch("builtins.print") as printed:
            affected.print_affected(str(self.root))
        return [c.args[0] for c in printed.call_args_list if "file" not in c.kwargs]

    def test_prints_what_changed_and_the_oldest_pass(self):
        self.assertEqual(self.names({"b": 2, "c": 1}), ["a", "c"])
        self.assertEqual(self.names({"a": 5, "b": 2, "c": 9}), ["b"])

    def test_all_when_in_doubt(self):
        self.assertEqual(self.names({}), ["ALL"])
        self.assertEqual(self.names({"a": 1}, is_built=False), ["ALL"])
        self.assertEqual(self.names({"a": 1}, machine=Unknown("packages")), ["ALL"])
        self.assertEqual(self.names({"a": 1}, read_tests=ValueError("bad JSON")), ["ALL"])


    def test_dependencies_of_selected_tests(self):
        tests = {name: {"name": name, "properties": [{"name": "DEPENDS", "value": needed}]}
                 for name, needed in {"a": ["b", "gone"], "b": ["c"], "c": ["a"], "d": []}.items()}
        self.assertEqual(list(affected.with_dependencies({"a": "changed"}, tests)), ["a", "b", "c"])
        self.assertEqual(list(affected.with_dependencies({"d": "changed"}, tests)), ["d"])


class ThisBuild(unittest.TestCase):
    def test_every_recorded_test_can_keep_a_pass(self):
        """A new CTest property must not silently make all tests run every time."""
        recorded = {name: test for name, test in affected.read_tests(BUILD).items()
                    if test["command"][0].endswith("/with-inputs")}
        self.assertTrue(recorded)
        reasons = {name: affected.cannot_cache(test) for name, test in recorded.items()
                   if affected.UNTRACED not in affected.properties(test).get("LABELS", [])}
        self.assertEqual({name: why for name, why in reasons.items() if why}, {})

    def test_the_others_do_not_select_them(self):
        tests = affected.read_tests(BUILD)
        always = {name: "" for name, test in tests.items() if affected.cannot_cache(test)}
        self.assertEqual(affected.with_dependencies(always, tests), always)


class WholePath(unittest.TestCase):
    """A small real project, run with CTest like scripts/check does. A script stands in for
    strace, because this test may itself run under strace, which can't be nested."""
    STRACE = """#!/bin/sh
while [ "$1" != -- ]; do [ "$1" = -o ] && trace=$2; shift; done
shift
for last; do :; done
echo "openat(AT_FDCWD</>, \\"$last\\", O_RDONLY) = 3<$last>" >"$trace.1"
exec "$@"
"""

    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        root = Path(os.path.realpath(directory.name))
        self.source, self.build = root / "source", root / "build"
        tests = Path(SCRIPT).parent.parent / "tests"
        for path in (self.source, root / "bin"):
            path.mkdir()
        (root / "bin/strace").write_text(self.STRACE)
        (root / "bin/strace").chmod(0o755)
        for name in "ab":
            (self.source / name).write_text(name)
        (self.source / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.28)
project(small LANGUAGES NONE)
enable_testing()
foreach(name IN ITEMS a b)
    add_test(NAME ${{name}} COMMAND "{tests}/with-inputs" ${{name}} "${{PROJECT_BINARY_DIR}}"
        cat "${{PROJECT_SOURCE_DIR}}/${{name}}")
    set_tests_properties(${{name}} PROPERTIES FIXTURES_REQUIRED source-tree)
endforeach()
add_test(NAME source-tree-before COMMAND "${{CMAKE_COMMAND}}" -E true)
set_tests_properties(source-tree-before PROPERTIES FIXTURES_SETUP source-tree)
add_test(NAME source-tree-unchanged COMMAND "${{CMAKE_COMMAND}}" -E true)
set_tests_properties(source-tree-unchanged PROPERTIES FIXTURES_CLEANUP source-tree)
""")
        self.environment = {**os.environ, "PATH": f"{root}/bin:{os.environ['PATH']}"}
        self.command("cmake", "-S", self.source, "-B", self.build, "-G", "Ninja")
        time.sleep(0.06)  # the files are older than the first run

    def command(self, *command, **environment):
        result = subprocess.run(command, env={**self.environment, **environment}, text=True,
                                capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout

    def check(self):
        """Select and run. Returns the selected tests, without the two around every run."""
        names = self.command(SCRIPT, self.build).split()
        only = [] if names == ["ALL"] else ["-R", f"^({'|'.join(names)})$"]
        self.command("ctest", "--test-dir", self.build, "--output-on-failure", *only,
                     IPUT_CACHE_TESTS="1")
        return sorted({*names} - {"source-tree-before", "source-tree-unchanged"})

    def test_an_unchanged_tree_keeps_its_passes(self):
        self.assertEqual(self.check(), ["ALL"])
        self.assertEqual(self.check(), ["a"])  # one kept pass is repeated
        self.assertEqual(self.check(), ["b"])
        (self.source / "b").write_text("changed")
        time.sleep(0.06)
        self.assertEqual(self.check(), ["a", "b"])
        self.assertEqual(len(self.check()), 1)


class Runs(InTree):
    """run() with a stand-in for strace that replays lines."""
    TEST = {"name": "t", "command": ["t"]}

    def setUp(self):
        super().setUp()
        self.passes = affected.Passes(self.root / "build")
        self.write("build/test-cache/tests.json", '{"t": {"name": "t", "command": ["t"]}}')
        self.file, self.other = self.write("file", "one"), self.write("other", "")
        time.sleep(0.06)  # older than the run by more than the clock margin

    def run_test(self, *files, code=0):
        def traced(command, directory):
            Path(directory, "trace.7").write_text(
                "".join(f'access("{file}", R_OK) = 0\n' for file in files))
            return code
        affected.fingerprint.cache_clear()  # every real run is a process of its own
        with mock.patch.object(affected, "traced", traced), mock.patch("sys.stderr"), \
                mock.patch.object(affected.shutil, "which", return_value="/usr/bin/strace"), \
                mock.patch.object(affected, "set_repository"), \
                mock.patch.object(affected, "machine", return_value={"environment": {}}):
            return affected.run("t", str(self.root / "build"), ["t"])

    def kept(self, name="t"):
        return len(list(self.passes.of(name)))

    def test_keeps_passes_but_no_failures(self):
        self.assertEqual((self.run_test(self.file, code=3), self.kept()), (3, 0))
        self.assertEqual((self.run_test(self.file), self.kept()), (0, 1))
        self.assertEqual((self.run_test(self.file), self.kept()), (0, 1))

    def test_a_killed_test_keeps_no_pass(self):
        self.run_test(self.file)
        with mock.patch.object(affected, "read_trace", side_effect=KeyboardInterrupt), \
                self.assertRaises(KeyboardInterrupt):
            self.run_test(self.file)
        self.assertEqual(self.kept(), 0)

    def test_an_untraced_failure_keeps_no_pass(self):
        script = Path(SCRIPT).parent.parent / "tests/with-inputs"
        build = str(self.root / "build")
        environment = {k: v for k, v in os.environ.items() if k != affected.CACHE_FLAG}
        for command, code, kept in (("true", 0, 1), ("exit 3", 3, 0), ("true", 0, 0)):
            if command == "true" and kept:
                self.run_test(self.file)
            result = subprocess.run([script, "t", build, "sh", "-c", command], env=environment)
            self.assertEqual((result.returncode, self.kept()), (code, kept))

    def test_an_unreadable_trace_is_not_kept(self):
        with mock.patch.object(affected, "read_trace", side_effect=IndexError):
            self.assertEqual((self.run_test(self.file), self.kept()), (0, 0))

    def test_an_outdated_list(self):
        self.write("build/test-cache/tests.json", '{"t": {"name": "t", "command": ["other"]}}')
        with mock.patch.object(affected.subprocess, "run") as ran:
            ran.return_value.returncode = 0
            self.assertEqual((self.run_test(self.file), self.kept()), (0, 0))
            ran.assert_called_once_with(["t"])
        listed = {"command": ["with-inputs", "t"], "properties": [
            {"name": "ENVIRONMENT", "value": ["IPUT_X=a=b"]}]}
        with mock.patch.dict(os.environ, IPUT_X="a=b"):
            self.assertTrue(affected.is_listed(listed, ["t"]))
        with mock.patch.dict(os.environ, IPUT_X="a"):
            self.assertFalse(affected.is_listed(listed, ["t"]))
            self.assertFalse(affected.is_listed({}, ["t"]))

    def test_a_kept_pass_that_fails_drops_every_pass(self):
        self.run_test(self.file)
        self.passes.keep("u", {})
        self.assertEqual(self.run_test(self.file, code=1), 1)
        self.assertEqual((self.kept(), self.kept("u")), (0, 0))

    def test_dropping_reaches_the_passes_of_running_tests(self):
        """Another test drops all passes while this one runs, in each way a test can run."""
        def run_and_drop(traced):
            self.run_test(self.file)
            old = {file.name for file in self.passes.files("t")}
            self.write("file", "two" if traced else "one")
            time.sleep(0.06)
            read, command = affected.read_trace, ["sh", "-c", "exit 0"]

            def drop(*args, **kwargs):
                self.passes.drop_all()
                return read(*args) if traced else mock.Mock(returncode=0)
            if traced:
                with mock.patch.object(affected, "read_trace", drop):
                    self.assertEqual(self.run_test(self.file), 0)
            else:
                with mock.patch.object(affected.subprocess, "run", drop):
                    self.assertEqual(affected.run_untraced(self.passes, "t", command), 0)
            return old & {file.name for file in self.passes.files("t")}
        self.assertEqual(run_and_drop(traced=False), set())
        self.assertEqual(run_and_drop(traced=True), set())
        self.assertEqual(self.kept(), 1)  # the new pass
        script = Path(SCRIPT).parent.parent / "tests/with-inputs"
        build = self.root / "build"
        environment = {k: v for k, v in os.environ.items() if k != affected.CACHE_FLAG}
        result = subprocess.run([script, "t", build, "rm", "-r", build / "test-cache/passes"],
                                env=environment)
        self.assertEqual((result.returncode, self.kept()), (0, 0))

    def test_a_file_missing_from_the_kept_list_fails(self):
        self.run_test(self.file)
        self.passes.keep("u", {})
        self.assertEqual(self.run_test(self.file, self.other), 1)
        self.assertEqual((self.kept(), self.kept("u")), (0, 0))

    def test_a_new_file_after_a_change_is_fine(self):
        self.run_test(self.file)
        self.write("file", "two")
        time.sleep(0.06)
        self.assertEqual((self.run_test(self.file, self.other), self.kept()), (0, 2))


if __name__ == "__main__":
    unittest.main()
