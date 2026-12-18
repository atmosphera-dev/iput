// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QUrl>
#include <QtQmlIntegration>

class LocalFile : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    Q_INVOKABLE QUrl fromPath(const QString &path) const { return QUrl::fromLocalFile(path); }
    Q_INVOKABLE QString path(const QUrl &url) const { return url.toLocalFile(); }
    Q_INVOKABLE QString name(const QUrl &url) const { return url.fileName(); }
};
