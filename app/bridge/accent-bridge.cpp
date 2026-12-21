// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"
#include "accent-colors.h"

namespace Colors = IPut::Colors;

QColor AccentBridge::resolve(const QVariant &accent) const {
    // Accept QML strings as well as QColor values, without relying on QML to
    // convert an empty or invalid string to QColor before invoking the bridge.
    const auto color = accent.metaType() == QMetaType::fromType<QColor>()
                           ? accent.value<QColor>()
                           : QColor::fromString(accent.toString());
    return color.isValid() ? color : QColor::fromRgba(Colors::defaultAccent());
}

double AccentBridge::luminance(const QVariant &color) const {
    return Colors::relativeLuminance(resolve(color).rgba());
}

double AccentBridge::contrast(const QVariant &first, const QVariant &second) const {
    return Colors::contrast(resolve(first).rgba(), resolve(second).rgba());
}

QColor AccentBridge::ink(const QVariant &accent) const {
    return QColor::fromRgba(Colors::ink(resolve(accent).rgba()));
}

QColor AccentBridge::line(const QVariant &accent) const {
    return QColor::fromRgba(Colors::line(resolve(accent).rgba()));
}

QColor AccentBridge::ring(const QVariant &accent) const {
    return QColor::fromRgba(Colors::ring(resolve(accent).rgba()));
}

QColor AccentBridge::tint(const QVariant &accent, double opacity) const {
    return QColor::fromRgba(Colors::tint(resolve(accent).rgba(), opacity));
}

QColor AccentBridge::mark(const QVariant &accent, QColor surface) const {
    return QColor::fromRgba(Colors::mark(resolve(accent).rgba(), surface.rgba()));
}

QColor AccentBridge::checkedGlyphColor(const QVariant &accent, QColor face) const {
    return mark(accent, face);
}

QColor AccentBridge::sharedMark(const QVariant &accent, QColor firstSurface,
                                QColor secondSurface) const {
    return QColor::fromRgba(
        Colors::sharedMark(resolve(accent).rgba(), firstSurface.rgba(), secondSurface.rgba()));
}

QColor AccentBridge::sidebarAccent(const QVariant &accent, QColor deviceSelected) const {
    return QColor::fromRgba(Colors::sidebarAccent(resolve(accent).rgba(), deviceSelected.rgba()));
}

QColor AccentBridge::storageVideo(const QVariant &accent, QColor music, QColor track,
                                  QColor fallback) const {
    return QColor::fromRgba(
        Colors::storageVideo(resolve(accent).rgba(), music.rgba(), track.rgba(), fallback.rgba()));
}

QColor AccentBridge::swatchEdge(const QVariant &sample, double tintAmount) const {
    return QColor::fromRgba(Colors::swatchEdge(resolve(sample).rgba(), tintAmount));
}
