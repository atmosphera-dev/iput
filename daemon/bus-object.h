// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <functional>

#include "logic.h"
#include "iput-dbus-contract.h"

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QHash>
#include <QTimer>

namespace iput::daemon {

using ManagedInterfaces = QMap<QString, QVariantMap>;
using ManagedObjects = QMap<QDBusObjectPath, ManagedInterfaces>;

inline QString rootPath() {
    return QString::fromLatin1(dbus::Root);
}
inline QDBusObjectPath noObject() {
    return QDBusObjectPath(QStringLiteral("/"));
}
QString errorName(const QString &code);

class BusObject : public QObject, protected QDBusContext {
    Q_OBJECT
public:
    BusObject(QDBusConnection bus, QString path, QString interface, QObject *parent = nullptr);
    bool exportObject();
    void unexportObject();
    QDBusObjectPath path() const;
    ManagedInterfaces interfaces() const;

protected:
    void publish(const QVariantMap &properties);
    void flushProperties();
    void sendError(const Result &result);
    QDBusMessage deferReply();
    void sendReply(const QDBusMessage &request, const Result &result,
                   const QVariantList &arguments = {});
    QDBusConnection m_bus;

private:
    QString m_path, m_interface;
    QVariantMap m_values, m_published;
    QTimer m_notify;
    bool m_exported = false;
};

class ManagedRoot : public BusObject {
    Q_OBJECT
public:
    explicit ManagedRoot(const QDBusConnection &bus);
    ManagedObjects GetManagedObjects() const;
    void addManaged(BusObject *object);
    void removeManaged(BusObject *object);
    void retireManaged(BusObject *object, int milliseconds,
                       std::function<void()> beforeRemoval = {});

signals:
    void InterfacesAdded(const QDBusObjectPath &objectPath,
                         const iput::daemon::ManagedInterfaces &interfaces);
    void InterfacesRemoved(const QDBusObjectPath &objectPath, const QStringList &interfaces);

private:
    struct Retirement {
        QTimer *timer = nullptr;
        std::function<void()> beforeRemoval;
    };
    QMap<QDBusObjectPath, BusObject *> m_objects;
    QHash<BusObject *, Retirement> m_retirements;
};

} // namespace iput::daemon
