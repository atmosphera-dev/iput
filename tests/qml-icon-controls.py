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
    'FolderAction',
}
CAPTIONS = {'Text', 'Label', 'BodyText', 'PlainText', 'LabelText'}
STOCK_CONTROLS = {'Button', 'ToolButton', 'Switch', 'CheckBox', 'RadioButton', 'TabButton'}
FACE_PROPERTIES = {'text', 'Accessible.name', 'display', 'glyph', 'contentItem'}
# A shared control may retain text for a11y without painting it. These two
# captions are menu/dialog choice content, not command labels.
CUSTOM_CAPTIONS = {'ChoiceDelegate.qml', 'ColorPicker.qml'}
# Library navigation and selects show current values, not command labels.
# Whitelist the specific bindings so unrelated captions in these components
# still fail.
READOUTS = {'BreadcrumbBar.qml': ('crumb.label',),
            'FolderKindPicker.qml': ('picker.value',),
            'ChoiceBox.qml': ('box.text',),
            'DevicePicker.qml': ('picker.selectedDevice', '?', '.', 'sidebarName', '?', '?', '""')}
TOKENS = re.compile(r'(?P<comment>//[^\n]*|/\*[\s\S]*?\*/)|'
                    r'"(?:\\[\s\S]|[^"\\])*"|'
                    r"'(?:\\[\s\S]|[^'\\])*'|`(?:\\[\s\S]|[^`\\])*`|"
                    r'[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*|\S')


def exact_readout(source, tokens, start, allowed):
    if not allowed:
        return False
    end = start + len(allowed)
    if tuple(token.group() for token in tokens[start:end]) != allowed or end >= len(tokens):
        return False
    if tokens[end].group() in (';', '}'):
        return True
    return (end + 1 < len(tokens) and tokens[end + 1].group() == ':'
            and re.fullmatch(r'[A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*', tokens[end].group())
            and '\n' in source[tokens[end - 1].end():tokens[end].start()])


def control_violations(kind, properties, enclosing, filename):
    text = properties.get('text')
    if (text and kind in CAPTIONS and any(parent in CONTROLS for parent, _ in enclosing)
            and filename not in CUSTOM_CAPTIONS | {'ActionButton.qml'}
            and not text[2]):
        yield text[0], 'painted text in a control; move its name to the tooltip and a11y'
    if kind not in CONTROLS:
        return
    display = properties.get('display')
    if display and not display[1].endswith('.IconOnly'):
        yield display[0], 'a control display override must be IconOnly'
    if text and kind in STOCK_CONTROLS and not (display or 'contentItem' in properties):
        # Raw Qt controls with an accessible name must not paint the stock caption.
        yield text[0], 'plain Qt button text with no icon-only content'
    if kind == 'ActionButton':
        empty = {'""', "''", '``', 'null', 'undefined'}
        name = next((properties[key] for key in ('text', 'Accessible.name')
                     if key in properties and properties[key][1] not in empty), None)
        if name and not any(key in properties and properties[key][1] not in empty
                            for key in ('glyph', 'contentItem')):
            yield name[0], 'named ActionButton must supply a glyph or custom contentItem'


def violations(source, filename):
    tokens = [token for token in TOKENS.finditer(source) if not token.group('comment')]
    stack = []
    previous = ''
    for index, token in enumerate(tokens):
        word = token.group()
        if word == '{':
            stack.append((previous.rsplit('.', 1)[-1], {}))
        elif word == '}':
            if stack:
                kind, properties = stack.pop()
                yield from control_violations(kind, properties, stack, filename)
        elif word == ':' and stack and previous in FACE_PROPERTIES and index + 1 < len(tokens):
            before, key = tokens[index - 2:index]
            if before.group() in ('{', '}', ';') or '\n' in source[before.end():key.start()]:
                line = source.count('\n', 0, key.start()) + 1
                readout = previous == 'text' and exact_readout(source, tokens, index + 1,
                                                               READOUTS.get(filename))
                stack[-1][1][previous] = (line, tokens[index + 1].group(), readout)
        previous = word


def main():
    if sys.argv[1:] == ['--self-test']:
        assert list(violations('ActionButton { contentItem: Text { text: "Bad" } }', 'X.qml'))
        assert list(violations('ActionButton { display: AbstractButton.TextOnly }', 'X.qml'))
        assert list(violations('Button { text: "Bad" }', 'X.qml'))
        assert not list(violations('ActionButton { text: "Name"; glyph: icon }', 'X.qml'))
        assert not list(violations('ActionButton { AppToolTip { text: "Name" } }', 'X.qml'))
        assert not list(violations('ColumnLayout { Text { text: "Content" } }', 'X.qml'))
        assert not list(violations('ActionButton { Text { text: crumb.label } }', 'BreadcrumbBar.qml'))
        assert list(violations('ActionButton { Text { text: "Choose" } }', 'BreadcrumbBar.qml'))
        for file, expr in [('BreadcrumbBar.qml', 'crumb.label'), ('ChoiceBox.qml', 'box.text'),
                           ('DevicePicker.qml', 'picker.selectedDevice?.sidebarName ?? ""')]:
            for value in [expr, expr + '; color: ink', expr + '\n color: ink']:
                assert not list(violations('ActionButton { Text { text: ' + value + ' } }', file))
            for value in [expr + ' + "Delete"', expr + '\n ? "Choose" : "Delete"']:
                assert list(violations('ActionButton { Text { text: ' + value + ' } }', file))
        assert list(violations('ActionButton { Text { text: "Folder kind" } }', 'ChoiceBox.qml'))
        assert list(violations('ActionButton { Text { text: picker.selectedDevice ? "Choose" : "Delete" } }',
                               'DevicePicker.qml'))
        cases = [
            (False, 'Button { text: "Run"; display: // caption stays hidden\n T.IconOnly }'),
            (True, 'Button { display: // not IconOnly\n T.TextOnly }'),
            (False, 'Button { display: /* comment */ T.IconOnly; text: "Run" }'),
            (True, 'Button { display: /* T.IconOnly */ T.TextOnly }'),
            (True, 'Button { display: "T.IconOnly" }'),
            (False, 'Button { text: "Run"; display: T.IconOnly }'),
            (False, 'Button { contentItem: Item {}; text: "Run" }'),
            (False, 'Button { text: "Run"; contentItem: Item {} }'),
            (True, 'Item { Button { text: "Run" }\n Button { display: T.IconOnly } }'),
            (True, 'Button { text: "Run"\n Item { contentItem: Item {} } }'),
            (True, 'Button { text: "Run"\n // display: T.IconOnly\n }'),
            (True, 'Button { text: "Run"\n property string note: "contentItem: Item {}" }'),
            (False, 'Item { /* Button { display: T.TextOnly } */ }'),
            (False, 'Item { property string note: "Button { display: T.TextOnly }" }'),
            (True, 'ActionButton { text: "Run" }'),
            (True, 'ActionButton { text: label; Item { glyph: icon } }'),
            (True, 'ActionButton { text: "Run"; glyph: "" }'),
            (False, 'ActionButton { glyph: icon; text: "Run" }'),
            (False, 'ActionButton { contentItem: Item {}; text: "Run" }'),
            (False, 'ActionButton { text: "" }'),
        ]
        for rejected, source in cases:
            assert bool(list(violations(source, 'X.qml'))) == rejected, source
        return 0
    errors = [f'{path}:{line}: {message}'
              for path in sorted(Path(sys.argv[1]).rglob('*.qml'))
              for line, message in violations(path.read_text(), path.name)]
    for error in errors:
        print(error, file=sys.stderr)
    return bool(errors)


if __name__ == '__main__':
    sys.exit(main())
