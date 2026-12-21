// SPDX-License-Identifier: GPL-3.0-or-later
#include "bus-object.h"
#include "object_manager_adaptor.h"

#include <QDBusMetaType>

namespace iput::daemon {
using namespace Qt::StringLiterals;

QString errorName(const QString &code) {
    return QString::fromLatin1(dbus::ErrorPrefix) + code;
}

BusObject::BusObject(QDBusConnection bus, QString path, QString interface, QObject *parent)
    : QObject(parent), m_bus(std::move(bus)), m_path(std::move(path)),
      m_interface(std::move(interface)) {
    m_notify.setSingleShot(true);
    m_notify.setInterval(25);
    connect(&m_notify, &QTimer::timeout, this, &BusObject::flushProperties);
}

bool BusObject::exportObject() {
    m_published = m_values;
    m_exported = m_bus.registerObject(m_path, this, QDBusConnection::ExportAdaptors);
    return m_exported;
}

void BusObject::unexportObject() {
    m_notify.stop();
    if (m_exported)
        m_bus.unregisterObject(m_path);
    m_exported = false;
}

QDBusObjectPath BusObject::path() const {
    return QDBusObjectPath(m_path);
}
ManagedInterfaces BusObject::interfaces() const {
    return {{m_interface, m_values}};
}

void BusObject::publish(const QVariantMap &properties) {
    const auto changed = changedProperties(m_values, properties);
    for (auto it = changed.cbegin(); it != changed.cend(); ++it) {
        setProperty(it.key().toLatin1().constData(), it.value());
        m_values.insert(it.key(), it.value());
    }
    if (m_exported && !changed.isEmpty() && !m_notify.isActive())
        m_notify.start();
}

void BusObject::flushProperties() {
    m_notify.stop();
    const auto changed = changedProperties(m_published, m_values);
    if (!m_exported || changed.isEmpty())
        return;
    auto signal = QDBusMessage::createSignal(m_path, u"org.freedesktop.DBus.Properties"_s,
                                             u"PropertiesChanged"_s);
    signal << m_interface << changed << QStringList{};
    m_bus.send(signal);
    m_published = m_values;
}

void BusObject::sendError(const Result &result) {
    if (!result.ok() && calledFromDBus())
        sendErrorReply(errorName(result.code), result.message);
}

QDBusMessage BusObject::deferReply() {
    if (!calledFromDBus())
        return {};
    setDelayedReply(true);
    return message();
}

void BusObject::sendReply(const QDBusMessage &request, const Result &result,
                          const QVariantList &arguments) {
    if (request.type() != QDBusMessage::MethodCallMessage || !request.isReplyRequired())
        return;
    m_bus.send(result.ok() ? request.createReply(arguments)
                           : request.createErrorReply(errorName(result.code), result.message));
}

ManagedRoot::ManagedRoot(const QDBusConnection &bus)
    : BusObject(bus, rootPath(), QString::fromLatin1(dbus::RootInterface)) {
    qDBusRegisterMetaType<ManagedInterfaces>();
    qDBusRegisterMetaType<ManagedObjects>();
    qRegisterMetaType<ManagedInterfaces>("iput::daemon::ManagedInterfaces");
    qRegisterMetaType<ManagedObjects>("iput::daemon::ManagedObjects");
    new ObjectManagerAdaptor(this);
}

ManagedObjects ManagedRoot::GetManagedObjects() const {
    ManagedObjects result;
    for (auto it = m_objects.cbegin(); it != m_objects.cend(); ++it)
        result.insert(it.key(), it.value()->interfaces());
    return result;
}

void ManagedRoot::addManaged(BusObject *object) {
    m_objects.insert(object->path(), object);
    emit InterfacesAdded(object->path(), object->interfaces());
}

void ManagedRoot::removeManaged(BusObject *object) {
    if (m_objects.remove(object->path()))
        emit InterfacesRemoved(object->path(), object->interfaces().keys());
}

void ManagedRoot::retireManaged(BusObject *object, int milliseconds,
                                std::function<void()> beforeRemoval) {
    auto it = m_retirements.find(object);
    if (it == m_retirements.end()) {
        auto *timer = new QTimer(object);
        timer->setSingleShot(true);
        timer->setTimerType(Qt::PreciseTimer);
        it = m_retirements.insert(object, {timer, {}});
        connect(timer, &QTimer::timeout, this, [this, object] {
            const auto retirement = m_retirements.take(object);
            if (!retirement.timer)
                return;
            if (retirement.beforeRemoval)
                retirement.beforeRemoval();
            object->unexportObject();
            removeManaged(object);
            object->deleteLater();
        });
        connect(object, &QObject::destroyed, this,
                [this, object] { m_retirements.remove(object); });
    }
    it->beforeRemoval = std::move(beforeRemoval);
    it->timer->start(milliseconds);
}

} // namespace iput::daemon
