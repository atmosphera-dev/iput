// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

ListView {
    id: list
    required property BrowserModel browserModel
    model: browserModel
    property real scrollBeforeReset: 0
    property bool currentWasVisible: false
    onCurrentIndexChanged: list.browserModel?.setCurrentRow(list.currentIndex)

    Connections {
        target: list.browserModel
        function onModelAboutToBeReset() {
            list.scrollBeforeReset = list.contentY - list.originY
            const row = list.currentItem
            list.currentWasVisible = row !== null && row.y < list.contentY + list.height
                                     && row.y + row.height > list.contentY
        }
        function onRowsReplaced(contextChanged: bool, keepRow: int) {
            if (contextChanged || keepRow < 0) {
                list.currentIndex = list.count > 0 ? 0 : -1
                list.positionViewAtBeginning()
            } else {
                list.currentIndex = keepRow
                list.contentY = list.originY + list.scrollBeforeReset
                if (list.currentWasVisible)
                    list.positionViewAtIndex(keepRow, ListView.Visible)
                else
                    list.returnToBounds()
            }
        }
    }
}
