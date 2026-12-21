#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject hand-drawn iPods in QML: the iPod comes from the user's SVGs via DeviceArtwork."""
import re
import sys
from pathlib import Path

CODE = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\[\s\S]|[^"\\])*"|\'(?:\\[\s\S]|[^\'\\])*\'')
BANNED = re.compile(r'\b(IpodDrawing|PathSvg)\b')
# The user's iPod SVGs reach QML only as DeviceArtwork data URLs.
ASSET = re.compile(r'(full_body[\w-]*|ipod_[\w-]+)\.svg')
COMMENT = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/')


def violations(name, source):
    if name == 'IpodDrawing.qml':
        yield 1, 'IpodDrawing must not exist; draw the iPod through DeviceArtwork'
    code = CODE.sub(lambda match: re.sub(r'[^\n]', ' ', match.group()), source)
    for match in BANNED.finditer(code):
        line = code.count('\n', 0, match.start()) + 1
        yield line, f'{match.group()}: draw the iPod through DeviceArtwork'
    uncommented = COMMENT.sub(lambda match: re.sub(r'[^\n]', ' ', match.group()), source)
    for match in ASSET.finditer(uncommented):
        line = uncommented.count('\n', 0, match.start()) + 1
        yield line, f'{match.group()}: load iPod artwork through DeviceArtwork'


def main():
    if sys.argv[1:] == ['--self-test']:
        assert list(violations('IpodDrawing.qml', 'Item {}'))
        assert list(violations('X.qml', 'Item { IpodDrawing { mini: true } }'))
        assert list(violations('X.qml', 'Shape { ShapePath { PathSvg { path: "M0 0" } } }'))
        assert not list(violations('X.qml', 'DeviceMiniature { bodyColor: body }'))
        assert not list(violations('X.qml', '// IpodDrawing was replaced\nItem {}'))
        assert not list(violations('X.qml', 'Text { text: "PathSvg" }'))
        assert list(violations('X.qml', 'SvgImage { source: Theme.assets + "full_body_off.svg" }'))
        assert list(violations('X.qml', 'Image { source: "ipod_top_2-5D.svg" }'))
        assert not list(violations('X.qml', '// full_body_off.svg via DeviceArtwork\nItem {}'))
        assert not list(violations('X.qml', 'Image { source: "null-state-ipod-2x.png" }'))
        return 0
    errors = [f'{path}:{line}: {message}'
              for path in sorted(Path(sys.argv[1]).rglob('*.qml'))
              for line, message in violations(path.name, path.read_text())]
    for error in errors:
        print(error, file=sys.stderr)
    return bool(errors)


if __name__ == '__main__':
    sys.exit(main())
