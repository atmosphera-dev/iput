// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.Basic
import IPut.App

ScrollBar {
    id: bar
    hoverEnabled: true
    padding: Theme.hairGap
    minimumSize: 0.04
    contentItem: Rectangle {
        implicitWidth: Theme.smallGap
        implicitHeight: Theme.smallGap
        radius: Theme.smallGap / 2
        visible: bar.policy === ScrollBar.AlwaysOn || bar.size < 1
        color: bar.pressed ? Theme.ink : bar.hovered ? Theme.muted : Theme.ruleStrong
    }
    background: Rectangle {
        color: bar.active && bar.size < 1 ? Theme.hover : Theme.clear
        radius: Theme.smallGap / 2
    }
}
