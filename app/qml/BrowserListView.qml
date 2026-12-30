// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Templates as T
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
    property var focusedControl: null
    onCurrentIndexChanged: list.browserModel?.setCurrentRow(list.currentIndex)

    // The control in a row that has the focus: its row, and the way to it from the row's delegate
    // as child positions. All delegates are built the same, so it leads to the same control in a
    // new one, whatever the row shows.
    function controlWithFocus(): var {
        const control = list.Window.activeFocusItem
        const steps = []
        let item = control
        while (item && item.parent !== list.contentItem) {
            if (item.parent)
                steps.unshift(Array.from(item.parent.children).indexOf(item))
            item = item.parent
        }
        const index = item && steps.length > 0 ? list.indexAt(item.x, item.y) : -1
        return index < 0 ? null : {
            index: index, steps: steps,
            reason: (control as T.Control)?.focusReason ?? Qt.OtherFocusReason
        }
    }

    // Focuses that control in the new rows. Without the control, its row becomes the current one, so
    // that Enter acts on it. Without the row, the list keeps the focus.
    function focusControl(saved: var) {
        const index = saved ? list.browserModel.rowAfterReload(saved.index) : -1
        if (index < 0)
            return
        list.forceLayout()
        const control = saved.steps.reduce((item, step) => item?.children[step] ?? null, list.itemAtIndex(index))
        // A row shows its actions only once it has the focus, so whether this one is there comes after.
        control?.forceActiveFocus(saved.reason)
        if (control && !(control.visible && control.enabled)) {
            list.currentIndex = index
            list.itemAtIndex(index).forceActiveFocus(Qt.OtherFocusReason)
        }
    }

    Connections {
        target: list.browserModel
        function onSortChanged() {
            list.savedLocations = ({})
            list.displayedLocation = ""
        }
        function onModelAboutToBeReset() {
            list.focusedBeforeReset = list.activeFocus
            list.focusedControl = list.activeFocus ? list.controlWithFocus() : null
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
            if (list.count > 0 && list.focusedBeforeReset) {
                list.forceActiveFocus(Qt.OtherFocusReason)
                if (!contextChanged)
                    list.focusControl(list.focusedControl)
            }
        }
    }
}
