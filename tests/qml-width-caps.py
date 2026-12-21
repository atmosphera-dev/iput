#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject width caps taken from an un-rounded implicitWidth.

Layouts snap item widths to whole pixels. A cap at a fractional natural width
is snapped below the text's width, so the text elides or wraps although it
fits. Width caps derived from an implicit width must round up with Math.ceil.
"""
import re
import sys
from pathlib import Path

CAPS = {'width', 'Layout.maximumWidth', 'Layout.preferredWidth'}
IMPLICIT = re.compile(r'(?:^|\.)implicit(?:Content)?Width$')
NAME = re.compile(r'[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*')
TOKENS = re.compile(r'(?P<comment>//[^\n]*|/\*[\s\S]*?\*/)|'
                    r'"(?:\\[\s\S]|[^"\\])*"|'
                    r"'(?:\\[\s\S]|[^'\\])*'|`(?:\\[\s\S]|[^`\\])*`|"
                    r'[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*|&&|\|\||\?\?|\S')
# A line break after one of these continues the expression.
CONTINUES = {'?', ':', '+', '-', '*', '/', '(', '[', ',', '&&', '||', '??', '!', '<', '>', '='}


def starts_statement(source, tokens, index):
    if index == 0:
        return True
    before = tokens[index - 1]
    return before.group() in ('{', ';') or (
        '\n' in source[before.end():tokens[index].start()] and before.group() not in CONTINUES)


def expression(source, tokens, start):
    """Tokens of the binding value that begins at tokens[start]."""
    depth = 0
    end = start
    while end < len(tokens):
        word = tokens[end].group()
        if depth == 0 and end > start:
            if word in (';', '}'):
                break
            if (starts_statement(source, tokens, end) and NAME.fullmatch(word)
                    and end + 1 < len(tokens) and tokens[end + 1].group() in (':', '{')):
                break
        if word in ('(', '[', '{'):
            depth += 1
        elif word in (')', ']', '}'):
            depth -= 1
        end += 1
    return tokens[start:end]


def unceiled(value):
    """True when an implicit width is used outside Math.ceil(...)."""
    ceil_depths = []
    depth = 0
    for index, token in enumerate(value):
        word = token.group()
        if word == '(':
            depth += 1
            if index and value[index - 1].group() == 'Math.ceil':
                ceil_depths.append(depth)
        elif word == ')':
            if ceil_depths and ceil_depths[-1] == depth:
                ceil_depths.pop()
            depth -= 1
        elif IMPLICIT.search(word) and not ceil_depths:
            return True
    return False


def violations(source):
    tokens = [token for token in TOKENS.finditer(source) if not token.group('comment')]
    for index in range(len(tokens) - 2):
        key = tokens[index].group()
        if (key in CAPS and tokens[index + 1].group() == ':'
                and starts_statement(source, tokens, index)
                and unceiled(expression(source, tokens, index + 2))):
            line = source.count('\n', 0, tokens[index].start()) + 1
            yield line, f'{key} capped at an implicit width; round it up with Math.ceil'


def main():
    if sys.argv[1:] == ['--self-test']:
        cases = [
            (True, 'Text { Layout.maximumWidth: implicitWidth }'),
            (True, 'Text { Layout.preferredWidth: implicitWidth; elide: Text.ElideRight }'),
            (True, 'Item { width: Math.min(implicitWidth, parent.width) }'),
            (True, 'Item { Layout.maximumWidth: label.implicitWidth + 2 * Theme.gap }'),
            (True, 'Item { Layout.maximumWidth: shown ? Math.ceil(implicitWidth) : implicitWidth }'),
            (True, 'Item { Layout.maximumWidth: shown ?\n implicitWidth : 0 }'),
            (True, 'Item { Layout.maximumWidth: Math.ceil(a) + implicitContentWidth }'),
            (True, 'Item {\n Layout.fillWidth: true\n Layout.maximumWidth: implicitWidth\n}'),
            (False, 'Text { Layout.maximumWidth: Math.ceil(implicitWidth) }'),
            (False, 'Item { width: Math.min(Math.ceil(implicitWidth), parent.width) }'),
            (False, 'Item { Layout.preferredWidth: Math.ceil(label.implicitWidth) + Theme.gap }'),
            (False, 'Item { Layout.maximumWidth: shown ? Infinity : Math.ceil(implicitWidth) }'),
            (False, 'Item { Layout.maximumWidth: Math.ceil(Math.max(implicitWidth, 4)) }'),
            (False, 'Item { Layout.maximumWidth: Theme.rowStatusWidth }'),
            (False, 'Item { Layout.minimumWidth: implicitWidth }'),
            (False, 'Item { implicitWidth: content.implicitWidth }'),
            (False, 'Item { contentWidth: Math.max(width, form.implicitWidth) }'),
            (False, 'Item { Layout.maximumWidth: naturalWidth\n implicitWidth: label.implicitWidth }'),
            (False, 'Item { // Layout.maximumWidth: implicitWidth\n }'),
            (False, 'Item { property string note: "width: implicitWidth" }'),
            (False, 'Item { width: 4; Text { text: implicitWidth } }'),
        ]
        for rejected, source in cases:
            assert bool(list(violations(source))) == rejected, source
        return 0
    errors = [f'{path}:{line}: {message}'
              for path in sorted(Path(sys.argv[1]).rglob('*.qml'))
              for line, message in violations(path.read_text())]
    for error in errors:
        print(error, file=sys.stderr)
    return bool(errors)


if __name__ == '__main__':
    sys.exit(main())
