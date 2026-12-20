// SPDX-License-Identifier: GPL-3.0-or-later
#include "daemon-launch.h"

#include "iput-dbus-contract.h"

#include <QCoreApplication>
#include <QDBusConnectionInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusReply>
#include <QDBusServiceWatcher>
#include <QDeadlineTimer>
#include <QEventLoop>
#include <QProcess>
#include <QTimer>
#include <QtTest/qtestcase.h>

using namespace Qt::StringLiterals;

namespace iput::test {
namespace {
constexpr int timeoutMs = 30000;
const auto service = QString::fromLatin1(dbus::Service);
const auto root = QString::fromLatin1(dbus::Root);
const auto rootInterface = QString::fromLatin1(dbus::RootInterface);
const auto noOwner = u"org.freedesktop.DBus.Error.NameHasNoOwner"_s;

QString errorText(const QDBusError &error) {
    return error.name() + u": "_s + error.message();
}

void fail(const QString &reason) {
    QTest::qFail(qPrintable(reason), __FILE__, __LINE__);
}

QDBusMessage methodCall(const QString &owner, const QString &path, const QString &interface,
                        const QString &method, const QVariantList &args) {
    auto message = QDBusMessage::createMethodCall(owner, path, interface, method);
    message.setAutoStartService(false);
    message.setArguments(args);
    return message;
}

void waitForEvent(QEventLoop &loop, QDeadlineTimer deadline) {
    if (deadline.hasExpired())
        return;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(static_cast<int>(deadline.remainingTime()));
    loop.exec();
}

class BrowseWakeup : public QObject {
    Q_OBJECT

public:
    bool changed = false;
    QEventLoop loop;

public slots:
    void invalidate() {
        changed = true;
        loop.quit();
    }
};

QDBusMessage awaitBrowse(QDBusConnection bus, const QString &owner, const QString &path,
                         const QString &interface, const QString &method, const QString &signal,
                         const QString &view, QDeadlineTimer deadline,
                         QProcess *process = nullptr) {
    BrowseWakeup wakeup;
    if (!bus.connect(owner, path, interface, signal, &wakeup, SLOT(invalidate()))) {
        fail(u"Could not subscribe to %1 %2: %3"_s.arg(owner, signal, errorText(bus.lastError())));
        return {};
    }
    if (process)
        QObject::connect(process, &QProcess::finished, &wakeup.loop, &QEventLoop::quit);

    const auto query = methodCall(owner, path, interface, method, {view, QVariantMap{}});
    QString lastError;
    while (!deadline.hasExpired() && (!process || process->state() == QProcess::Running)) {
        wakeup.changed = false;
        QDBusPendingCallWatcher pending(
            bus.asyncCall(query, static_cast<int>(deadline.remainingTime())));
        QObject::connect(&pending, &QDBusPendingCallWatcher::finished, &wakeup.loop,
                         &QEventLoop::quit);
        while (!pending.isFinished() && !deadline.hasExpired() &&
               (!process || process->state() == QProcess::Running))
            waitForEvent(wakeup.loop, deadline);
        if (!pending.isFinished())
            break;
        const auto reply = pending.reply();
        if (reply.type() == QDBusMessage::ReplyMessage)
            return reply;
        lastError = errorText(pending.error());
        if (reply.errorName() != rootInterface + u".Error.NotReady"_s)
            break;

        // Invalidation only wakes the waiter. Even this owner's signal is not readiness.
        while (!wakeup.changed && !deadline.hasExpired() &&
               (!process || process->state() == QProcess::Running))
            waitForEvent(wakeup.loop, deadline);
    }
    fail(u"%1 on %2 %3 did not become ready: %4"_s.arg(
        method, owner, path,
        lastError.isEmpty() ? u"no reply (timeout or daemon exited)"_s : lastError));
    return {};
}

QDBusMessage awaitLibrary(const QDBusConnection &bus, const QString &owner, const QString &view,
                          QDeadlineTimer deadline, QProcess *process = nullptr) {
    return awaitBrowse(bus, owner, root, rootInterface, u"BrowseLibrary"_s, u"LibraryChanged"_s,
                       view, deadline, process);
}
} // namespace

LaunchedDaemon::LaunchedDaemon()
    : m_bus(QDBusConnection::sessionBus()), m_process(std::make_unique<QProcess>()) {}

LaunchedDaemon::LaunchedDaemon(LaunchedDaemon &&) noexcept = default;

LaunchedDaemon::~LaunchedDaemon() {
    stop();
}

QDBusMessage LaunchedDaemon::call(const QString &path, const QString &interface,
                                  const QString &method, const QVariantList &args) const {
    if (m_owner.isEmpty()) {
        fail(u"%1.%2: no ready daemon"_s.arg(interface, method));
        return {};
    }
    const auto reply =
        m_bus.call(methodCall(m_owner, path, interface, method, args), QDBus::Block, timeoutMs);
    if (reply.type() != QDBusMessage::ReplyMessage)
        fail(u"%1 %2 %3.%4: %5"_s.arg(m_owner, path, interface, method,
                                      errorText(QDBusError(reply))));
    return reply;
}

QVariant LaunchedDaemon::property(const QString &path, const QString &interface,
                                  const QString &name) const {
    const auto reply =
        call(path, u"org.freedesktop.DBus.Properties"_s, u"Get"_s, {interface, name});
    if (reply.type() != QDBusMessage::ReplyMessage)
        return {};
    const QDBusReply<QDBusVariant> value(reply);
    if (!value.isValid())
        fail(u"%1.%2: %3"_s.arg(interface, name, errorText(value.error())));
    return value.value().variant();
}

void LaunchedDaemon::stop() {
    if (!m_process)
        return;
    QEventLoop loop;
    QDBusServiceWatcher watcher(service, m_bus, QDBusServiceWatcher::WatchForOwnerChange);
    QObject::connect(&watcher, &QDBusServiceWatcher::serviceOwnerChanged, &loop, &QEventLoop::quit);
    QObject::connect(m_process.get(), &QProcess::finished, &loop, &QEventLoop::quit);
    const QDeadlineTimer deadline(timeoutMs);
    m_process->terminate();
    while (m_process->state() != QProcess::NotRunning && !deadline.hasExpired())
        waitForEvent(loop, deadline);
    if (m_process->state() != QProcess::NotRunning) {
        fail(u"Timed out stopping daemon %1"_s.arg(m_owner));
        m_process->kill();
        m_process->waitForFinished(timeoutMs);
    }
    if (!m_owner.isEmpty()) {
        for (;;) {
            const auto owner = m_bus.interface()->serviceOwner(service);
            if (!owner.isValid() && owner.error().name() == noOwner)
                break;
            if (!owner.isValid() || deadline.hasExpired()) {
                fail(u"%1 was not released: %2"_s.arg(
                    service, owner.isValid() ? owner.value() : errorText(owner.error())));
                break;
            }
            waitForEvent(loop, deadline);
        }
    }
    m_owner.clear();
    m_process.reset();
    QCoreApplication::processEvents();
}

LaunchedDaemon launchDaemon(const QStringList &args, const QProcessEnvironment &env) {
    LaunchedDaemon daemon;
    if (args.isEmpty() || !daemon.m_bus.isConnected()) {
        fail(u"launchDaemon requires an executable and a session bus"_s);
        return daemon;
    }
    auto &process = *daemon.m_process;
    QEventLoop loop;
    QDBusServiceWatcher watcher(service, daemon.m_bus, QDBusServiceWatcher::WatchForOwnerChange);
    QObject::connect(&watcher, &QDBusServiceWatcher::serviceOwnerChanged, &loop, &QEventLoop::quit);
    QObject::connect(&process, &QProcess::started, &loop, &QEventLoop::quit);
    QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
    QObject::connect(&process, &QProcess::errorOccurred, &loop, &QEventLoop::quit);
    const QDeadlineTimer deadline(timeoutMs);
    process.setProcessEnvironment(env);
    process.start(args.first(), args.mid(1));
    auto *bus = daemon.m_bus.interface();
    QString detail;
    while (process.state() != QProcess::NotRunning && !deadline.hasExpired()) {
        if (process.state() == QProcess::Running) {
            const auto owner = bus->serviceOwner(service);
            if (owner.isValid()) {
                const auto pid = bus->servicePid(owner.value());
                if (pid.isValid() && pid.value() == process.processId()) {
                    daemon.m_owner = owner.value();
                    if (awaitLibrary(daemon.m_bus, daemon.m_owner, u"folders"_s, deadline, &process)
                            .type() != QDBusMessage::ReplyMessage)
                        daemon.stop();
                    return daemon;
                }
                detail = pid.isValid() ? u"%1 belongs to PID %2, not %3"_s.arg(owner.value())
                                             .arg(pid.value())
                                             .arg(process.processId())
                                       : errorText(pid.error());
            } else if (owner.error().name() != noOwner) {
                detail = errorText(owner.error());
                break;
            }
        }
        waitForEvent(loop, deadline);
    }
    fail(u"%1 did not acquire %2: %3\n%4"_s.arg(
        args.first(), service, detail.isEmpty() ? process.errorString() : detail,
        QString::fromLocal8Bit(process.readAllStandardError())));
    return daemon;
}

QDBusMessage waitForLibrary(const QDBusConnection &client, const QString &owner,
                            const QString &view) {
    return awaitLibrary(client, owner, view, QDeadlineTimer(timeoutMs));
}

QDBusMessage waitForStaging(const QDBusConnection &client, const QString &owner,
                            const QString &path) {
    return awaitBrowse(client, owner, path, QString::fromLatin1(dbus::DeviceInterface),
                       u"BrowseStaging"_s, u"StagingChanged"_s, u"songs"_s,
                       QDeadlineTimer(timeoutMs));
}

} // namespace iput::test

#include "daemon-launch.moc"
