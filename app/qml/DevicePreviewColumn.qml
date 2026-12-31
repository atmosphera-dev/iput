// SPDX-License-Identifier: GPL-3.0-or-later
pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import IPut.App

ColumnLayout {
    id: preview
    required property color bodyColor
    required property color wheelColor
    required property color accentColor
    required property color accentInk
    property string ipodTimeZone: ""
    property string ipodLanguage: ""
    Layout.alignment: Qt.AlignTop
    Layout.preferredWidth: Theme.settingsPreviewWidth
    spacing: Theme.zero
    DeviceMiniature {
        id: artwork
        objectName: "settingsPreviewArtwork"
        Layout.alignment: Qt.AlignHCenter
        implicitHeight: Theme.previewHeight
        bodyColor: preview.bodyColor
        wheelColor: preview.wheelColor
        screenColor: Theme.podScreen
        screenContent: LcdMenu { accent: preview.accentColor; accentInk: preview.accentInk }
    }
    Text {
        Layout.alignment: Qt.AlignHCenter
        Layout.topMargin: Theme.rowPadding
        text: "Live preview"
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.labelSize
    }
    ColumnLayout {
        objectName: "ipodFacts"
        Layout.alignment: Qt.AlignHCenter
        Layout.preferredWidth: artwork.width
        Layout.maximumWidth: artwork.width
        Layout.topMargin: Theme.wizardSectionGap
        visible: preview.ipodTimeZone !== "" || preview.ipodLanguage !== ""
        spacing: Theme.gap
        Text {
            objectName: "ipodFactsHeading"
            text: "On this iPod"
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smallSize
            font.bold: true
        }
        Fact {
            objectName: "ipodTimeZoneFact"
            value: preview.ipodTimeZone
            label: "Time zone"
            glyph: Theme.assets + "i-world.svg"
        }
        Fact {
            objectName: "ipodLanguageFact"
            value: preview.ipodLanguage
            label: "Language"
            glyph: Theme.assets + "i-language.svg"
        }
    }
    component Fact: RowLayout {
        id: fact
        required property string value
        required property string label
        required property url glyph
        Layout.fillWidth: true
        visible: value !== ""
        spacing: Theme.gap
        Accessible.role: Accessible.StaticText
        Accessible.name: label + ": " + value
        SvgImage {
            Layout.preferredWidth: Theme.markerIcon
            Layout.preferredHeight: Theme.markerIcon
            Layout.alignment: Qt.AlignVCenter
            color: Theme.muted
            source: fact.glyph
        }
        Text {
            objectName: "ipodFactValue"
            Layout.fillWidth: true
            text: fact.value
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smallSize
        }
    }
}
