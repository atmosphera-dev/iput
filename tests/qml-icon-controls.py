#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reject painted captions inside standard and custom QML action controls."""
import re
import sys
from pathlib import Path


CONTROLS = {
    'AbstractButton', 'ActionButton', 'Button', 'CheckBox', 'ChoiceBox',
    'ChoiceDelegate', 'ChoiceRadio', 'ItemDelegate', 'RadioButton', 'Switch',
    'AppSwitch', 'TabButton', 'ToolButton', 'SourceButton', 'Swatch', 'Section',
}
CAPTIONS = {'Text', 'Label', 'BodyText', 'PlainText', 'LabelText'}
# A shared control may retain text for a11y without painting it. These two
# captions are menu/dialog choice content, not command labels.
CUSTOM_CAPTIONS = {'ChoiceDelegate.qml', 'ColorPicker.qml'}
# The video card's existing faces are replaced by the subsequent video item.
STAGED_TRANSITION = {'AppSwitch.qml', 'VideoPreviewDialog.qml'}
TOKENS = re.compile(r'//[^\n]*|/\*[\s\S]*?\*/|"(?:\\.|[^"\\])*"|'
                    r"'(?:\\.|[^'\\])*'|[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*|[{}:]")


def violations(source, filename):
    stack = []
    previous = ''
    for token in TOKENS.finditer(source):
        word = token.group()
        if word.startswith(('/', '"', "'")):
            continue
        if word == '{':
            stack.append(previous.rsplit('.', 1)[-1])
        elif word == '}':
            if stack:
                stack.pop()
        elif word == ':' and stack:
            line = source.count('\n', 0, token.start()) + 1
            if (previous == 'text' and stack[-1] in CAPTIONS
                    and any(kind in CONTROLS for kind in stack[:-1])
                    and filename not in CUSTOM_CAPTIONS | STAGED_TRANSITION | {'ActionButton.qml'}):
                yield line, 'painted text in a control; move its name to the tooltip and a11y'
            if previous == 'display' and stack[-1] in CONTROLS and filename not in STAGED_TRANSITION:
                value = TOKENS.search(source, token.end())
                if value and not value.group().endswith('.IconOnly'):
                    yield line, 'a control display override must be IconOnly'
            if (previous == 'text' and stack[-1] in {'Button', 'ToolButton', 'Switch', 'CheckBox', 'RadioButton', 'TabButton'}):
                # Custom icon content on a raw Qt control must make it explicit
                # that the text is an accessible name, never the stock caption.
                end = source.find('\n', token.end())
                if not re.search(r'display\s*:\s*[\w.]*IconOnly|contentItem\s*:', source[end:]):
                    yield line, 'plain Qt button text with no icon-only content'
        previous = word


def main():
    if sys.argv[1:] == ['--self-test']:
        assert list(violations('ActionButton { contentItem: Text { text: "Bad" } }', 'X.qml'))
        assert list(violations('ActionButton { display: AbstractButton.TextOnly }', 'X.qml'))
        assert list(violations('Button { text: "Bad" }', 'X.qml'))
        assert not list(violations('ActionButton { text: "Name"; glyph: icon }', 'X.qml'))
        assert not list(violations('ActionButton { AppToolTip { text: "Name" } }', 'X.qml'))
        assert not list(violations('ColumnLayout { Text { text: "Content" } }', 'X.qml'))
        return 0
    errors = [f'{path}:{line}: {message}'
              for path in sorted(Path(sys.argv[1]).glob('*.qml'))
              for line, message in violations(path.read_text(), path.name)]
    for error in errors:
        print(error, file=sys.stderr)
    return bool(errors)


if __name__ == '__main__':
    sys.exit(main())
