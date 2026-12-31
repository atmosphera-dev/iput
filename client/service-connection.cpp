// SPDX-License-Identifier: GPL-3.0-or-later
#include "service-connection.h"
#include "iput-dbus-contract.h"

#include "device_proxy.h"
#include "job_proxy.h"
#include "root_proxy.h"

#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <algorithm>
#include <memory>
#include <type_traits>
#include <utility>

namespace IPut::Client {
namespace {
using iput::dbus::Devices;
using iput::dbus::Jobs;
using iput::dbus::Root;
using iput::dbus::Service;
constexpr auto Properties = "org.freedesktop.DBus.Properties";
constexpr auto ObjectManager = "org.freedesktop.DBus.ObjectManager";
constexpr auto Bus = "org.freedesktop.DBus";
constexpr auto BusPath = "/org/freedesktop/DBus";
constexpr auto NoOwner = "org.freedesktop.DBus.Error.NameHasNoOwner";
constexpr auto Disconnected = "org.freedesktop.DBus.Error.Disconnected";
constexpr auto TimeoutMs = 10000;

bool isJobPath(const QString &path) {
    return path.startsWith(Jobs) && path.size() > QLatin1StringView(Jobs).size();
}
} // namespace

ServiceConnection::ServiceConnection(QDBusConnection bus, QObject *parent,
                                     int retiredJobRetentionMs)
    : QObject(parent), m_bus(std::move(bus)), m_retiredJobRetentionMs(retiredJobRetentionMs) {
    qDBusRegisterMetaType<DictionaryList>();
}

void ServiceConnection::watch(const QDBusPendingCall &call, Completion complete) {
    auto *watcher = new QDBusPendingCallWatcher(call, this);
    const auto handled = std::make_shared<bool>(false);
    const auto done = [watcher, complete = std::move(complete), handled] {
        if (std::exchange(*handled, true))
            return;
        const auto reply = watcher->reply();
        watcher->deleteLater();
        complete(reply);
    };
    connect(watcher, &QDBusPendingCallWatcher::finished, this, done);
    if (watcher->isFinished())
        QTimer::singleShot(0, watcher, done);
}

void ServiceConnection::start() {
    if (m_started)
        return;
    // A wildcard sender avoids resolving a well-known name synchronously in Qt.
    // All application signals are checked against the current unique owner.
    const bool subscribed =
        m_bus.isConnected() &&
        m_bus.connect(Bus, BusPath, Bus, "NameOwnerChanged", {QString(Service)}, {}, this,
                      SLOT(ownerChanged(QString, QString, QString))) &&
        m_bus.connect({}, {}, Properties, "PropertiesChanged", this,
                      SLOT(propertiesChanged(QString, QVariantMap, QStringList, QDBusMessage))) &&
        m_bus.connect({}, Root, ObjectManager, "InterfacesRemoved", this,
                      SLOT(onInterfacesRemoved(QDBusObjectPath, QStringList, QDBusMessage))) &&
        m_bus.connect({}, Root, IPutROOTProxy::staticInterfaceName(), "SettingsChanged", this,
                      SLOT(settingsChanged(QString, QDBusMessage))) &&
        m_bus.connect({}, Root, IPutROOTProxy::staticInterfaceName(), "DeviceAdded", this,
                      SLOT(inventoryChanged(QDBusObjectPath, QDBusMessage))) &&
        m_bus.connect({}, Root, IPutROOTProxy::staticInterfaceName(), "DeviceRemoved", this,
                      SLOT(inventoryChanged(QDBusObjectPath, QDBusMessage))) &&
        m_bus.connect({}, Root, IPutROOTProxy::staticInterfaceName(), "JobAdded", this,
                      SLOT(inventoryChanged(QDBusObjectPath, QDBusMessage))) &&
        m_bus.connect({}, Root, IPutROOTProxy::staticInterfaceName(), "LibraryChanged", this,
                      SLOT(onLibraryChanged(QDBusMessage))) &&
        m_bus.connect({}, {}, IPutDEVICEProxy::staticInterfaceName(), "StagingChanged", this,
                      SLOT(onStagingChanged(QDBusMessage))) &&
        m_bus.connect({}, {}, IPutJOBProxy::staticInterfaceName(), "Finished", this,
                      SLOT(onJobFinished(QString, QString, QString, QDBusMessage)));
    m_bus.connect({}, "/org/freedesktop/DBus/Local", "org.freedesktop.DBus.Local", "Disconnected",
                  this, SLOT(disconnected()));
    m_started = subscribed;
    if (subscribed)
        discover(true);
    else
        disconnected();
}

void ServiceConnection::refresh() {
    if (!m_started) {
        start();
    } else if (m_owner.isEmpty()) {
        discover(true);
    } else {
        refreshDeviceState();
        for (const auto &job : m_snapshot.root.value("Jobs").toStringList())
            readProperties(job);
    }
}

void ServiceConnection::refreshDeviceState() {
    auto paths = m_snapshot.root.value("Devices").toStringList();
    paths.prepend(Root);
    for (const auto &path : paths) {
        if (auto pending = m_reads.find(path); pending != m_reads.end())
            pending->again = true;
        else
            readProperties(path);
    }
}

bool ServiceConnection::ready() const {
    if (m_owner.isEmpty() || m_snapshot.root.value("ApiVersion").toUInt() != 1 ||
        !m_snapshot.root.contains("Devices") || !m_snapshot.root.contains("Jobs") ||
        !errorName().isEmpty())
        return false;
    for (const auto &path : m_snapshot.root.value("Devices").toStringList()) {
        if (!m_snapshot.devices.contains(path))
            return false;
    }
    for (const auto &path : m_snapshot.root.value("Jobs").toStringList()) {
        if (!m_snapshot.jobs.contains(path) && !m_retainedJobs.contains(path))
            return false;
    }
    return true;
}

QString ServiceConnection::errorName() const {
    if (!m_connectionError.isEmpty())
        return m_connectionError;
    for (auto it = m_readErrors.cbegin(); it != m_readErrors.cend(); ++it) {
        if (it.key() == Root ||
            m_snapshot.root.value("Devices").toStringList().contains(it.key()) ||
            m_snapshot.root.value("Jobs").toStringList().contains(it.key()))
            return it.value();
    }
    return {};
}

JobResult ServiceConnection::jobResult(const QString &path) const {
    return jobResult(path, m_owner.isEmpty() ? m_lastOwner : m_owner);
}

JobResult ServiceConnection::jobResult(const QString &path, const QString &owner) const {
    if (owner != m_owner || m_owner.isEmpty()) {
        const auto retired = m_retiredResults.constFind(owner);
        return retired == m_retiredResults.cend() ? JobResult{} : retired->value(path);
    }
    const auto job = m_jobs.constFind(path);
    return job == m_jobs.cend() ? JobResult{} : job->result();
}

void ServiceConnection::discover(bool activate) {
    if (m_discovering)
        return;
    if (!m_bus.isConnected()) {
        disconnected();
        return;
    }
    m_discovering = true;
    m_connectionError.clear();
    const auto epoch = m_generation;
    auto call = QDBusMessage::createMethodCall(Bus, BusPath, Bus, "GetNameOwner");
    call << QString(Service);
    watch(m_bus.asyncCall(call, TimeoutMs), [this, epoch, activate](const QDBusMessage &message) {
        if (epoch != m_generation)
            return;
        m_discovering = false;
        const QDBusPendingReply<QString> reply(message);
        if (!reply.isError()) {
            adopt(reply.value());
        } else if (!activate || reply.error().name() != NoOwner) {
            adopt({}, reply.error().name());
        } else {
            // Use a harmless well-known-name call to activate. No application
            // intent is ever sent until the owner has been discovered.
            m_discovering = true;
            auto activateCall = QDBusMessage::createMethodCall(Service, Root, Properties, "GetAll");
            activateCall << QString(IPutROOTProxy::staticInterfaceName());
            watch(m_bus.asyncCall(activateCall, TimeoutMs),
                  [this, epoch](const QDBusMessage &answer) {
                      if (epoch != m_generation)
                          return;
                      m_discovering = false;
                      if (answer.type() == QDBusMessage::ErrorMessage)
                          adopt({}, answer.errorName());
                      else
                          discover(false);
                  });
        }
    });
}

QStringList ServiceConnection::retireJobNamespace(const QString &owner) {
    auto &terminal = m_retiredResults[owner];
    QStringList unknown;
    for (const auto &path : m_retainedJobs | m_followedJobs) {
        auto &job = m_jobs[path];
        if (job.onRemoved(m_reads.value(path).changed) &&
            job.result().state == unknownJobResult().state)
            unknown.append(path);
        terminal.insert(path, job.result());
    }
    QTimer::singleShot(m_retiredJobRetentionMs, this,
                       [this, owner] { m_retiredResults.remove(owner); });
    return unknown;
}

void ServiceConnection::adopt(const QString &owner, const QString &error) {
    if (!owner.isEmpty() && owner == m_owner) {
        m_discovering = false;
        return;
    }
    const auto oldOwner = m_owner;
    const auto tracked = m_retainedJobs | m_followedJobs;
    const auto unknown = oldOwner.isEmpty() ? QStringList{} : retireJobNamespace(oldOwner);
    const auto retired = m_retiredResults.value(oldOwner);
    if (!oldOwner.isEmpty())
        m_lastOwner = oldOwner;
    ++m_generation;
    m_discovering = false;
    m_owner = owner;
    m_connectionError = error;
    m_snapshot = {};
    const auto refreshPaths = m_reads.keys();
    for (const auto &path : refreshPaths)
        abandonSettingsRefreshes(path);
    m_reads.clear();
    m_readErrors.clear();
    m_followedJobs.clear();
    m_retainedJobs.clear();
    m_jobs.clear();
    for (const auto &path : tracked) {
        if (!oldOwner.isEmpty() && !unknown.contains(path) && !m_reportedJobs.contains(path))
            reportJobOutcome(path, retired.value(path), oldOwner);
    }
    for (const auto &path : unknown) {
        const auto result = unknownJobResult();
        reportJobOutcome(path, result, oldOwner);
        emit jobFinished(path, result.state, result.errorCode, result.message);
    }
    m_jobContexts.clear();
    m_reportedJobs.clear();
    m_jobIntents.clear();
    const auto abandoned = m_intents.keys();
    for (const auto id : abandoned)
        finish(id, {}, iput::dbus::OwnerChanged, "The iPut service owner changed.");
    if (!m_owner.isEmpty())
        readProperties(Root);
    emit changed();
}

void ServiceConnection::ownerChanged(const QString &name, const QString &,
                                     const QString &newOwner) {
    if (name == Service && (newOwner != m_owner || m_discovering))
        adopt(newOwner, newOwner.isEmpty() ? QString(NoOwner) : QString());
}

void ServiceConnection::disconnected() {
    adopt({}, Disconnected);
}

bool ServiceConnection::fromOwner(const QDBusMessage &message) const {
    return !m_owner.isEmpty() && message.service() == m_owner;
}

void ServiceConnection::readProperties(const QString &path) {
    if (m_owner.isEmpty() || m_reads.contains(path))
        return;
    const bool root = path == Root;
    const bool device = path.startsWith(Devices);
    if (!root && !device && !path.startsWith(Jobs))
        return;
    if (!root && !device && m_jobs.value(path).removed())
        return;
    const auto interface = root     ? IPutROOTProxy::staticInterfaceName()
                           : device ? IPutDEVICEProxy::staticInterfaceName()
                                    : IPutJOBProxy::staticInterfaceName();
    const auto epoch = m_generation;
    const auto serial = ++m_nextRead;
    m_reads.insert(path, Read{serial, {}, {}, false, m_settingsRefreshes.take(path)});
    auto call = QDBusMessage::createMethodCall(m_owner, path, Properties, "GetAll");
    call.setAutoStartService(false);
    call << QString(interface);
    watch(m_bus.asyncCall(call, TimeoutMs), [this, epoch, serial, path, root,
                                             device](const QDBusMessage &message) {
        if (epoch != m_generation)
            return;
        const auto it = m_reads.find(path);
        if (it == m_reads.end() || it->serial != serial)
            return;
        const auto pending = *it;
        m_reads.erase(it);
        const QDBusPendingReply<QVariantMap> reply(message);
        const bool ok = !reply.isError() && !reply.value().isEmpty();
        if (!ok) {
            const auto error = reply.isError() ? reply.error().name() : QString();
            if (!root && !device && isMissingJobReply(error, !reply.isError())) {
                removeJob(path, pending.changed);
                return;
            }
            const auto name = reply.isError() ? error : QString(iput::dbus::InvalidReply);
            m_readErrors.insert(path, name);
            const auto saved = jobResult(path);
            if (!saved.state.isEmpty()) {
                reportJobOutcome(path, saved, m_owner);
            } else if (m_followedJobs.remove(path) && jobResult(path).state.isEmpty()) {
                reportJobOutcome(path,
                                 {QStringLiteral("failed"), name,
                                  reply.isError() ? reply.error().message() : QString()},
                                 m_owner);
                emit jobReadFailed(path, name,
                                   reply.isError() ? reply.error().message() : QString());
            }
        } else {
            m_readErrors.remove(path);
            auto props = unpack(reply.value()).toMap();
            mergeProperties(props, pending.changed, pending.invalidated);
            if (root) {
                m_snapshot.root = props;
                if (props.value("ApiVersion").toUInt() != 1 &&
                    !pending.invalidated.contains("ApiVersion"))
                    m_readErrors.insert(path, iput::dbus::UnsupportedApiVersion);
                reconcileInventory();
            } else if (device) {
                m_snapshot.devices.insert(path, props);
                observeDeviceJob(props);
            } else {
                auto &job = m_jobs[path];
                if (!job.applyReply(props))
                    return;
                m_snapshot.jobs.insert(path, props);
                rememberJobContext(path, props);
                const auto terminal = job.result();
                if (!terminal.state.isEmpty()) {
                    rememberTerminal(path);
                    reportJobOutcome(path, terminal, m_owner);
                }
            }
        }
        if (pending.again)
            readProperties(path);
        for (const auto id : pending.settingsRefreshes)
            emit settingsSnapshotRefreshed(
                id, ok && (!device ||
                           !m_snapshot.devices.value(path).value("Guid").toString().isEmpty()));
        emit changed();
    });
}

void ServiceConnection::reconcileInventory() {
    const auto devices = m_snapshot.root.value("Devices").toStringList();
    const auto jobs = m_snapshot.root.value("Jobs").toStringList();
    for (const auto &path : jobs) {
        if (isJobPath(path) && !m_retainedJobs.contains(path))
            m_followedJobs.insert(path);
    }
    for (const auto &path : m_snapshot.devices.keys()) {
        if (m_snapshot.root.contains("Devices") && !devices.contains(path))
            m_snapshot.devices.remove(path);
    }
    for (const auto &path : m_snapshot.jobs.keys()) {
        if (m_snapshot.root.contains("Jobs") && !jobs.contains(path) &&
            !m_followedJobs.contains(path) && !m_retainedJobs.contains(path))
            m_snapshot.jobs.remove(path);
    }
    for (const auto &path : m_reads.keys()) {
        if ((path.startsWith(Devices) && m_snapshot.root.contains("Devices") &&
             !devices.contains(path)) ||
            (path.startsWith(Jobs) && m_snapshot.root.contains("Jobs") && !jobs.contains(path) &&
             !m_followedJobs.contains(path) && !m_retainedJobs.contains(path))) {
            abandonSettingsRefreshes(path);
            m_reads.remove(path);
        }
    }
    for (const auto &path : m_readErrors.keys()) {
        if ((path.startsWith(Devices) && !devices.contains(path)) ||
            (path.startsWith(Jobs) && !jobs.contains(path)))
            m_readErrors.remove(path);
    }
    for (const auto &path : devices) {
        if (!m_snapshot.devices.contains(path))
            readProperties(path);
    }
    for (const auto &path : jobs) {
        if (!m_snapshot.jobs.contains(path) && !m_retainedJobs.contains(path))
            readProperties(path);
    }
}

void ServiceConnection::observeDeviceJob(const QVariantMap &device) {
    const auto path = device.value("ActiveJob").toString();
    if (isJobPath(path) && !device.value("Guid").toString().isEmpty()) {
        auto &context = m_jobContexts[path];
        context.devicePath = QString::fromLatin1(Devices) + device.value("Guid").toString();
        context.deviceName = device.value("Name").toString();
    }
    if (isJobPath(path) && !m_followedJobs.contains(path) && !m_retainedJobs.contains(path))
        watchJob(path);
}

void ServiceConnection::propertiesChanged(const QString &interface, const QVariantMap &changed,
                                          const QStringList &invalidated,
                                          const QDBusMessage &message) {
    if (!fromOwner(message))
        return;
    const auto path = message.path();
    const bool job = isJobPath(path) && interface == IPutJOBProxy::staticInterfaceName();
    if (job && m_jobs.value(path).removed())
        return;
    if (job)
        rememberJobContext(path, changed);
    const bool root = path == Root && interface == IPutROOTProxy::staticInterfaceName();
    QVariantMap *props = nullptr;
    if (root) {
        props = &m_snapshot.root;
    } else if (interface == IPutDEVICEProxy::staticInterfaceName() &&
               m_snapshot.devices.contains(path)) {
        props = &m_snapshot.devices[path];
    } else if (job && m_snapshot.jobs.contains(path)) {
        props = &m_snapshot.jobs[path];
    } else if (!(path.startsWith(Devices) && interface == IPutDEVICEProxy::staticInterfaceName()) &&
               !job) {
        return;
    }
    if (auto pending = m_reads.find(path); pending != m_reads.end()) {
        mergeProperties(pending->changed, changed, invalidated);
        for (auto it = changed.cbegin(); it != changed.cend(); ++it)
            pending->invalidated.removeAll(it.key());
        pending->invalidated.append(invalidated);
        pending->again |= !invalidated.isEmpty();
    } else if (props && !invalidated.isEmpty()) {
        readProperties(path);
    } else if (job && !props) {
        // A terminal State can arrive before the intent reply identifies this job.
        if (m_jobs[path].observeProperties(changed))
            rememberTerminal(path);
    }
    if (props) {
        mergeProperties(*props, changed, invalidated);
        if (interface == IPutDEVICEProxy::staticInterfaceName()) {
            observeDeviceJob(*props);
        } else if (job) {
            const auto terminal = jobResultFromProperties(*props);
            if (!terminal.state.isEmpty()) {
                m_jobs[path].observeResult(terminal);
                rememberTerminal(path);
                reportJobOutcome(path, terminal, m_owner);
            }
        }
    }
    if (root)
        reconcileInventory();
    if (props)
        emit this->changed();
}

void ServiceConnection::settingsChanged(const QString &revision, const QDBusMessage &message) {
    propertiesChanged(IPutROOTProxy::staticInterfaceName(), {{"SettingsRevision", revision}}, {},
                      message);
}

void ServiceConnection::inventoryChanged(const QDBusObjectPath &, const QDBusMessage &message) {
    if (!fromOwner(message))
        return;
    if (auto pending = m_reads.find(Root); pending != m_reads.end())
        pending->again = true;
    else
        readProperties(Root);
}

void ServiceConnection::onLibraryChanged(const QDBusMessage &message) {
    if (fromOwner(message))
        emit libraryChanged();
}

void ServiceConnection::onStagingChanged(const QDBusMessage &message) {
    if (fromOwner(message) && message.path().startsWith(Devices))
        emit stagingChanged(message.path());
}

void ServiceConnection::watchJob(const QString &path) {
    if (!isJobPath(path))
        return;
    if (m_owner.isEmpty()) {
        if (m_connectionError == NoOwner) {
            const auto result = unknownJobResult();
            auto &retired = m_retiredResults[m_lastOwner];
            if (!retired.contains(path)) {
                retired.insert(path, result);
                emit operationFinished(0, jobOutcome(path, result), m_lastOwner);
                emit jobFinished(path, result.state, result.errorCode, result.message);
            }
            emit changed();
        }
        return;
    }
    if (!m_retainedJobs.contains(path))
        m_followedJobs.insert(path);
    readProperties(path);
}

void ServiceConnection::onInterfacesRemoved(const QDBusObjectPath &path,
                                            const QStringList &interfaces,
                                            const QDBusMessage &message) {
    if (fromOwner(message) && isJobPath(path.path()) &&
        interfaces.contains(IPutJOBProxy::staticInterfaceName()))
        removeJob(path.path());
}

void ServiceConnection::removeJob(const QString &path, const QVariantMap &observed) {
    // Every GetAll captures its per-path read serial. Dropping it invalidates
    // even a successful reply already queued for this job.
    const auto read = m_reads.take(path);
    auto &job = m_jobs[path];
    if (!job.onRemoved(read.serial ? read.changed : observed))
        return;
    const auto result = job.result();
    const bool tracked = m_followedJobs.contains(path) || m_retainedJobs.contains(path);
    rememberJobContext(path, m_snapshot.jobs.value(path));
    m_snapshot.jobs.remove(path);
    m_readErrors.remove(path);
    if (tracked)
        rememberTerminal(path);
    scheduleRemovedJobExpiry(path);
    // A retained job may have finished before this client connected. Cache a
    // tombstone for later watches, but don't announce an unobserved job.
    if (tracked) {
        reportJobOutcome(path, result, m_owner);
        if (result.state == unknownJobResult().state)
            emit jobFinished(path, result.state, result.errorCode, result.message);
        refreshDeviceState();
    }
    emit changed();
}

void ServiceConnection::rememberTerminal(const QString &path) {
    m_followedJobs.remove(path);
    m_retainedJobs.insert(path);
}

void ServiceConnection::scheduleRemovedJobExpiry(const QString &path) {
    // The daemon owns the lifetime of exported jobs. Start the cache timer only
    // once the export has ended, not when the result first becomes terminal.
    const auto epoch = m_generation;
    QTimer::singleShot(m_retiredJobRetentionMs, this, [this, epoch, path] {
        if (epoch != m_generation)
            return;
        m_retainedJobs.remove(path);
        m_jobs.remove(path);
        m_jobContexts.remove(path);
        m_reportedJobs.remove(path);
        // Expiry only evicts a cached result. A stale root Jobs list is not a
        // reason to read the removed object again and report a second outcome.
        emit changed();
    });
}

void ServiceConnection::reportJobOutcome(const QString &path, const JobResult &result,
                                         const QString &owner) {
    if (isTerminalJobState(result.state)) {
        // Extend the daemon's bounded read window once after consuming the result.
        IPutJOBProxy proxy(owner, path, m_bus);
        proxy.setTimeout(TimeoutMs);
        proxy.AcknowledgeResult();
    }
    const auto intents = m_jobIntents.take(path);
    const bool first = !m_reportedJobs.contains(path);
    m_reportedJobs.insert(path);
    rememberJobContext(path, m_snapshot.jobs.value(path));
    auto outcome = jobOutcome(path, result);
    const auto context = m_jobContexts.value(path);
    outcome.jobKind = context.jobKind;
    outcome.devicePath = context.devicePath;
    outcome.deviceName = context.deviceName;
    if (intents.isEmpty() && first)
        deliverOperationOutcome(0, outcome, owner, context.operationKind);
    for (const auto id : intents)
        deliverOperationOutcome(id, outcome, owner, context.operationKind);
}

void ServiceConnection::rememberJobContext(const QString &path, const QVariantMap &properties) {
    auto &context = m_jobContexts[path];
    if (properties.contains("Kind"))
        context.jobKind = properties.value("Kind").toString();
    if (properties.contains("Device"))
        context.devicePath = unpack(properties.value("Device")).toString();
    const auto name = m_snapshot.devices.value(context.devicePath).value("Name").toString();
    if (!name.isEmpty())
        context.deviceName = name;
}

void ServiceConnection::deliverOperationOutcome(quint64 id, OperationOutcome outcome,
                                                const QString &owner,
                                                const QString &operationKind) {
    if (outcome.state != unknownJobResult().state || !outcome.devicePath.startsWith(Devices) ||
        m_owner.isEmpty()) {
        emit operationFinished(id, outcome, owner);
        return;
    }
    // Subscribe-before-query inventory tracking is independent of this recovery
    // read. Do not publish an error against a stale pre-operation snapshot.
    const auto epoch = m_generation;
    const auto recoveryOwner = m_owner;
    const auto effectKind = operationKind.isEmpty() ? outcome.jobKind : operationKind;
    auto request =
        QDBusMessage::createMethodCall(recoveryOwner, outcome.devicePath, Properties, "GetAll");
    request.setAutoStartService(false);
    request << QString(IPutDEVICEProxy::staticInterfaceName());
    watch(m_bus.asyncCall(request, TimeoutMs), [this, id, outcome = std::move(outcome), owner,
                                                epoch, recoveryOwner,
                                                effectKind](const QDBusMessage &message) mutable {
        const QDBusPendingReply<QVariantMap> reply(message);
        // Qt's matching in-process replies may omit their sender. The pending
        // call pins the destination; explicit mismatches and stale owners do not match.
        if (!reply.isError() &&
            recoveryReplyMatches(message.service(), recoveryOwner, m_owner, epoch, m_generation)) {
            const auto device = unpack(reply.value()).toMap();
            if (device.value("Guid").toString() == outcome.devicePath.section('/', -1)) {
                outcome.effectObserved = operationEffectObserved(effectKind, device);
                if (!device.value("Name").toString().isEmpty())
                    outcome.deviceName = device.value("Name").toString();
            }
        }
        emit operationFinished(id, outcome, owner);
    });
}

void ServiceConnection::onJobFinished(const QString &state, const QString &errorCode,
                                      const QString &text, const QDBusMessage &message) {
    const auto path = message.path();
    if (!fromOwner(message) || !isJobPath(path) || m_jobs.value(path).removed())
        return;
    const auto details = m_snapshot.jobs.value(path);
    const auto pending = m_reads.constFind(path);
    const auto observed = [&](const QString &key) {
        return details.value(key,
                             pending == m_reads.cend() ? QVariant{} : pending->changed.value(key));
    };
    const auto skipped = observed("SkippedCount");
    const auto undo = observed("UndoToken");
    const JobResult result{state, errorCode, text, skipped.toUInt(), undo.toString()};
    m_jobs[path].observeResult(result);
    rememberTerminal(path);
    if (auto job = m_snapshot.jobs.find(path); job != m_snapshot.jobs.end()) {
        job->insert("State", state);
        job->insert("ErrorCode", errorCode);
        job->insert("Message", text);
    }
    // If the job was unknown at Finished time, read its properties so the
    // outcome includes the properties that are not Finished signal arguments.
    if (!skipped.isValid() || !undo.isValid())
        readProperties(path);
    else
        reportJobOutcome(path, result, m_owner);
    emit jobFinished(path, state, errorCode, text);
    emit changed();
}

void ServiceConnection::finish(quint64 id, const QVariant &value, const QString &error,
                               const QString &text, const QString &job) {
    if (!m_intents.contains(id))
        return;
    const auto sent = m_intents.take(id);
    const auto context = m_intentContexts.take(id);
    const auto owner = m_owner;
    if (!job.isEmpty())
        m_jobIntents[job].append(id);
    emit intentFinished(id, value, error, text);
    if (job.isEmpty()) {
        auto outcome = intentOutcome(error, text, sent);
        outcome.jobKind = context.jobKind;
        outcome.devicePath = context.devicePath;
        outcome.deviceName = context.deviceName;
        deliverOperationOutcome(id, outcome, owner);
    } else if (!m_reads.contains(job)) {
        const auto terminal = jobResult(job, owner);
        if (!terminal.state.isEmpty())
            reportJobOutcome(job, terminal, owner);
    }
}

bool ServiceConnection::canInvokeJob(const QString &path) const {
    if (!isJobPath(path))
        return false;
    if (m_snapshot.jobs.contains(path) ||
        m_snapshot.root.value("Jobs").toStringList().contains(path))
        return true;
    // Device/root references are authoritative before the job's GetAll completes.
    return std::any_of(
        m_snapshot.devices.cbegin(), m_snapshot.devices.cend(),
        [&](const QVariantMap &device) { return device.value("ActiveJob").toString() == path; });
}

template <typename Proxy, typename Call>
quint64 ServiceConnection::invoke(const QString &path, Call call, const QString &kind) {
    const auto id = ++m_nextIntent;
    m_intents.insert(id, false);
    auto &context = m_intentContexts[id];
    context.jobKind = kind;
    if constexpr (std::is_same_v<Proxy, IPutDEVICEProxy>) {
        context.devicePath = path;
        context.deviceName = m_snapshot.devices.value(path).value("Name").toString();
    }
    const bool validPath =
        (std::is_same_v<Proxy, IPutROOTProxy> && path == Root) ||
        (std::is_same_v<Proxy, IPutDEVICEProxy> && m_snapshot.devices.contains(path)) ||
        (std::is_same_v<Proxy, IPutJOBProxy> && canInvokeJob(path));
    if (m_owner.isEmpty() || m_snapshot.root.value("ApiVersion").toUInt() != 1 || !validPath) {
        QTimer::singleShot(0, this, [this, id] {
            finish(id, {}, iput::dbus::Unavailable, "The iPut object is not available.");
        });
        return id;
    }

    const auto epoch = m_generation;
    Proxy proxy(m_owner, path, m_bus);
    proxy.setTimeout(TimeoutMs);
    m_intents[id] = true;
    using Reply = decltype(call(proxy));
    watch(call(proxy), [this, epoch, id](const QDBusMessage &message) {
        if (epoch != m_generation)
            return;
        const Reply reply(message);
        if (reply.isError()) {
            finish(id, {}, reply.error().name(), reply.error().message());
            return;
        }
        if constexpr (std::is_same_v<Reply, QDBusPendingReply<QDBusObjectPath>>) {
            const auto path = reply.value().path();
            if (!isJobPath(path)) {
                finish(id, {}, iput::dbus::InvalidReply, "No job was returned.");
                return;
            }
            const auto context = m_intentContexts.value(id);
            auto &jobContext = m_jobContexts[path];
            if (!context.jobKind.isEmpty())
                jobContext.operationKind = context.jobKind;
            if (jobContext.jobKind.isEmpty())
                jobContext.jobKind = context.jobKind;
            if (jobContext.devicePath.isEmpty())
                jobContext.devicePath = context.devicePath;
            if (jobContext.deviceName.isEmpty())
                jobContext.deviceName = context.deviceName;
            watchJob(path);
            finish(id, path, {}, {}, path);
        } else if constexpr (std::is_same_v<Reply, QDBusPendingReply<QString, QString>>) {
            finish(id, QVariantMap{{"json", reply.template argumentAt<0>()},
                                   {"revision", reply.template argumentAt<1>()}});
        } else if constexpr (std::is_same_v<Reply, QDBusPendingReply<DictionaryList>>) {
            finish(id, unpack(QVariant::fromValue(reply.value())));
        } else if constexpr (std::is_same_v<Reply, QDBusPendingReply<DictionaryList, QString>>) {
            finish(id, QVariant::fromValue(decodeBrowseResult(reply.template argumentAt<0>(),
                                                              reply.template argumentAt<1>())));
        } else if constexpr (std::is_same_v<Reply, QDBusPendingReply<QString>>) {
            finish(id, reply.value());
        } else if constexpr (std::is_same_v<Reply, QDBusPendingReply<QVariantMap>>) {
            finish(id, unpack(QVariant::fromValue(reply.value())));
        } else {
            static_assert(std::is_same_v<Reply, QDBusPendingReply<>>);
            finish(id, {});
        }
    });
    return id;
}

quint64 ServiceConnection::readFirstSyncChoice(const QString &path) {
    return readDeviceChoice(path, QStringLiteral("FirstSyncChoice"));
}

quint64 ServiceConnection::readFirstImportChoice(const QString &path) {
    return readDeviceChoice(path, QStringLiteral("FirstImportChoice"));
}

quint64 ServiceConnection::readDeviceChoice(const QString &path, const QString &property) {
    const auto id = ++m_nextIntent;
    m_intents.insert(id, false);
    if (!ready() || !m_snapshot.devices.contains(path)) {
        QTimer::singleShot(0, this, [this, id] {
            finish(id, {}, iput::dbus::Unavailable, "The iPut object is not available.");
        });
        return id;
    }
    const auto epoch = m_generation;
    auto request = QDBusMessage::createMethodCall(m_owner, path, Properties, "Get");
    request << IPutDEVICEProxy::staticInterfaceName() << property;
    m_intents[id] = true;
    watch(m_bus.asyncCall(request, TimeoutMs),
          [this, id, epoch, property](const QDBusMessage &message) {
              if (epoch != m_generation)
                  return;
              const QDBusPendingReply<QDBusVariant> reply(message);
              if (reply.isError()) {
                  finish(id, {}, reply.error().name(), reply.error().message());
                  return;
              }
              const auto choice = unpack(reply.value().variant()).toMap();
              if (choice.isEmpty())
                  finish(id, {}, iput::dbus::InvalidReply,
                         property == QStringLiteral("FirstSyncChoice")
                             ? QStringLiteral("The first sync choice is no longer available.")
                             : QStringLiteral("The first import choice is no longer available."));
              else
                  finish(id, choice);
          });
    return id;
}

quint64 ServiceConnection::getSettings() {
    return invoke<IPutROOTProxy>(Root, [](auto &proxy) { return proxy.GetSettings(); });
}

quint64 ServiceConnection::getMemoryReport() {
    return invoke<IPutROOTProxy>(Root, [](auto &proxy) { return proxy.GetMemoryReport(); });
}

quint64 ServiceConnection::updateSettings(const QString &revision, const QString &patch) {
    return invoke<IPutROOTProxy>(
        Root, [&](auto &proxy) { return proxy.UpdateSettings(revision, patch); });
}

quint64 ServiceConnection::addLibraryFolder(const QString &path, const QString &videoKind) {
    return invoke<IPutROOTProxy>(
        Root, [&](auto &proxy) { return proxy.AddLibraryFolder(path, videoKind); });
}

quint64 ServiceConnection::removeLibraryFolder(const QString &path) {
    return invoke<IPutROOTProxy>(Root,
                                 [&](auto &proxy) { return proxy.RemoveLibraryFolder(path); });
}

quint64 ServiceConnection::listLibrary(const QString &view, const QVariantMap &query) {
    return invoke<IPutROOTProxy>(
        Root, [&](auto &proxy) { return proxy.ListLibrary(view, libraryQuery(query)); });
}

quint64 ServiceConnection::browse(const BrowseTarget &target, const QString &view,
                                  const BrowseQuery &query) {
    const auto arguments = browseArguments(target, query);
    if (target.surface == BrowseTarget::Surface::Library)
        return invoke<IPutROOTProxy>(
            Root, [&](auto &proxy) { return proxy.BrowseLibrary(view, arguments); });
    return invoke<IPutDEVICEProxy>(
        target.device.path(), [&](auto &proxy) { return proxy.BrowseStaging(view, arguments); });
}

quint64 ServiceConnection::rescanLibrary() {
    return invoke<IPutROOTProxy>(Root, [](auto &proxy) { return proxy.RescanLibrary(); });
}

quint64 ServiceConnection::removeLibraryItems(const QStringList &ids) {
    return invoke<IPutROOTProxy>(Root, [&](auto &proxy) { return proxy.RemoveLibraryItems(ids); });
}

quint64 ServiceConnection::restoreLibraryItems(const QStringList &paths) {
    return invoke<IPutROOTProxy>(Root,
                                 [&](auto &proxy) { return proxy.RestoreLibraryItems(paths); });
}

quint64 ServiceConnection::trashLibraryItems(const QStringList &ids) {
    return invoke<IPutROOTProxy>(Root, [&](auto &proxy) { return proxy.TrashLibraryItems(ids); });
}

quint64 ServiceConnection::trashLibraryItemChecked(const QString &id, const QString &expectedPath) {
    return invoke<IPutROOTProxy>(
        Root, [&](auto &proxy) { return proxy.TrashLibraryItemChecked(id, expectedPath); });
}

quint64 ServiceConnection::undoLibraryTrash(const QString &token) {
    return invoke<IPutROOTProxy>(Root, [&](auto &proxy) { return proxy.UndoLibraryTrash(token); });
}

quint64 ServiceConnection::editLibraryItem(const QString &id, const QVariantMap &fields) {
    return invoke<IPutROOTProxy>(Root,
                                 [&](auto &proxy) { return proxy.EditLibraryItem(id, fields); });
}

quint64 ServiceConnection::fixLibraryMetadata(const QString &scope, const QStringList &ids,
                                              const QVariantMap &context) {
    return invoke<IPutROOTProxy>(
        Root, [&](auto &proxy) { return proxy.FixLibraryMetadata(scope, ids, context); });
}

quint64 ServiceConnection::getLibraryFixCounts(const QVariantMap &context) {
    return invoke<IPutROOTProxy>(Root,
                                 [&](auto &proxy) { return proxy.GetLibraryFixCounts(context); });
}

quint64 ServiceConnection::listStaging(const QString &device, const QString &view,
                                       const QVariantMap &query) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.ListStaging(view, libraryQuery(query)); });
}

quint64 ServiceConnection::stage(const QString &device, const QStringList &ids) {
    return invoke<IPutDEVICEProxy>(device, [&](auto &proxy) { return proxy.Stage(ids); }, "stage");
}

quint64 ServiceConnection::stagePaths(const QString &device, const QStringList &absolutePaths) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.StagePaths(absolutePaths); }, "stage");
}

quint64 ServiceConnection::cleanUp(const QString &device, const QString &scope,
                                   const QStringList &ids) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.CleanUp(scope, ids); }, "cleanup");
}

quint64 ServiceConnection::editItem(const QString &device, const QString &stagingId,
                                    const QVariantMap &fields) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.EditItem(stagingId, fields); }, "edit");
}

quint64 ServiceConnection::unstage(const QString &device, const QStringList &ids) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.Unstage(ids); }, "unstage");
}

quint64 ServiceConnection::getPlaylist(const QString &device, const QString &id) {
    return invoke<IPutDEVICEProxy>(device, [&](auto &proxy) { return proxy.GetPlaylist(id); });
}

quint64 ServiceConnection::savePlaylist(const QString &device, const QString &id,
                                        const QString &revision, const QString &name,
                                        const QStringList &entries) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.SavePlaylist(id, revision, name, entries); },
        "edit");
}

quint64 ServiceConnection::undoUnstage(const QString &device, const QString &token) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.UndoUnstage(token); }, "unstage");
}

quint64 ServiceConnection::saveToLibrary(const QString &device, const QStringList &ids,
                                         const QString &folder) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.SaveToLibrary(ids, folder); }, "save-to-library");
}

quint64 ServiceConnection::renameIpod(const QString &device, const QString &name) {
    return invoke<IPutDEVICEProxy>(
        device, [name](auto &p) { return p.RenameIpod(name); }, QStringLiteral("rename-ipod"));
}

quint64 ServiceConnection::setClock(const QString &device) {
    return invoke<IPutDEVICEProxy>(
        device, [](auto &p) { return p.SetClock(); }, QStringLiteral("set-clock"));
}

quint64 ServiceConnection::sync(const QString &device) {
    return invoke<IPutDEVICEProxy>(device, [](auto &proxy) { return proxy.Sync(); }, "sync");
}

quint64 ServiceConnection::syncAndEject(const QString &device) {
    return invoke<IPutDEVICEProxy>(
        device, [](auto &proxy) { return proxy.SyncAndEject(); }, "sync");
}

quint64 ServiceConnection::chooseFirstSync(const QString &device, const QString &choice) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.ChooseFirstSync(choice); }, "sync");
}

quint64 ServiceConnection::setBackupPolicy(const QString &device, const QString &policy) {
    return invoke<IPutDEVICEProxy>(device,
                                   [&](auto &proxy) { return proxy.SetBackupPolicy(policy); });
}

quint64 ServiceConnection::stopSync(const QString &device) {
    return invoke<IPutDEVICEProxy>(device, [](auto &proxy) { return proxy.StopSync(); });
}

quint64 ServiceConnection::eject(const QString &device) {
    return invoke<IPutDEVICEProxy>(device, [](auto &proxy) { return proxy.Eject(); }, "eject");
}

quint64 ServiceConnection::backup(const QString &device) {
    return invoke<IPutDEVICEProxy>(device, [](auto &proxy) { return proxy.Backup(); }, "backup");
}

quint64 ServiceConnection::prepare(const QString &device) {
    return invoke<IPutDEVICEProxy>(device, [](auto &proxy) { return proxy.Prepare(); }, "prepare");
}

quint64 ServiceConnection::startFirstImport(const QString &device) {
    return invoke<IPutDEVICEProxy>(
        device, [](auto &proxy) { return proxy.StartFirstImport(); }, "prepare");
}

quint64 ServiceConnection::listBackups(const QString &device) {
    return invoke<IPutDEVICEProxy>(device, [](auto &proxy) { return proxy.ListBackups(); });
}

quint64 ServiceConnection::restore(const QString &device, const QString &backupId) {
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.Restore(backupId); }, "restore");
}

quint64 ServiceConnection::getDeviceSettings(const QString &device) {
    return invoke<IPutDEVICEProxy>(device, [](auto &proxy) { return proxy.GetSettings(); });
}

quint64 ServiceConnection::updateDeviceSettings(const QString &device, const QString &revision,
                                                const QString &patch) {
    const auto kind =
        QJsonDocument::fromJson(patch.toUtf8()).object().value("setupCompleted").toBool()
            ? QStringLiteral("setup")
            : QStringLiteral("settings");
    return invoke<IPutDEVICEProxy>(
        device, [&](auto &proxy) { return proxy.UpdateSettings(revision, patch); }, kind);
}

quint64 ServiceConnection::forget(const QString &device) {
    return invoke<IPutDEVICEProxy>(device, [](auto &proxy) { return proxy.Forget(); });
}

quint64 ServiceConnection::cancel(const QString &job) {
    return invoke<IPutJOBProxy>(job, [](auto &proxy) { return proxy.Cancel(); });
}

QString ServiceConnection::settingsRevision(const QString &device) const {
    const auto &properties = device.isEmpty() ? m_snapshot.root : m_snapshot.devices.value(device);
    return properties.value("SettingsRevision").toString();
}

quint64 ServiceConnection::refreshSettingsSnapshot(const QString &device) {
    const auto id = ++m_nextIntent;
    const auto path = device.isEmpty() ? QString::fromLatin1(Root) : device;
    if (m_owner.isEmpty() || (!device.isEmpty() && !m_snapshot.devices.contains(device))) {
        QTimer::singleShot(0, this, [this, id] { emit settingsSnapshotRefreshed(id, false); });
    } else {
        m_settingsRefreshes[path].append(id);
        if (auto pending = m_reads.find(path); pending != m_reads.end())
            pending->again = true;
        else
            readProperties(path);
    }
    return id;
}

void ServiceConnection::abandonSettingsRefreshes(const QString &path) {
    auto refreshes = m_settingsRefreshes.take(path);
    if (const auto pending = m_reads.constFind(path); pending != m_reads.cend())
        refreshes.append(pending->settingsRefreshes);
    for (const auto id : refreshes)
        emit settingsSnapshotRefreshed(id, false);
}

} // namespace IPut::Client
