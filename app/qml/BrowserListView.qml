// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import IPut.App

ListView {
    id: list
    required property BrowserModel browserModel
    model: browserModel
    property real scrollBeforeReset: 0
    property bool currentWasVisible: false
    property bool focusedBeforeReset: false
    property string displayedLocation: ""
    property var savedLocations: ({})
    onCurrentIndexChanged: list.browserModel?.setCurrentRow(list.currentIndex)

    Connections {
        target: list.browserModel
        function onModelAboutToBeReset() {
            list.focusedBeforeReset = list.activeFocus
            list.scrollBeforeReset = list.contentY - list.originY
            const row = list.currentItem
            list.currentWasVisible = row !== null && row.y < list.contentY + list.height
                                     && row.y + row.height > list.contentY
            if (list.count > 0 && list.displayedLocation !== "")
                list.savedLocations[list.displayedLocation] = {
                    index: list.currentIndex, scroll: list.scrollBeforeReset, focused: list.activeFocus
                }
            if (list.activeFocus)
                list.parent.forceActiveFocus(Qt.OtherFocusReason)
        }
        function onRowsReplaced(contextChanged: bool, keepRow: int) {
            list.displayedLocation = list.browserModel.locationKey
            if (contextChanged || keepRow < 0) {
                const saved = contextChanged ? list.savedLocations[list.displayedLocation] : undefined
                list.currentIndex = list.count > 0 ? Math.min(saved?.index ?? 0, list.count - 1) : -1
                if (saved && list.count > 0) {
                    list.contentY = list.originY + saved.scroll
                    list.positionViewAtIndex(list.currentIndex, ListView.Visible)
                    if (saved.focused)
                        list.forceActiveFocus(Qt.TabFocusReason)
                } else {
                    list.positionViewAtBeginning()
                }
            } else {
                list.currentIndex = keepRow
                list.contentY = list.originY + list.scrollBeforeReset
                if (list.currentWasVisible)
                    list.positionViewAtIndex(keepRow, ListView.Visible)
                else
                    list.returnToBounds()
            }
            if (list.count > 0 && list.focusedBeforeReset)
                list.forceActiveFocus(Qt.OtherFocusReason)
        }
    }
}
