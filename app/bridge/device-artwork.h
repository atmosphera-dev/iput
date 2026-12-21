// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QColor>
#include <QHash>
#include <QObject>
#include <QUrl>
#include <QtQmlIntegration/qqmlintegration.h>

namespace DeviceArtworkSvg {
using Attributes = QHash<QString, QHash<QString, QString>>;
QByteArray draw(const QByteArray &svg, const Attributes &overrides, const QString &skip = {},
                const QString &layer = {}, const QString &viewBox = {});
} // namespace DeviceArtworkSvg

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
    Q_INVOKABLE QUrl backupArrow(const QColor &ink) const;
    Q_INVOKABLE QUrl miniature(const QColor &body, const QColor &wheel, const QColor &screen) const;
};
