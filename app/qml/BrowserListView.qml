// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

ListView {
    id: list
    required property BrowserModel browserModel
    model: browserModel

    // Replacing the previous array returned the view to the first row. A
    // QAbstractListModel reset keeps currentIndex unless the view resets it.
    Connections {
        target: list.browserModel
        function onRowsReplaced() {
            list.currentIndex = list.count > 0 ? 0 : -1
            list.positionViewAtBeginning()
        }
    }
}
