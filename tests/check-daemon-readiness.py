# SPDX-License-Identifier: GPL-3.0-or-later
"""Catch ad hoc daemon launches and polling for daemon readiness."""

import argparse
import ast
from pathlib import Path
import re
import sys
import tempfile


DAEMON = r"(?<![\w-])iputd(?![\w-])|\bIPUT_\w*DAEMON\b"
CPP_TOKEN = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|R"(\w*)\([\s\S]*?\)\1"'
                       r'|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]')
SPY = re.compile(r"\bQSignalSpy\s+(\w+)\s*[({][^;]*\bLibraryChanged\b[^;]*;")
SHELL_LOOP = re.compile(r"^\s*(?:for|while|until)\b[\s\S]*?^\s*done\b", re.M)
SHELL_QUERY = re.compile(r"\b(?:GetNameOwner|NameHasOwner|LibraryChanged|\w*_property)\b"
                         r"|\b(?:org\.freedesktop\.DBus\.Properties\.Get|busctl\s+[^\n]*get-property)\b")


def cpp_checks(text):
    scopes = []
    ends = {}
    for token in CPP_TOKEN.finditer(text):
        if token[0] == "{":
            scopes.append(token.start())
        elif token[0] == "}" and scopes:
            ends[scopes.pop()] = token.start()
    code = CPP_TOKEN.sub(lambda m: re.sub(r"[^\n]", " ", m[0])
                         if m[0].startswith(("//", "/*")) else m[0], text)
    for spy in SPY.finditer(code):
        end = min((end for start, end in ends.items() if start < spy.start() < end),
                  default=len(code))
        name = re.escape(spy[1])
        for wait in re.finditer(rf"\b{name}\s*\.\s*wait\s*\(|\bQTRY_\w+\s*\([^;]*?\b{name}\b",
                                code[spy.end():end]):
            yield code.count("\n", 0, spy.end() + wait.start()) + 1, "LibraryChanged readiness wait"
            break
    process = re.search(r"\bQProcess\b", code)
    if process and re.search(DAEMON, code):
        yield code.count("\n", 0, process.start()) + 1, "QProcess launch of iputd"


def python_checks(text):
    nodes = list(ast.walk(ast.parse(text)))
    subprocess_names = set()
    launch_names = set()
    for node in nodes:
        if isinstance(node, ast.Import):
            subprocess_names.update(alias.asname or alias.name for alias in node.names
                                    if alias.name == "subprocess")
        elif isinstance(node, ast.ImportFrom) and node.module == "subprocess":
            launch_names.update(alias.asname or alias.name for alias in node.names
                                if alias.name in {"Popen", "run"})
    paths = {"iputd", "daemon", "executable"}
    assignments = [node for node in nodes if isinstance(node, (ast.Assign, ast.AnnAssign))]
    while True:
        pattern = rf"{DAEMON}|\b(?:{'|'.join(sorted(paths))})\b"
        names = paths.copy()
        for node in assignments:
            if node.value and re.search(pattern, ast.unparse(node.value)):
                targets = node.targets if isinstance(node, ast.Assign) else [node.target]
                names.update(child.id for target in targets for child in ast.walk(target)
                             if isinstance(child, ast.Name))
        if paths == names:
            break
        paths = names
    for node in nodes:
        if not isinstance(node, ast.Call):
            continue
        function = node.func
        launch = ((isinstance(function, ast.Attribute) and function.attr in {"Popen", "run"}
                   and isinstance(function.value, ast.Name) and function.value.id in subprocess_names)
                  or (isinstance(function, ast.Name) and function.id in launch_names))
        if launch:
            args = node.args[0] if node.args else next(
                (kw.value for kw in node.keywords if kw.arg == "args"), None)
            if args and re.search(pattern, ast.unparse(args)):
                yield node.lineno, "subprocess launch of iputd"


def shell_checks(text):
    for loop in SHELL_LOOP.finditer(text):
        if SHELL_QUERY.search(loop[0]):
            yield text.count("\n", 0, loop.start()) + 1, "shell polling for daemon state"


def violations(root):
    for path in sorted(root.rglob("*")):
        rel = path.relative_to(root)
        if path.suffix in {".cpp", ".cc", ".cxx", ".h", ".hpp"} and rel != Path("support/daemon-launch.cpp"):
            checks = cpp_checks
        elif rel.parent == Path("vm") and path.suffix == ".py" and rel.name != "daemon_launch.py":
            checks = python_checks
        elif path.is_file() and path.suffix in {"", ".sh"} and rel != Path("support/daemon-launch.sh"):
            with path.open("rb") as candidate:
                if not re.match(rb"#![^\n]*\b(?:bash|sh)\b", candidate.readline(256)):
                    continue
            checks = shell_checks
        else:
            continue
        for line, problem in checks(path.read_text(encoding="utf-8")):
            yield f"{rel}:{line}: {problem}; use the daemon readiness helper"


def self_test():
    with tempfile.TemporaryDirectory(prefix="iput-readiness-guard-") as directory:
        root = Path(directory)
        (root / "vm").mkdir()
        (root / "support").mkdir()
        spy = "void f() { QSignalSpy spy(&daemon, &Service::LibraryChanged); "
        (root / "spy.cpp").write_text(spy + "\nQTRY_COMPARE(spy.count(), 1); }\n")
        (root / "spy-wait.cpp").write_text(spy + "\nQVERIFY(spy.wait()); }\n")
        (root / "ordinary.cpp").write_text(spy + "QCOMPARE(spy.count(), 1); }\n"
                                           "void g() { QTRY_COMPARE(other.count(), 1); }\n")
        process = 'void f() { QProcess daemon; daemon.start("/build/daemon/iputd"); }\n'
        (root / "process.cpp").write_text(process)
        (root / "support/daemon-launch.cpp").write_text(process)
        (root / "vm/popen.py").write_text('import subprocess\nsubprocess.Popen(["iputd"])\n')
        run = 'from subprocess import run as start\nprogram = build / "daemon/iputd"\nstart([program])\n'
        (root / "vm/run.py").write_text(run)
        (root / "vm/daemon_launch.py").write_text(run)
        (root / "owner-poll").write_text("#!/usr/bin/env bash\nwhile ! GetNameOwner; do\n"
                                         "    sleep 0.05\ndone\n")
        (root / "property-poll.sh").write_text("#!/bin/bash\nfor ((i=0; i<10; ++i)); do\n"
                                               "    device_property State | grep ready && break\n"
                                               "    sleep 0.05\ndone\n")
        (root / "icon-wait").write_text("#!/bin/bash\nwhile ! test -f icon.png; do\n"
                                        "    sleep 0.05\ndone\n")
        actual = list(violations(root))
        for failure in actual:
            print(failure)
        expected = {"process.cpp:1: QProcess launch of iputd", "spy-wait.cpp:2: LibraryChanged readiness wait",
                    "spy.cpp:2: LibraryChanged readiness wait", "vm/popen.py:2: subprocess launch of iputd",
                    "vm/run.py:3: subprocess launch of iputd",
                    "owner-poll:2: shell polling for daemon state",
                    "property-poll.sh:2: shell polling for daemon state"}
        assert {line.split(";", 1)[0] for line in actual} == expected, actual
        print("Guard self-test caught all seven planted violations and allowed the controls.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    failures = list(violations(args.root))
    if failures:
        print("\n".join(failures), file=sys.stderr)
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
