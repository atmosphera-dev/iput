// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

// Starts a metadata fix. `busy` lasts from the click until the fix is done, also while it waits
// for other work.
ActionButton {
    property string label
    text: busy ? "Fixing metadata..." : label
    glyph: Theme.assets + "i-wand.svg"
    quiet: true
}
