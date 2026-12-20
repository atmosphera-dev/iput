# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep new whole-file reads out of the daemon's production code."""

import argparse
from collections import Counter
from pathlib import Path
import re
import sys


# Named follow-up owners in the memory budget plan. Only these existing
# structured-file/child-output calls are allowed until their limits land.
LEGACY_READS = {
    # Installed desktop/SVG metadata and bundled Qt resources, not library media.
    "app/app-icon.cpp": {"current": 1, "input": 1, "file": 1, "desktop": 1},
    "app/bridge/device-artwork.cpp": {"file": 1},
    "core/backup/backup.cpp": {"file": 2, "stateFile": 1},
    "core/device/device_identity.cpp": {"file": 1},
    "core/device/gpod_database.cpp": {"file": 2},
    "core/library/library_index.cpp": {"file": 1, "playlist": 1},
    "core/media/conversion_cache.cpp": {"sidecar": 1},
    "core/media/frame_art.cpp": {"file": 1},
    "core/staging/staging_folder.cpp": {"file": 3, "original": 1},
    "daemon/logic.cpp": {"file": 1},
    "daemon/settings.cpp": {"file": 1},
}

WHOLE_FILE = re.compile(r"\b(?:[A-Za-z_]\w*\s*(?:\.|->|::)\s*)?\breadAll\s*\(\s*\)"
                        r"|\b(?:w?ifstream|basic_ifstream)\b")
RECEIVER = re.compile(r"(\w+)\s*(?:\.|->)\s*readAll")
OWNERS = {"core/io/one-pass-io.cpp", "playback/preview-worker.cpp"}
NOISE = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'')
TOKENS = re.compile(r"\b(?:for|while|do)\b|[(){};]")
RAW_READ = re.compile(r"(?:\.|->|::)\s*read\s*\(|\b(?:pread|fread)\s*\(")
# Fixed-size metadata headers and single bounded artwork input, not streams.
HEADER_READS = {
    "core/media/probe.cpp": {"file.read(1)"},
    "core/media/tag_preservation.cpp": {"file.read(skip)", "file.read(qMin<qint64>(media - start, 10))"},
    "daemon/work.cpp": {"file.read(16 * 1024 * 1024 + 1)"},
}


def loop_spans(code):
    tokens = list(TOKENS.finditer(code))
    pairs = {}
    stack = []
    for index, token in enumerate(tokens):
        if token[0] in {"(", "{"}:
            stack.append(index)
        elif token[0] in {")", "}"} and stack:
            pairs[stack.pop()] = index
    for index, token in enumerate(tokens[:-1]):
        if token[0] == "do":
            body = index + 1
        elif token[0] in {"for", "while"} and tokens[index + 1][0] == "(":
            closing = pairs.get(index + 1)
            if closing is None:
                continue
            body = closing + 1
        else:
            continue
        if body == len(tokens):
            continue
        end = pairs.get(body, body)
        yield token.start(), tokens[end].end()


def loop_violations(path, code):
    headers = HEADER_READS.get(path, set())
    rejected = set()
    for start, end in loop_spans(code):
        for match in RAW_READ.finditer(code, start, end):
            line_start = code.rfind("\n", 0, match.start()) + 1
            line_end = code.find("\n", match.end())
            line = code[line_start:line_end if line_end >= 0 else len(code)]
            if match.start() not in rejected and not any(header in line for header in headers):
                rejected.add(match.start())
                yield f"{path}:{code.count(chr(10), 0, match.start()) + 1}: read in loop"


def violations(path, source):
    if path in OWNERS:
        return
    source = NOISE.sub(lambda match: re.sub(r"[^\n]", " ", match[0]), source)
    allowances = Counter(LEGACY_READS.get(path, {}))
    for match in WHOLE_FILE.finditer(source):
        receiver = RECEIVER.match(match[0])
        if receiver and allowances[receiver[1]] > 0:
            allowances[receiver[1]] -= 1
            continue
        yield f"{path}:{source.count(chr(10), 0, match.start()) + 1}: {match[0]}"
    yield from loop_violations(path, source)


def scan(root):
    for directory in ("app", "cli", "client", "core", "daemon", "playback", "tools"):
        for path in sorted((root / directory).rglob("*")):
            if path.suffix in {".h", ".cpp", ".hh", ".cc", ".hpp", ".cxx"}:
                yield from violations(path.relative_to(root).as_posix(), path.read_text())


def self_test():
    assert not list(violations("core/media/new.cpp", "return streamFile(path, consume);"))
    assert len(list(violations("core/media/new.cpp", "return media.readAll();"))) == 1
    assert len(list(violations("daemon/new.h", "std :: ifstream input(path);"))) == 1
    legacy = "return file.readAll();"
    assert not list(violations("daemon/settings.cpp", legacy))
    assert len(list(violations("daemon/settings.cpp", legacy + "\n" + legacy))) == 1
    samples = (
        "while (start < end) { const auto b = file.read(qMin(end - start, chunk)); }",
        "for (auto n = ::pread(fd, buf, count, start); n > 0; n = 0) {}",
        "while (at < length) at += file\n  ->read(buffer, length - at);",
        "do { offset += media.read(buf, n); } while (offset < end);",
    )
    for loop in samples:
        assert len(list(violations("core/media/new.cpp", loop))) == 1, loop
        for owner in OWNERS:
            assert not list(violations(owner, loop)), (owner, loop)
    assert not list(violations("core/media/new.cpp", '// while (true) { file.read(1); }'))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    failures = list(scan(args.root))
    if failures:
        print("Use the shared streaming or bounded I/O helper:\n" + "\n".join(failures),
              file=sys.stderr)
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
