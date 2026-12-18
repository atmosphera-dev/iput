// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

RowLayout {
    id: cards
    required property string value
    signal picked(string value)
    spacing: Theme.rowGap
    uniformCellSizes: true

    Repeater {
        model: Theme.videoFramingChoices
        delegate: ActionButton {
            id: frame
            required property var modelData
            Layout.fillWidth: true
            Layout.minimumWidth: implicitWidth
            text: modelData.name
            checked: cards.value === modelData.key
            topPadding: Theme.frameCardInset
            bottomPadding: Theme.tinyGap
            contentItem: ColumnLayout {
                spacing: Theme.gap
                Rectangle {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: Theme.frameWidth
                    Layout.preferredHeight: Theme.frameHeight
                    color: Theme.letterbox
                    radius: Theme.artRadius
                    Image {
                        anchors.fill: parent
                        source: Theme.assets + "scene.svg"
                        fillMode: frame.modelData.key === "fill" ? Image.PreserveAspectCrop : Image.PreserveAspectFit
                        clip: true
                    }
                }
                ChoiceRadio {
                    Layout.alignment: Qt.AlignHCenter
                    text: frame.text
                    checked: frame.checked
                    enabled: false
                    displayOnly: true
                    focusPolicy: Qt.NoFocus
                    Accessible.ignored: true
                }
            }
            onClicked: cards.picked(modelData.key)
        }
    }
}
