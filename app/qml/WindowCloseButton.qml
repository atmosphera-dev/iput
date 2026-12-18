// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Templates as T
import IPut.App

ActionButton {
    signal closeRequested()

    display: T.AbstractButton.IconOnly
    glyph: Theme.assets + "i-close.svg"
    text: "Close"
    Accessible.name: "Close iPut"
    quiet: true
    onClicked: closeRequested()
}
