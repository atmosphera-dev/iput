// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QObject>
#include <QVariant>
#include <QtQmlIntegration/qqmlintegration.h>

class AccentBridge final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(AccentColors)
    QML_SINGLETON

public:
    using QObject::QObject;
    Q_INVOKABLE QColor resolve(const QVariant &accent) const;
    Q_INVOKABLE double luminance(const QVariant &color) const;
    Q_INVOKABLE double contrast(const QVariant &first, const QVariant &second) const;
    Q_INVOKABLE QColor ink(const QVariant &accent) const;
    Q_INVOKABLE QColor line(const QVariant &accent) const;
    Q_INVOKABLE QColor ring(const QVariant &accent) const;
    Q_INVOKABLE QColor tint(const QVariant &accent, double opacity) const;
    Q_INVOKABLE QColor mark(const QVariant &accent, QColor surface) const;
    // The face includes any translucent tint composited over the underlying surface.
    Q_INVOKABLE QColor checkedGlyphColor(const QVariant &accent, QColor face) const;
    Q_INVOKABLE QColor sharedMark(const QVariant &accent, QColor firstSurface,
                                  QColor secondSurface) const;
    Q_INVOKABLE QColor sidebarAccent(const QVariant &accent, QColor deviceSelected) const;
    Q_INVOKABLE QColor storageVideo(const QVariant &accent, QColor music, QColor track,
                                    QColor fallback) const;
    Q_INVOKABLE QColor swatchEdge(const QVariant &sample, double tintAmount) const;
};
