// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls.impl as Impl

// Every SVG is rasterized at the size it is painted (Qt applies the device pixel
// ratio), so artwork and glyphs stay sharp instead of being scaled from their
// intrinsic size. Set color to tint a glyph; the default keeps the artwork's colors.
Impl.IconImage {
    sourceSize: Qt.size(Math.ceil(width), Math.ceil(height))
    smooth: true
}
