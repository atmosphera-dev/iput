// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusVirtualObject>
#include <QUrl>

namespace iput::test {

class FileManagerProbe : public QDBusVirtualObject {
public:
    FileManagerProbe()
        : bus(QDBusConnection::connectToBus(QDBusConnection::SessionBus,
                                            QStringLiteral("file-manager-probe"))) {}
    ~FileManagerProbe() override {
        bus.unregisterService(QStringLiteral("org.freedesktop.FileManager1"));
        bus.unregisterObject(QStringLiteral("/org/freedesktop/FileManager1"));
        QDBusConnection::disconnectFromBus(QStringLiteral("file-manager-probe"));
    }
    bool start() {
        return bus.registerVirtualObject(QStringLiteral("/org/freedesktop/FileManager1"), this) &&
               bus.registerService(QStringLiteral("org.freedesktop.FileManager1"));
    }
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override {
        const auto uris = qdbus_cast<QStringList>(message.arguments().value(0));
        if (!uris.isEmpty())
            opened = QUrl(uris.first());
        return connection.send(message.createReply());
    }
    QUrl opened;

private:
    QDBusConnection bus;
};

} // namespace iput::test
