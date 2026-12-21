#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Whole-program unused-function gate; tests cannot make production code live."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile
import xml.etree.ElementTree as ET


SCOPES = {"core", "daemon", "client"}
PRODUCTION = (*sorted(SCOPES), "app", "cli", "colors", "playback")


def read_allowlist(path):
    entries = set()
    for line in path.read_text().splitlines():
        entry, _, comment = line.partition("#")
        if entry.strip():
            if not comment.strip():
                raise ValueError("Every allowlist entry needs its public-API reason")
            entries.add(entry.strip())
    return entries


def inspect(root, allowlist):
    sources = [str(path.relative_to(root)) for folder in PRODUCTION
               for path in sorted((root / folder).rglob("*.cpp"))]
    command = ["cppcheck", "--enable=unusedFunction", "--library=qt", "--std=c++20",
               "--language=c++", "--xml", "--xml-version=2", "-D__has_feature(x)=0",
               "-Icore", "-Idaemon", "-Iclient", *sources]
    result = subprocess.run(command, cwd=root, capture_output=True, text=True, check=False)
    if result.returncode or not result.stderr.strip():
        raise RuntimeError(result.stderr or "cppcheck did not produce diagnostics")
    errors = ET.fromstring(result.stderr).findall("./errors/error")
    findings = []
    for error in errors:
        location = error.find("location")
        if location is None:
            continue
        path = Path(location.attrib["file"])
        if path.is_absolute():
            path = path.relative_to(root)
        if path.parts[0] not in SCOPES:
            continue
        if error.attrib["id"] != "unusedFunction":
            if error.attrib["severity"] == "error":
                findings.append(f"{path}: {error.attrib['msg']}")
            continue
        match = re.search(r"The function '([^']+)' is never used", error.attrib["msg"])
        if not match:
            raise RuntimeError("Unrecognized cppcheck unusedFunction diagnostic")
        key = f"{path.as_posix()}:{match.group(1)}"
        if key not in allowlist:
            findings.append(key)
    return findings


def self_test():
    with tempfile.TemporaryDirectory(prefix="iput-unused-functions-") as directory:
        root = Path(directory)
        for folder in (*PRODUCTION, "tests"):
            (root / folder).mkdir()
        (root / "core/functions.cpp").write_text(
            "int unreachableFunction() { return 1; }\n"
            "int testOnlyFunction() { return 2; }\n"
            "int liveFunction() { return 3; }\n"
            "class Api { public: int unusedMember(); };\n"
            "int Api::unusedMember() { return 4; }\n")
        (root / "app/main.cpp").write_text(
            "int liveFunction(); int main() { return liveFunction(); }\n")
        (root / "tests/test.cpp").write_text(
            "int testOnlyFunction(); int test() { return testOnlyFunction(); }\n")
        expected = {"core/functions.cpp:unreachableFunction", "core/functions.cpp:testOnlyFunction",
                    "core/functions.cpp:unusedMember"}
        actual = set(inspect(root, set()))
        if actual != expected:
            raise AssertionError(f"Expected {expected}, got {actual}")
        if inspect(root, expected):
            raise AssertionError("Explicit allowlist was not honored")
    print("unused-function guard self-test passed (free, member, test-only, live and allowlisted)")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("root", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    root = args.root.resolve()
    findings = inspect(root, read_allowlist(root / "tests/unused-functions.allowlist"))
    if findings:
        print("Unreferenced production functions (wire them, or explain the public API explicitly):")
        print("\n".join(findings))
        return 1
    print("unused-function guard passed (core, daemon, client; production callers only)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
