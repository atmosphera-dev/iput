#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check that a test run leaves the source tree as it was.

usage: source-tree.py save|compare SOURCE_DIR FILE
       source-tree.py --self-test

CTest runs save before all other tests and compare after them. Git's own files and builds
inside the source tree don't count.
"""
import json
import os
from pathlib import Path
import sys
import tempfile


def state(source):
    """Every file and directory, with what a write would change."""
    found = {}
    for directory, folders, files in os.walk(source):
        here = os.path.relpath(directory, source)
        if here == ".":
            folders[:] = [name for name in folders if name != ".git" and not name.startswith("build")]
        for name in files:
            info = os.lstat(os.path.join(directory, name))
            found[os.path.normpath(os.path.join(here, name))] = \
                [info.st_mode, info.st_size, info.st_mtime_ns]
        for name in folders:
            found[os.path.normpath(os.path.join(here, name)) + "/"] = None
    return found


def differences(before, after):
    return ([f"new: {path}" for path in sorted(after.keys() - before.keys())]
            + [f"gone: {path}" for path in sorted(before.keys() - after.keys())]
            + [f"changed: {path}" for path in sorted(before.keys() & after.keys())
               if before[path] != after[path]])


def self_test():
    with tempfile.TemporaryDirectory() as directory:
        source = Path(directory)
        for name in ("kept", "changed", "gone", "build-dev/object", ".git/index"):
            (source / name).parent.mkdir(exist_ok=True)
            (source / name).write_text("a")
        before = json.loads(json.dumps(state(source)))
        assert differences(before, state(source)) == []
        (source / "build-dev/object").write_text("other")
        (source / ".git/index").write_text("other")
        assert differences(before, state(source)) == []
        (source / "changed").write_text("other")
        (source / "gone").unlink()
        (source / "__pycache__").mkdir()
        (source / "__pycache__/x.pyc").write_text("")
        assert differences(before, state(source)) == [
            "new: __pycache__/", "new: __pycache__/x.pyc", "gone: gone", "changed: changed"]


def main(arguments):
    if arguments == ["--self-test"]:
        self_test()
        return 0
    action, source, file = arguments
    if action == "save":
        Path(file).write_text(json.dumps(state(source)))
        return 0
    found = differences(json.loads(Path(file).read_text()), state(source))
    if found:
        print("Written to the source tree during the tests:", *found, sep="\n  ")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
