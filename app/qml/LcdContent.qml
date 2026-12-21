// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl
import QtQuick.Layouts
import IPut.App

Item {
    id: lcd
    required property string glyph
    required property string caption
    required property int charge
    property bool reducedMotion: Theme.reducedMotion
    readonly property real unit: height / 1020
    readonly property real stateIconSize: 720 * unit
    readonly property bool battery: glyph === "battery"
    readonly property bool syncing: glyph === "sync"
    readonly property bool backingUp: glyph === "backup"
    // A Tabler glyph rather than one drawn from the device artwork. Bindings pass glyph
    // directly, so the icon never briefly asks for an artwork glyph as a file.
    function isTablerGlyph(name: string): bool {
        return name !== "" && name !== "battery" && name !== "sync" && name !== "backup"
    }
    visible: glyph !== ""
    Accessible.ignored: true

    ColumnLayout {
        anchors.centerIn: parent
        spacing: 35 * lcd.unit

        Item {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: lcd.battery ? 606 * lcd.unit : lcd.syncing ? 526 * lcd.unit
                : lcd.backingUp ? 508 * lcd.unit : lcd.stateIconSize
            Layout.preferredHeight: lcd.battery ? 286 * lcd.unit : lcd.syncing ? 526 * lcd.unit
                : lcd.backingUp ? 616 * lcd.unit : lcd.stateIconSize
            Image {
                anchors.fill: parent
                fillMode: Image.PreserveAspectFit
                visible: lcd.battery
                source: lcd.battery ? DeviceArtwork.battery(lcd.charge, Theme.lcdInk) : ""
            }
            Image {
                id: syncGlyph
                anchors.fill: parent
                fillMode: Image.PreserveAspectFit
                visible: lcd.syncing
                source: lcd.syncing ? DeviceArtwork.syncArrows(Theme.lcdInk) : ""
                RotationAnimator {
                    target: syncGlyph
                    running: lcd.visible && lcd.syncing && !lcd.reducedMotion
                    loops: Animation.Infinite
                    from: 0
                    to: 360
                    duration: Theme.lcdRotationDuration
                    onStopped: syncGlyph.rotation = 0
                }
            }
            Image {
                objectName: "lcdBackupArrow"
                anchors.fill: parent
                fillMode: Image.PreserveAspectFit
                visible: lcd.backingUp
                source: lcd.backingUp ? DeviceArtwork.backupArrow(Theme.lcdInk) : ""
            }
            Impl.IconImage {
                anchors.fill: parent
                source: lcd.isTablerGlyph(lcd.glyph) ? Theme.assets + "i-" + lcd.glyph + ".svg" : ""
                sourceSize: Qt.size(width, height)
                visible: lcd.isTablerGlyph(lcd.glyph)
                color: Theme.lcdInk
            }
        }
        Text {
            Layout.alignment: Qt.AlignHCenter
            visible: text !== ""
            text: lcd.caption
            textFormat: Text.PlainText
            color: Theme.lcdInk
            font.family: Theme.fontFamily
            font.pixelSize: (lcd.battery ? 260 : 220) * lcd.unit
            font.bold: true
        }
    }
}
