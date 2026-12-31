// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Templates as T
import QtQuick.Layouts
import IPut.App

T.Button {
    id: control
    property bool large: false
    property bool quiet: false
    property bool dimAccentWhenDisabled: false
    // Its work is running: the glyph is a spinner. The button stays enabled, so it keeps the focus;
    // whoever runs the work ignores another click.
    property bool busy: false
    property bool keyboardCurrent: false
    property url glyph
    // A picture card: as wide as it is tall, its side insets following topPadding.
    property bool square: false
    property color surface: quiet ? Theme.clear : Theme.field
    property color foreground: Theme.ink
    property color edge: quiet ? Theme.quietLine : Theme.buttonLine
    display: T.AbstractButton.IconOnly
    property string tooltip: display === T.AbstractButton.IconOnly ? text : ""
    property bool tooltipRight: false
    readonly property bool usesNormalFaceColors: enabled || busy || dimAccentWhenDisabled
    readonly property real faceOpacity: !enabled && !busy && dimAccentWhenDisabled ? Theme.disabledAccentOpacity : 1
    readonly property color displayInk: usesNormalFaceColors ? foreground : Theme.disabledInk
    readonly property color glyphFace: Qt.tint(Qt.tint(Theme.page, (background as Rectangle).color),
        enabled && (down || hovered) ? AccentColors.tint(Theme.ink, Theme.accentTintOpacity) : Theme.clear)
    readonly property color glyphInk: checkable && checked
        ? (enabled ? AccentColors.checkedGlyphColor(palette.highlight, glyphFace) : Theme.disabledInk) : displayInk
    // Icon-only content wider than one glyph (a swatch and a glyph, a miniature and a
    // name) is padded evenly on both sides; the button sizes itself around it.
    readonly property bool composite: display === T.AbstractButton.IconOnly && !square
        && implicitContentWidth > icon.width

    implicitWidth: display === T.AbstractButton.IconOnly && !composite ? implicitHeight
        : implicitContentWidth + leftPadding + rightPadding
    implicitHeight: Math.max(large ? Theme.largeButton : Theme.buttonHeight,
                             implicitContentHeight + topPadding + bottomPadding)
    leftPadding: composite ? Theme.buttonContentPadding
        : display === T.AbstractButton.IconOnly ? topPadding
        : large ? Theme.headerPadding : Theme.buttonPadding
    rightPadding: leftPadding
    topPadding: Theme.tinyGap
    bottomPadding: topPadding
    hoverEnabled: true
    font.family: Theme.fontFamily
    font.pixelSize: large ? Theme.headerButtonSize : Theme.labelSize
    icon.width: Theme.icon
    icon.height: Theme.icon
    Accessible.name: control.text

    background: Rectangle {
        opacity: control.faceOpacity
        color: control.usesNormalFaceColors ? control.surface : Theme.disabledSurface
        radius: Theme.buttonRadius
        border.width: control.visualFocus || control.keyboardCurrent || control.checked ? Theme.outlineWidth : Theme.ruleWidth
        border.color: !control.enabled ? (control.dimAccentWhenDisabled ? control.edge : Theme.disabledLine)
            : control.visualFocus || control.keyboardCurrent
                ? AccentColors.mark(control.palette.highlight, control.surface.a ? control.surface : Theme.page)
                : control.checked ? Theme.ink : control.edge
        Rectangle {
            anchors.fill: parent
            radius: Theme.buttonRadius
            color: Theme.ink
            opacity: Theme.accentTintOpacity
            visible: control.enabled && (control.down || control.hovered)
        }
    }

    contentItem: Item {
        opacity: control.faceOpacity
        anchors.alignWhenCentered: control.display !== T.AbstractButton.IconOnly
        implicitWidth: content.implicitWidth
        implicitHeight: content.implicitHeight
        RowLayout {
            id: content
            anchors.centerIn: parent
            anchors.alignWhenCentered: control.display !== T.AbstractButton.IconOnly
            width: Math.min(Math.ceil(implicitWidth), parent.width)
            spacing: Theme.gap
            SvgImage {
                id: glyphImage
                objectName: "actionGlyph"
                source: control.busy ? Theme.assets + "i-loader.svg" : control.glyph
                color: control.glyphInk
                Layout.preferredWidth: control.icon.width
                Layout.preferredHeight: control.icon.height
                visible: control.glyph.toString() !== "" && control.display !== T.AbstractButton.TextOnly
                RotationAnimator {
                    target: glyphImage
                    running: control.busy && glyphImage.visible && !Theme.reducedMotion
                    loops: Animation.Infinite
                    from: 0
                    to: 360
                    duration: Theme.spinnerDuration
                    onStopped: glyphImage.rotation = 0
                }
            }
            Text {
                Layout.fillWidth: true
                text: control.text
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: control.displayInk
                font: control.font
                visible: control.display !== T.AbstractButton.IconOnly
            }
        }
    }

    HoverHandler { id: tooltipHover }
    AppToolTip {
        visible: control.visible && (tooltipHover.hovered || control.visualFocus) && text !== ""
        text: control.tooltip
        rightOfTarget: control.tooltipRight
    }

    Keys.onReturnPressed: control.click()
    Keys.onEnterPressed: control.click()
}
