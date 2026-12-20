# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject legacy iPut namespaces and names derived from SERVICE in tests."""

import argparse
import os
from pathlib import Path
import re
from tempfile import TemporaryDirectory


LEGACY = re.compile(rb"org[.]iput|/org[/]iput")
LEGACY_APP = re.compile(rb"org[.]iput[.]IPut(?:-plastic-light(?:[.]png)?)?(?![\w./-])")
APP_MIGRATION = {Path("app/app-icon.cpp"), Path("tests/tst_app_icon.cpp")}
DERIVED_TEST_NAME = re.compile(rb"\bSERVICE\s*\+\s*['\"]\.")


def violations(root):
    for directory, dirs, files in os.walk(root):
        current = Path(directory)
        dirs[:] = sorted(name for name in dirs if name != ".git" and
                        not (current / name / "CMakeCache.txt").is_file())
        for name in sorted(dirs + files):
            path = current / name
            relative = path.relative_to(root)
            if LEGACY.search(os.fsencode(name)):
                yield f"{relative}: legacy namespace in file name"
            if name in dirs or name in {".git", ".envrc"} or path.is_symlink():
                continue
            if relative == Path("CHANGELOG.md"):
                continue
            contents = path.read_bytes()
            if relative.parts[0] == "tests":
                for match in DERIVED_TEST_NAME.finditer(contents):
                    line_number = contents.count(b"\n", 0, match.start()) + 1
                    yield f"{relative}:{line_number}: use the D-Bus contract instead of composing a name from SERVICE"
            for line_number, line in enumerate(contents.splitlines(), 1):
                if relative in APP_MIGRATION:
                    line = LEGACY_APP.sub(b"", line)
                if LEGACY.search(line):
                    yield f"{relative}:{line_number}: legacy namespace"


def self_test():
    with TemporaryDirectory() as directory:
        root = Path(directory)
        legacy = b"org." b"iput"
        source = root / "app/app-icon.cpp"
        source.parent.mkdir()
        source.write_bytes(b'auto oldAppId = "' + legacy + b'.IPut";\n')
        assert not list(violations(root))
        with source.open("ab") as file:
            file.write(b'auto planted = "' + legacy + b'.IPut1";\n')
        (root / "rogue.py").write_bytes(b'ROOT = "/' + legacy.replace(b".", b"/") + b'/IPut1"\n')
        activation = legacy.decode() + ".IPut1.service"
        (root / activation).touch()
        test = root / "tests/derived.py"
        test.parent.mkdir()
        test.write_bytes(
            b"from daemon_launch import DEVICE_INTERFACE, SERVICE\n"
            b"interface = DEVICE_INTERFACE\n"
            b'bad_interface = SERVICE' b' + ".Foo"\n'
            b"bad_name = (SERVICE\n" b"    + '.Bar')\n"
        )
        found = list(violations(root))
        assert set(found) == {
            "app/app-icon.cpp:2: legacy namespace",
            "rogue.py:1: legacy namespace",
            f"{activation}: legacy namespace in file name",
            "tests/derived.py:3: use the D-Bus contract instead of composing a name from SERVICE",
            "tests/derived.py:4: use the D-Bus contract instead of composing a name from SERVICE",
        }, found
        print(f"Rejected planted {legacy.decode()} literal, object path, activation file name, "
              "and names derived from SERVICE in tests.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    found = list(violations(args.root))
    for violation in found:
        print(violation)
    return int(bool(found))


if __name__ == "__main__":
    raise SystemExit(main())
