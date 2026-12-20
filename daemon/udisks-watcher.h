// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "logic.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QTimer>
#include <atomic>
#include <functional>
#include <memory>

namespace iput::daemon {

class Worker;

struct Disk {
    QString guid, owner, drive, block, filesystem, node, seat, sysPath;
    QString usbSysPath;
    quint64 number = 0, sequence = 0, filesystemNumber = 0;
    bool canPowerOff = false;
    QMap<QString, QStringList> mounts;
    IdentitySource identitySource = IdentitySource::Scsi;
    bool sameAttachment(const Disk &other) const;
};

using Attachment = std::shared_ptr<std::atomic_bool>;
bool activeSeat(const Disk &disk);
// Call only after verifying that the user's session is active on the device's seat.
bool graphicalSessionActive();
bool attachmentPresent(const Disk &disk, const Attachment &live);
QString mountDevice(const Disk &disk, const Attachment &live, QString *error);
bool matchesMount(const Disk &disk, const QString &mount);
quint64 mountId(const QString &path);
bool sameMountedFilesystem(quint64 expectedId, quint64 observedId, const QString &expectedGuid,
                           const QString &observedGuid);

class MountHandle {
public:
    MountHandle(const QString &path, quint64 expectedId);
    ~MountHandle();
    MountHandle(const MountHandle &) = delete;
    MountHandle &operator=(const MountHandle &) = delete;
    QString path() const;
    bool flush() const;

private:
    int m_fd = -1;
};

enum class EjectOutcome { StillMounted, Unmounted, PoweredOff };
struct EjectResult {
    Result result;
    std::optional<EjectOutcome> outcome;
};
using ReportEject = std::function<void(uint, uint, const QString &, bool)>;
EjectResult ejectDevice(const Disk &disk, const Attachment &live, const ReportEject &report = {});
QString activationFailure(const QString &guid, const QDBusMessage &reply);
void activateApp(const QString &guid, QObject *context);

class UdisksWatcher : public QObject {
    Q_OBJECT
public:
    explicit UdisksWatcher(QObject *parent = nullptr,
                           const QDBusConnection &bus = QDBusConnection::systemBus());
    ~UdisksWatcher() override;
    bool start();
    void refresh();
    bool discovering() const;
    bool available() const { return m_available; }
    bool hasUnidentifiedDisks() const { return !m_probes.isEmpty(); }

signals:
    void inventory(const QList<Disk> &disks);
    void availability(bool available);
    void invalidated(const QString &path);
    void settled();
    void sessionChanged();

private slots:
    void added(const QDBusMessage &message);
    void removed(const QDBusMessage &message);
    void propertiesChanged(const QDBusMessage &message);
    void ownerChanged();
    void sessionEvent();

private:
    void snapshot();
    void readSnapshot(quint64 generation, const QString &owner);
    void finishSnapshot(quint64 generation, const QString &owner, const QDBusMessage &reply);
    void watchCall(const QDBusMessage &request, std::function<void(QDBusMessage)> handle);
    void setAvailable(bool available);
    void identifyDisks(QList<Disk> disks);
    void probe(const Disk &disk, const Attachment &live);
    void discardProbes(const QString &path = {});
    struct Probe {
        Disk disk;
        Attachment live;
        QString guid;
        bool done = false;
    };
    QDBusConnection m_bus;
    QTimer m_timer;
    quint64 m_generation = 0;
    bool m_pending = false;
    bool m_dirty = false;
    bool m_available = false;
    QList<DeviceRule> m_rules;
    QMap<QString, Probe> m_probes;
    std::unique_ptr<Worker> m_probeWorker;
};

} // namespace iput::daemon
