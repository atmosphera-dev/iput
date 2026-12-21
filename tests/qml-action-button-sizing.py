#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject ActionButton instances that size themselves: ActionButton owns its width and padding.

A file whose root object is an ActionButton counts as an instance too.
"""
import re
import sys
from pathlib import Path

BUTTONS = {'ActionButton'}
SIZING = {'implicitWidth', 'width', 'padding', 'horizontalPadding', 'leftPadding', 'rightPadding'}
TOKENS = re.compile(r'(?P<comment>//[^\n]*|/\*[\s\S]*?\*/)|'
                    r'"(?:\\[\s\S]|[^"\\])*"|'
                    r"'(?:\\[\s\S]|[^'\\])*'|`(?:\\[\s\S]|[^`\\])*`|"
                    r'[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*|\S')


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
            stack.append(kind)
        elif word == '}':
            if stack:
                stack.pop()
        elif word == ':' and stack and stack[-1] in BUTTONS and index >= 1:
            key = tokens[index - 1][0]
            before = tokens[index - 2] if index >= 2 else ('{', True)
            if before[0] not in ('{', '}', ';') and not tokens[index - 1][1]:
                continue
            if key in SIZING:
                line = source.count('\n', 0, starts[index]) + 1
                yield line, f'ActionButton sets {key}; ActionButton owns its sizing'


def main():
    if sys.argv[1:] == ['--self-test']:
        rejected = [
            'ActionButton { implicitWidth: implicitContentWidth + 2 * Theme.gap }',
            'Row { ActionButton { text: "a"\n width: 40 } }',
            'ActionButton { leftPadding: 0; rightPadding: leftPadding }',
            'Repeater { delegate: ActionButton { horizontalPadding: 2 } }',
            'ActionButton { id: b\n padding: Theme.zero }',
        ]
        accepted = [
            'ActionButton { text: "a"; contentItem: RowLayout { implicitWidth: 4 } }',
            'ActionButton { Layout.preferredWidth: 40 }',
            'Button { implicitWidth: 40 }',
            'ActionButton { // width: 40\n text: "a" }',
            'ActionButton { property string note: "width: 40" }',
            'ActionButton { topPadding: 0 }',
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
