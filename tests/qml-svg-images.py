#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject SVG images that are rasterized at their intrinsic size and then scaled.

An Image or IconImage whose source is an SVG (a .svg path or DeviceArtwork) must
be the shared SvgImage component or set its own sourceSize.
"""
import re
import sys
from pathlib import Path

IMAGES = {'Image', 'IconImage', 'AnimatedImage', 'BorderImage'}
TOKENS = re.compile(r'(?P<comment>//[^\n]*|/\*[\s\S]*?\*/)|'
                    r'"(?:\\[\s\S]|[^"\\])*"|'
                    r"'(?:\\[\s\S]|[^'\\])*'|`(?:\\[\s\S]|[^`\\])*`|"
                    r'[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*|\S')


def svg_source(tokens):
    return any(token.endswith('.svg"') or token.endswith(".svg'") or token.endswith('.svg`')
               or token.startswith('DeviceArtwork.') for token in tokens)


def binding(tokens, start):
    """The tokens of one binding value, up to its statement end."""
    depth = 0
    value = []
    for token, newline in tokens[start:]:
        if depth == 0 and value and (newline or token in (';', '}')):
            break
        if token in '([{':
            depth += 1
        elif token in ')]}':
            depth -= 1
        value.append(token)
    return value


def violations(source):
    tokens, starts = [], []
    last = 0
    for match in TOKENS.finditer(source):
        if match.group('comment'):
            continue
        tokens.append((match.group(), '\n' in source[last:match.start()]))
        starts.append(match.start())
        last = match.end()
    stack = []
    for index, (word, _) in enumerate(tokens):
        if word == '{':
            kind = tokens[index - 1][0].rsplit('.', 1)[-1] if index else ''
            stack.append({'kind': kind, 'source': None, 'sized': False})
        elif word == '}':
            if stack:
                item = stack.pop()
                if item['kind'] in IMAGES and item['source'] and not item['sized']:
                    yield item['source'], f"{item['kind']} with an SVG source needs SvgImage or sourceSize"
        elif word == ':' and stack and index >= 1:
            key = tokens[index - 1][0]
            before = tokens[index - 2] if index >= 2 else ('{', True)
            if before[0] not in ('{', '}', ';') and not tokens[index - 1][1]:
                continue
            if key == 'source' and svg_source(binding(tokens, index + 1)):
                stack[-1]['source'] = source.count('\n', 0, starts[index]) + 1
            elif key == 'sourceSize' or key.startswith('sourceSize.'):
                stack[-1]['sized'] = True


def main():
    if sys.argv[1:] == ['--self-test']:
        rejected = [
            'Image { source: DeviceArtwork.frame(a, b) }',
            'Image { anchors.fill: parent\n source: Theme.assets + "scene.svg" }',
            'Impl.IconImage { source: Theme.assets + "i-folder.svg"; color: ink }',
            'Item { component Mark: Impl.IconImage { source: "i-x.svg" } }',
            'Image { source: cond ? "" : DeviceArtwork.frame(a,\n b) }',
            'Image { sourceSize: Qt.size(1, 1)\n Image { source: "x.svg" } }',
        ]
        accepted = [
            'SvgImage { source: DeviceArtwork.frame(a, b) }',
            'Image { source: "wordmark.png" }',
            'Image { source: "scene.svg"; sourceSize: Qt.size(width, height) }',
            'Image { sourceSize.width: 40\n source: Theme.assets + "x.svg" }',
            'Image { // source: "x.svg"\n source: cover }',
            'Item { property string note: "Image { source: \\"x.svg\\" }" }',
        ]
        for source in rejected:
            assert list(violations(source)), source
        for source in accepted:
            assert not list(violations(source)), source
        return 0
    errors = [f'{path}:{line}: {message}'
              for path in sorted(Path(sys.argv[1]).rglob('*.qml'))
              for line, message in violations(path.read_text())]
    for error in errors:
        print(error, file=sys.stderr)
    return bool(errors)


if __name__ == '__main__':
    sys.exit(main())
