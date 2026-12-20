// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QColor>
#include <QObject>
#include <QUrl>
#include <QtQmlIntegration/qqmlintegration.h>

class DeviceArtwork final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    using QObject::QObject;

    Q_INVOKABLE QUrl frame(const QString &artwork, const QColor &body, const QColor &wheel,
                           const QColor &connector) const;
    Q_INVOKABLE QUrl battery(int percent, const QColor &ink) const;
    Q_INVOKABLE QUrl syncArrows(const QColor &ink) const;
    Q_INVOKABLE QUrl miniature(const QColor &body, const QColor &wheel, const QColor &screen) const;
};
