// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device-handle.h"

// Transport adapter for the existing browser during the staged migration.
class BrowseRelay : public QObject {
    Q_OBJECT
    QML_ELEMENT
public:
    using QObject::QObject;
    Q_INVOKABLE int request(bool library, DeviceHandle *device, const QString &view,
                            const QString &parent);
signals:
    void completed(int requestId, const QVariantList &rows, const QString &summary,
                   const QString &error);

private:
    QHash<quint64, int> m_calls;
    int m_next = 0;
};
