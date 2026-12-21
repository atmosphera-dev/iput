#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Keep QML action controls icon-only and choice options labeled.

An action control's name goes to its tooltip and accessible name. A choice
option's name is the content being chosen, so it must be painted."""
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
FACE_PROPERTIES = {'text', 'Accessible.name', 'display', 'glyph', 'contentItem', 'model',
                   'visible'}
# Shared choice option components and the binding each must paint as its label.
OPTION_COMPONENTS = {'ChoiceRadio.qml': 'radio.text', 'ChoiceDelegate.qml': 'choice.text'}
OPTION_CONTROLS = {name.removesuffix('.qml') for name in OPTION_COMPONENTS}
# Repeaters over these catalogs pick by picture: an action-style image picker whose
# names are tooltips. Every other catalog's options show their names.
IMAGE_CHOICES = {'ChoiceCatalog.appIcons'}
# Tabs over a catalog navigate between views; they are controls, not options.
NAVIGATION = {'TabButton'}
# ColorPicker's palette list paints color names, which are menu choice content.
CUSTOM_CAPTIONS = set(OPTION_COMPONENTS) | {'ColorPicker.qml'}
EMPTY = {'""', "''", '``', 'null', 'undefined'}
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


def is_option(enclosing, kind):
    """A delegate of a Repeater over a ChoiceCatalog list is one choice option."""
    if not enclosing or enclosing[-1][0] != 'Repeater' or kind in NAVIGATION:
        return False
    model = enclosing[-1][1].get('model')
    return bool(model and model[1].startswith('ChoiceCatalog.') and model[1] not in IMAGE_CHOICES)


def paints_label(kind, properties):
    """The element itself shows an option's name."""
    text = properties.get('text')
    if not text or text[1] in EMPTY:
        return False
    if kind in OPTION_CONTROLS:
        return 'contentItem' not in properties
    return (kind in CAPTIONS and 'visible' not in properties
            and text[1].rsplit('.', 1)[-1] in ('text', 'name'))


def control_violations(kind, properties, enclosing, filename, info=None):
    text = properties.get('text')
    in_option = any(state.get('option') for _, _, state in enclosing)
    if (text and kind in CAPTIONS and any(parent in CONTROLS for parent, _, _ in enclosing)
            and filename not in CUSTOM_CAPTIONS | {'ActionButton.qml'}
            and not in_option and not text[2]):
        yield text[0], 'painted text in a control; move its name to the tooltip and a11y'
    if info and info.get('option') and not info.get('label'):
        yield info['line'], 'a choice option must show its name (a ChoiceRadio or a caption)'
    if kind in OPTION_CONTROLS:
        if 'contentItem' in properties:
            yield properties['contentItem'][0], f'{kind} paints its own label; keep its contentItem'
        if not text or text[1] in EMPTY:
            yield info['line'] if info else 1, f'{kind} needs the option name as its text'
    if kind not in CONTROLS:
        return
    display = properties.get('display')
    if display and not display[1].endswith('.IconOnly'):
        yield display[0], 'a control display override must be IconOnly'
    if text and kind in STOCK_CONTROLS and not (display or 'contentItem' in properties):
        # Raw Qt controls with an accessible name must not paint the stock caption.
        yield text[0], 'plain Qt button text with no icon-only content'
    if kind == 'ActionButton':
        name = next((properties[key] for key in ('text', 'Accessible.name')
                     if key in properties and properties[key][1] not in EMPTY), None)
        if name and not any(key in properties and properties[key][1] not in EMPTY
                            for key in ('glyph', 'contentItem')):
            yield name[0], 'named ActionButton must supply a glyph or custom contentItem'


def violations(source, filename):
    tokens = [token for token in TOKENS.finditer(source) if not token.group('comment')]
    stack = []
    painted = set()
    previous = ''
    for index, token in enumerate(tokens):
        word = token.group()
        if word == '{':
            kind = previous.rsplit('.', 1)[-1]
            line = source.count('\n', 0, token.start()) + 1
            stack.append((kind, {}, {'option': is_option(stack, kind), 'line': line}))
        elif word == '}':
            if stack:
                kind, properties, info = stack.pop()
                if paints_label(kind, properties):
                    info['label'] = True
                    painted.add(properties['text'][1])
                if stack and info.get('label'):
                    stack[-1][2]['label'] = True
                yield from control_violations(kind, properties, stack, filename, info)
        elif word == ':' and stack and previous in FACE_PROPERTIES and index + 1 < len(tokens):
            before, key = tokens[index - 2:index]
            if before.group() in ('{', '}', ';') or '\n' in source[before.end():key.start()]:
                line = source.count('\n', 0, key.start()) + 1
                readout = previous == 'text' and exact_readout(source, tokens, index + 1,
                                                               READOUTS.get(filename))
                stack[-1][1][previous] = (line, tokens[index + 1].group(), readout)
        previous = word
    label = OPTION_COMPONENTS.get(filename)
    if label and label not in painted:
        yield 1, f'a choice option component must paint its label ({label}) with no visible: binding'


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
        # Choice options show their names; action buttons stay icon-only.
        repeater = 'Repeater { model: ChoiceCatalog.backupPolicies; delegate: %s }'
        options = [
            (False, 'ChoiceRadio { text: modelData.name; glyph: icon }'),
            (False, 'ColumnLayout { ChoiceRadio { text: option.modelData.name }\n'
                    ' Text { visible: detailed; text: option.modelData.detail } }'),
            (False, 'ActionButton { id: option; text: modelData.name\n'
                    ' contentItem: RowLayout { SvgImage {}\n Text { text: option.text } } }'),
            (False, 'ActionButton { id: card; text: modelData.name; contentItem: ColumnLayout {\n'
                    ' Image {}\n ChoiceRadio { text: card.text; displayOnly: true } } }'),
            (True, 'ActionButton { text: modelData.name; glyph: icon }'),
            (True, 'ActionButton { id: option; text: modelData.name\n'
                   ' contentItem: Item { SvgImage {} } }'),
            (True, 'ActionButton { id: option; text: modelData.name\n'
                   ' contentItem: Text { visible: hovered; text: option.text } }'),
            (True, 'ActionButton { id: option; text: modelData.name\n'
                   ' contentItem: Text { text: "Off" } }'),
            (True, 'ChoiceRadio { text: modelData.name; contentItem: Item {} }'),
            (True, 'ChoiceRadio { glyph: icon }'),
            (True, 'ChoiceRadio { text: "" }'),
        ]
        for rejected, delegate in options:
            source = repeater % delegate
            assert bool(list(violations(source, 'X.qml'))) == rejected, source
        assert list(violations('ChoiceRadio { glyph: icon }', 'X.qml'))
        # Navigation tabs and the app icon image picker are controls, not labeled options.
        assert not list(violations('Repeater { model: ChoiceCatalog.mediaTabs\n delegate: TabButton '
                                   '{ text: modelData.name; contentItem: Item {} } }', 'X.qml'))
        assert not list(violations('Repeater { model: ChoiceCatalog.appIcons\n delegate: ActionButton '
                                   '{ text: modelData.name; contentItem: Image {} } }', 'X.qml'))
        assert list(violations('Repeater { model: ChoiceCatalog.appIcons\n delegate: ActionButton '
                               '{ id: o; contentItem: Text { text: o.text } } }', 'X.qml'))
        # An action button outside a choice group still may not paint its name.
        assert list(violations('Repeater { model: folders; delegate: ActionButton { id: option\n'
                               ' contentItem: Text { text: option.text } } }', 'X.qml'))
        # The shared option components paint their own label.
        for file, label in OPTION_COMPONENTS.items():
            good = 'RadioButton { contentItem: RowLayout { Text { text: %s } } }' % label
            assert not list(violations(good, file)), file
            for bad in ['RadioButton { contentItem: Item { SvgImage {} } }',
                        'RadioButton { contentItem: Text { visible: hovered; text: %s } }' % label,
                        'RadioButton { AppToolTip { text: %s } }' % label]:
                assert list(violations(bad, file)), (file, bad)
        return 0
    errors = [f'{path}:{line}: {message}'
              for path in sorted(Path(sys.argv[1]).rglob('*.qml'))
              for line, message in violations(path.read_text(), path.name)]
    for error in errors:
        print(error, file=sys.stderr)
    return bool(errors)


if __name__ == '__main__':
    sys.exit(main())
