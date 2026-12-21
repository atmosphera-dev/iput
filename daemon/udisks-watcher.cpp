// SPDX-License-Identifier: GPL-3.0-or-later
#include "udisks-watcher.h"
#include "device/device_identity.h"
#include "device/scsi_sysinfo.h"
#include "iput-dbus-contract.h"
#include "work.h"
#include "presentation.h"

#include <QDBusArgument>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <algorithm>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

namespace iput::daemon {
using namespace Qt::StringLiterals;
namespace {
const auto udisks = u"org.freedesktop.UDisks2"_s;
const auto manager = u"/org/freedesktop/UDisks2"_s;
const auto objectManager = u"org.freedesktop.DBus.ObjectManager"_s;
const auto properties = u"org.freedesktop.DBus.Properties"_s;
const auto blockInterface = u"org.freedesktop.UDisks2.Block"_s;
const auto driveInterface = u"org.freedesktop.UDisks2.Drive"_s;
const auto partitionInterface = u"org.freedesktop.UDisks2.Partition"_s;
const auto filesystemInterface = u"org.freedesktop.UDisks2.Filesystem"_s;
const auto login = u"org.freedesktop.login1"_s;
const auto systemd = u"org.freedesktop.systemd1"_s;
const QVariantMap noPrompt{{u"auth.no_user_interaction"_s, true}};
using Interfaces = QMap<QString, QVariantMap>;
using Objects = QMap<QDBusObjectPath, Interfaces>;

QDBusMessage method(const QString &name, const QString &path, const QString &interface,
                    const QString &member, const QVariantList &args = {}) {
    auto call = QDBusMessage::createMethodCall(name, path, interface, member);
    call.setArguments(args);
    return call;
}

QDBusMessage call(const QDBusConnection &bus, const QString &name, const QString &path,
                  const QString &interface, const QString &member, const QVariantList &args = {},
                  int timeout = 3000) {
    return bus.call(method(name, path, interface, member, args), QDBus::Block, timeout);
}

QVariant get(const QDBusConnection &bus, const QString &name, const QString &path,
             const QString &interface, const QString &key) {
    return qdbus_cast<QDBusVariant>(
               call(bus, name, path, properties, u"Get"_s, {interface, key}).arguments().value(0))
        .variant();
}

QString pathValue(const QVariant &value) {
    return qdbus_cast<QDBusObjectPath>(value).path();
}

QString tuplePath(const QVariant &value) {
    if (value.metaType() != QMetaType::fromType<QDBusArgument>())
        return {};
    const auto arg = value.value<QDBusArgument>();
    QDBusObjectPath path;
    QString id;
    arg.beginStructure();
    arg >> id >> path;
    arg.endStructure();
    return path.path();
}

QString activeSession(const Disk &disk) {
    const auto bus = QDBusConnection::systemBus();
    const auto seat = pathValue(call(bus, login, u"/org/freedesktop/login1"_s,
                                     u"org.freedesktop.login1.Manager"_s, u"GetSeat"_s, {disk.seat})
                                    .arguments()
                                    .value(0));
    if (seat.isEmpty() || seat == u"/"_s)
        return {};
    const auto session =
        tuplePath(get(bus, login, seat, u"org.freedesktop.login1.Seat"_s, u"ActiveSession"_s));
    if (session.isEmpty() || session == u"/"_s)
        return {};
    const auto reply =
        call(bus, login, session, properties, u"GetAll"_s, {u"org.freedesktop.login1.Session"_s});
    const auto values = qdbus_cast<QVariantMap>(reply.arguments().value(0));
    const auto user = values.value(u"User"_s);
    if (user.metaType() != QMetaType::fromType<QDBusArgument>())
        return {};
    const auto arg = user.value<QDBusArgument>();
    uint uid = uint(-1);
    QDBusObjectPath userPath;
    arg.beginStructure();
    arg >> uid >> userPath;
    arg.endStructure();
    return uid == ::geteuid() && values.value(u"Active"_s).toBool() &&
                   values.contains(u"Remote"_s) && !values.value(u"Remote"_s).toBool() &&
                   tuplePath(values.value(u"Seat"_s)) == seat
               ? session
               : QString();
}

QByteArray sysAttribute(const QString &path, const QString &name) {
    QFile file(path + u'/' + name);
    return file.open(QIODevice::ReadOnly) ? file.read(4096).trimmed() : QByteArray();
}

QString sysBlock(quint64 number) {
    return QFileInfo(u"/sys/dev/block/%1:%2"_s.arg(major(number)).arg(minor(number)))
        .canonicalFilePath();
}

QString readUsbProperties(QVariantMap &drive, const QString &sysPath) {
    auto parent = sysPath;
    while (parent.startsWith(u"/sys/devices/"_s)) {
        const auto vendor = sysAttribute(parent, u"idVendor"_s);
        const auto product = sysAttribute(parent, u"idProduct"_s);
        if (!vendor.isEmpty() && !product.isEmpty()) {
            drive.insert(u"UsbVendor"_s, QString::fromLatin1(vendor));
            drive.insert(u"UsbProduct"_s, QString::fromLatin1(product));
            drive.insert(u"UsbSerial"_s, QString::fromLatin1(sysAttribute(parent, u"serial"_s)));
            return parent;
        }
        parent = QFileInfo(parent).path();
    }
    return {};
}

QStringList mountPoints(const QVariant &value) {
    QStringList result;
    for (const auto &bytes : qdbus_cast<QList<QByteArray>>(value)) {
        const auto path = decodePath(bytes);
        if (QDir::isAbsolutePath(path))
            result.append(path);
    }
    return result;
}

QList<Disk> findDisks(const Objects &objects, const QString &owner,
                      const QList<DeviceRule> &rules) {
    QList<Disk> disks;
    for (auto it = objects.begin(); it != objects.end(); ++it) {
        if (it->contains(partitionInterface))
            continue;
        const auto block = it->value(blockInterface);
        const auto number = block.value(u"DeviceNumber"_s).toULongLong();
        const auto sysPath = sysBlock(number);
        if (sysPath.isEmpty())
            continue;
        const auto drivePath = qdbus_cast<QDBusObjectPath>(block.value(u"Drive"_s));
        auto drive = objects.value(drivePath).value(driveInterface);
        const auto usbPath = readUsbProperties(drive, sysPath);
        const auto recognized = recognizeDevice(
            drive, qdbus_cast<QList<QByteArray>>(block.value(u"Symlinks"_s)), rules);
        if (!recognized)
            continue;
        Disk disk;
        disk.guid = recognized->guid;
        disk.identitySource = recognized->source;
        disk.owner = owner;
        disk.drive = drivePath.path();
        disk.block = it.key().path();
        disk.node = decodePath(block.value(u"Device"_s).toByteArray());
        disk.seat = drive.value(u"Seat"_s).toString();
        if (disk.seat.isEmpty())
            disk.seat = u"seat0"_s;
        disk.number = number;
        disk.sysPath = sysPath;
        disk.usbSysPath = usbPath;
        disk.sequence = sysAttribute(sysPath, u"diskseq"_s).toULongLong();
        disk.canPowerOff = drive.value(u"CanPowerOff"_s).toBool();
        int candidates = 0;
        for (auto fs = objects.begin(); fs != objects.end(); ++fs) {
            const auto child = fs->value(blockInterface);
            if (!fs->contains(filesystemInterface) ||
                pathValue(child.value(u"Drive"_s)) != disk.drive)
                continue;
            disk.mounts.insert(fs.key().path(),
                               mountPoints(fs->value(filesystemInterface).value(u"MountPoints"_s)));
            if ((fs.key() == it.key() ||
                 pathValue(fs->value(partitionInterface).value(u"Table"_s)) == disk.block) &&
                child.value(u"IdType"_s).toString() == u"vfat"_s) {
                ++candidates;
                disk.filesystem = fs.key().path();
                disk.filesystemNumber = child.value(u"DeviceNumber"_s).toULongLong();
            }
        }
        if (candidates != 1)
            disk.filesystem.clear();
        disks.append(disk);
    }
    return disks;
}

QString usableMount(const Disk &disk, const QStringList &paths) {
    for (const auto &path : paths) {
        if (matchesMount(disk, path) && QFileInfo(path).isReadable())
            return path;
    }
    return {};
}

QString probeGuid(const Disk &disk, const Attachment &live, QString *error) {
    if (!activeSeat(disk) || !attachmentPresent(disk, live))
        return {};
    QString guid;
    if (disk.identitySource == IdentitySource::Scsi) {
        const auto capture = core::readSysInfoExtended(disk.node);
        guid = core::parseIdentity(capture.bytes).guid;
        *error = capture.error;
    } else {
        const auto path = mountDevice(disk, live, error);
        const MountHandle mount(path, mountId(path));
        if (mount.path().isEmpty() || !matchesMount(disk, mount.path()))
            return {};
        const auto capture = core::readDeviceFileIdentity(mount.path());
        guid = capture.identity.guid;
        *error = capture.error;
    }
    return validGuid(guid) && attachmentPresent(disk, live) ? guid : QString{};
}
} // namespace

bool Disk::sameAttachment(const Disk &other) const {
    return guid == other.guid && owner == other.owner && drive == other.drive &&
           block == other.block && number == other.number && sequence == other.sequence &&
           sysPath == other.sysPath && seat == other.seat && identitySource == other.identitySource;
}

bool activeSeat(const Disk &disk) {
    return !activeSession(disk).isEmpty();
}

bool graphicalSessionActive() {
    const auto bus = QDBusConnection::sessionBus();
    const auto root = u"/org/freedesktop/systemd1"_s;
    const auto mgr = systemd + u".Manager"_s;
    const auto target =
        pathValue(call(bus, systemd, root, mgr, u"GetUnit"_s, {u"graphical-session.target"_s})
                      .arguments()
                      .value(0));
    if (target.isEmpty() ||
        get(bus, systemd, target, systemd + u".Unit"_s, u"ActiveState"_s).toString() != u"active"_s)
        return false;
    QMap<QString, QString> vars;
    const auto values = get(bus, systemd, root, mgr, u"Environment"_s).toStringList();
    for (const auto &value : values) {
        const auto sep = value.indexOf(u'=');
        if (sep > 0)
            vars.insert(value.left(sep), value.mid(sep + 1));
    }
    const auto display = vars.value(u"WAYLAND_DISPLAY"_s);
    const auto runtime = vars.value(u"XDG_RUNTIME_DIR"_s);
    if (display.isEmpty() || (!QDir::isAbsolutePath(display) && !QDir::isAbsolutePath(runtime)))
        return false;
    const auto socket = QFile::encodeName(QDir(runtime).filePath(display));
    struct stat st{};
    return ::stat(socket.constData(), &st) == 0 && S_ISSOCK(st.st_mode) && st.st_uid == ::geteuid();
}

bool attachmentPresent(const Disk &disk, const Attachment &live) {
    struct stat st{};
    return live && live->load() && !disk.sysPath.isEmpty() && disk.sequence != 0 &&
           sysBlock(disk.number) == disk.sysPath &&
           sysAttribute(disk.sysPath, u"diskseq"_s).toULongLong() == disk.sequence &&
           ::stat(QFile::encodeName(disk.node).constData(), &st) == 0 && S_ISBLK(st.st_mode) &&
           st.st_rdev == disk.number;
}

bool matchesMount(const Disk &disk, const QString &mount) {
    struct stat st{};
    return !mount.isEmpty() && disk.filesystemNumber != 0 &&
           ::stat(QFile::encodeName(mount).constData(), &st) == 0 &&
           st.st_dev == disk.filesystemNumber;
}

quint64 mountId(const QString &path) {
    struct statx info{};
    if (path.isEmpty() ||
        ::statx(AT_FDCWD, QFile::encodeName(path).constData(), AT_STATX_DONT_SYNC, STATX_MNT_ID,
                &info) != 0 ||
        !(info.stx_mask & STATX_MNT_ID) || !(info.stx_attributes & STATX_ATTR_MOUNT_ROOT))
        return 0;
    return info.stx_mnt_id;
}

bool sameMountedFilesystem(quint64 expectedId, quint64 observedId, const QString &expectedGuid,
                           const QString &observedGuid) {
    return expectedId != 0 && expectedId == observedId && validGuid(expectedGuid) &&
           expectedGuid == observedGuid;
}

MountHandle::MountHandle(const QString &path, quint64 expectedId)
    : m_fd(::open(QFile::encodeName(path).constData(),
                  O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)) {
    if (m_fd >= 0 && (expectedId == 0 || mountId(this->path()) != expectedId)) {
        ::close(m_fd);
        m_fd = -1;
    }
}

MountHandle::~MountHandle() {
    if (m_fd >= 0)
        ::close(m_fd);
}

QString MountHandle::path() const {
    // Keep paths anchored even if the mount disappears between a check and a write.
    return m_fd < 0 ? QString() : u"/proc/self/fd/%1"_s.arg(m_fd);
}

bool MountHandle::flush() const {
    return m_fd >= 0 && ::syncfs(m_fd) == 0;
}

QString mountDevice(const Disk &disk, const Attachment &live, QString *error) {
    if (disk.filesystem.isEmpty() || !attachmentPresent(disk, live) || !activeSeat(disk) ||
        !attachmentPresent(disk, live)) {
        *error = u"Device is not available to the active seat"_s;
        return {};
    }
    const auto bus = QDBusConnection::systemBus();
    const auto currentMount = [&] {
        return usableMount(disk, mountPoints(get(bus, disk.owner, disk.filesystem,
                                                 filesystemInterface, u"MountPoints"_s)));
    };
    auto path = currentMount();
    if (!path.isEmpty())
        return path;
    if (!attachmentPresent(disk, live) || !activeSeat(disk)) {
        *error = u"Device or active seat changed before mounting"_s;
        return {};
    }
    const auto reply =
        call(bus, disk.owner, disk.filesystem, filesystemInterface, u"Mount"_s, {noPrompt}, 30000);
    path = usableMount(disk, {reply.arguments().value(0).toString()});
    if (path.isEmpty())
        path = currentMount(); // Includes a concurrent desktop automount.
    if (path.isEmpty())
        *error = core::deviceFailure(reply.errorName().contains(u"NotAuthorized")
                                         ? core::DeviceFailure::PermissionDenied
                                         : core::DeviceFailure::MountNotReady,
                                     reply.errorMessage(), disk.node);
    return path;
}

EjectResult ejectDevice(const Disk &disk, const Attachment &live, const ReportEject &report) {
    const auto bus = QDBusConnection::systemBus();
    uint done = 0;
    for (auto fs = disk.mounts.cbegin(); fs != disk.mounts.cend(); ++fs) {
        if (report)
            report(done++, uint(disk.mounts.size()), fs.key().section(u'/', -1), false);
        if (!attachmentPresent(disk, live) || !activeSeat(disk))
            return {{u"NotConnected"_s, u"Device or active seat changed before unmount"_s}, {}};
        const auto current = get(bus, disk.owner, fs.key(), filesystemInterface, u"MountPoints"_s);
        if (!current.isValid())
            return {{u"Failed"_s, u"Cannot check mount points before eject"_s}, {}};
        if (mountPoints(current).isEmpty())
            continue;
        const auto reply =
            call(bus, disk.owner, fs.key(), filesystemInterface, u"Unmount"_s, {noPrompt}, 30000);
        const auto remaining =
            get(bus, disk.owner, fs.key(), filesystemInterface, u"MountPoints"_s);
        const auto result = reply.type() == QDBusMessage::ReplyMessage
                                ? Result{}
                                : deviceFailureResult(reply.errorMessage(),
                                                      core::DeviceFailure::EjectFailed, disk.node);
        if (!remaining.isValid())
            return {result.ok()
                        ? Result{u"Failed"_s, u"Cannot confirm the filesystem is unmounted"_s}
                        : result,
                    {}};
        if (!mountPoints(remaining).isEmpty())
            return {result.ok() ? Result{u"Failed"_s, u"The filesystem is still mounted"_s}
                                : result,
                    EjectOutcome::StillMounted};
        if (!result.ok())
            return {result, {}};
    }
    if (!disk.canPowerOff)
        return {{u"Failed"_s, u"Unmounted, but the drive does not support power off"_s},
                EjectOutcome::Unmounted};
    if (!attachmentPresent(disk, live) || !activeSeat(disk))
        return {{u"NotConnected"_s, u"Device or active seat changed before power off"_s},
                EjectOutcome::Unmounted};
    if (report)
        report(0, 0, {}, true);
    const auto reply =
        call(bus, disk.owner, disk.drive, driveInterface, u"PowerOff"_s, {noPrompt}, 30000);
    return reply.type() == QDBusMessage::ReplyMessage
               ? EjectResult{{}, EjectOutcome::PoweredOff}
               : EjectResult{deviceFailureResult(reply.errorMessage(),
                                                 core::DeviceFailure::PowerOffFailed, disk.node),
                             EjectOutcome::Unmounted};
}

QString activationFailure(const QString &guid, const QDBusMessage &reply) {
    if (reply.type() != QDBusMessage::ErrorMessage)
        return {};
    return u"Cannot open iPut for %1: %2: %3"_s.arg(guid, reply.errorName(), reply.errorMessage());
}

void activateApp(const QString &guid, QObject *context) {
    const auto request = method(QString::fromLatin1(dbus::App), QString::fromLatin1(dbus::AppPath),
                                u"org.freedesktop.Application"_s, u"ActivateAction"_s,
                                {u"show-device"_s, QVariantList{guid}, QVariantMap{}});
    auto *pending =
        new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(request), context);
    const auto finished = [guid, pending] {
        const auto failure = activationFailure(guid, pending->reply());
        pending->deleteLater();
        if (!failure.isEmpty())
            qWarning().noquote() << failure;
    };
    if (pending->isFinished())
        QTimer::singleShot(0, pending, finished);
    else
        QObject::connect(pending, &QDBusPendingCallWatcher::finished, pending, finished);
}

UdisksWatcher::UdisksWatcher(QObject *parent, const QDBusConnection &bus)
    : QObject(parent), m_bus(bus) {
    m_timer.setSingleShot(true);
    m_timer.setInterval(25);
    connect(&m_timer, &QTimer::timeout, this, &UdisksWatcher::snapshot);
}

UdisksWatcher::~UdisksWatcher() {
    discardProbes();
}

bool UdisksWatcher::start() {
    m_rules = loadDeviceRules(u"/etc/iput/devices.d"_s);
    qDBusRegisterMetaType<Interfaces>();
    qDBusRegisterMetaType<Objects>();
    qDBusRegisterMetaType<QList<QByteArray>>();
    auto *owner =
        new QDBusServiceWatcher(udisks, m_bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(owner, &QDBusServiceWatcher::serviceOwnerChanged, this, &UdisksWatcher::ownerChanged);
    const auto ok =
        m_bus.connect(udisks, manager, objectManager, u"InterfacesAdded"_s, this,
                      SLOT(added(QDBusMessage))) &&
        m_bus.connect(udisks, manager, objectManager, u"InterfacesRemoved"_s, this,
                      SLOT(removed(QDBusMessage))) &&
        m_bus.connect(udisks, {}, properties, u"PropertiesChanged"_s, this,
                      SLOT(propertiesChanged(QDBusMessage))) &&
        m_bus.connect(login, {}, properties, u"PropertiesChanged"_s, this, SLOT(sessionEvent())) &&
        m_bus.connect(login, {}, login + u".Manager"_s, u"SessionNew"_s, this,
                      SLOT(sessionEvent()));
    refresh();
    return ok;
}

void UdisksWatcher::added(const QDBusMessage &) {
    refresh();
}

void UdisksWatcher::removed(const QDBusMessage &message) {
    const auto args = message.arguments();
    const auto names = args.value(1).toStringList();
    if (names.contains(blockInterface) || names.contains(driveInterface) ||
        names.contains(filesystemInterface)) {
        const auto path = pathValue(args.value(0));
        if (!path.isEmpty())
            discardProbes(path);
        emit invalidated(path);
    }
    refresh();
}

void UdisksWatcher::propertiesChanged(const QDBusMessage &) {
    refresh();
}

void UdisksWatcher::sessionEvent() {
    bool retry = false;
    for (auto it = m_probes.begin(); it != m_probes.end();) {
        if (!it->done || !it->guid.isEmpty()) {
            ++it;
            continue;
        }
        it->live->store(false);
        it = m_probes.erase(it);
        retry = true;
    }
    if (retry)
        refresh();
    emit sessionChanged();
}

void UdisksWatcher::ownerChanged() {
    ++m_generation;
    discardProbes();
    setAvailable(false);
    emit inventory({});
    refresh();
}

void UdisksWatcher::discardProbes(const QString &path) {
    for (auto it = m_probes.begin(); it != m_probes.end();) {
        if (path.isEmpty() || it->disk.block == path || it->disk.drive == path ||
            it->disk.filesystem == path) {
            it->live->store(false);
            it = m_probes.erase(it);
        } else {
            ++it;
        }
    }
}

void UdisksWatcher::probe(const Disk &disk, const Attachment &live) {
    if (!m_probeWorker)
        m_probeWorker = std::make_unique<Worker>();
    const auto guid = std::make_shared<QString>();
    m_probeWorker->submit(
        this,
        [disk, live, guid](const auto &, const auto &) {
            WorkResult out;
            *guid = probeGuid(disk, live, &out.result.message);
            return out;
        },
        [this, key = disk.block, live, guid](const WorkResult &out) {
            auto it = m_probes.find(key);
            if (it == m_probes.end() || it->live != live)
                return;
            it->done = true;
            it->guid = *guid;
            if (guid->isEmpty() && !out.result.message.isEmpty())
                qWarning().noquote() << "Cannot identify configured iPod:" << out.result.message;
            refresh();
        },
        std::make_shared<std::atomic_bool>(false));
}

void UdisksWatcher::identifyDisks(QList<Disk> disks) {
    QList<Disk> identified;
    QSet<QString> seen;
    for (auto &disk : disks) {
        if (!disk.guid.isEmpty()) {
            identified.append(disk);
            continue;
        }
        seen.insert(disk.block);
        auto it = m_probes.find(disk.block);
        if (it != m_probes.end() &&
            (!it->disk.sameAttachment(disk) || it->disk.filesystem != disk.filesystem ||
             it->disk.filesystemNumber != disk.filesystemNumber)) {
            it->live->store(false);
            it = m_probes.erase(it);
            it = m_probes.end();
        }
        if (it == m_probes.end()) {
            const auto live = std::make_shared<std::atomic_bool>(true);
            m_probes.insert(disk.block, {disk, live, {}, false});
            if (!disk.filesystem.isEmpty())
                probe(disk, live);
        } else if (!it->guid.isEmpty() && attachmentPresent(disk, it->live)) {
            disk.guid = it->guid;
            identified.append(disk);
        }
    }
    for (auto it = m_probes.begin(); it != m_probes.end();) {
        if (!seen.contains(it.key())) {
            it->live->store(false);
            it = m_probes.erase(it);
        } else {
            ++it;
        }
    }
    emit inventory(identified);
}

void UdisksWatcher::refresh() {
    m_dirty = true;
    if (!m_pending && !m_timer.isActive())
        m_timer.start();
}

bool UdisksWatcher::discovering() const {
    return m_pending || m_dirty ||
           std::any_of(m_probes.cbegin(), m_probes.cend(),
                       [](const Probe &p) { return !p.done && !p.disk.filesystem.isEmpty(); });
}

void UdisksWatcher::setAvailable(bool available) {
    if (m_available == available)
        return;
    m_available = available;
    emit availability(available);
}

void UdisksWatcher::snapshot() {
    m_dirty = false;
    m_pending = true;
    const auto generation = m_generation;
    const auto bus = u"org.freedesktop.DBus"_s;
    const auto request = method(bus, u"/org/freedesktop/DBus"_s, bus, u"GetNameOwner"_s, {udisks});
    watchCall(request, [this, generation](const QDBusMessage &reply) {
        if (generation != m_generation || m_dirty) {
            finishSnapshot(generation, {}, reply);
        } else if (reply.type() == QDBusMessage::ReplyMessage &&
                   reply.arguments().value(0).toString().startsWith(u':')) {
            readSnapshot(generation, reply.arguments().first().toString());
        } else if (reply.errorName() == u"org.freedesktop.DBus.Error.NameHasNoOwner") {
            // A harmless well-known-name request can activate UDisks. The owner
            // change schedules a new snapshot; do not trust this reply as inventory.
            readSnapshot(generation, {});
        } else {
            finishSnapshot(generation, {}, reply);
        }
    });
}

void UdisksWatcher::readSnapshot(quint64 generation, const QString &owner) {
    const auto request =
        method(owner.isEmpty() ? udisks : owner, manager, objectManager, u"GetManagedObjects"_s);
    watchCall(request, [this, generation, owner](const QDBusMessage &reply) {
        finishSnapshot(generation, owner, reply);
    });
}

void UdisksWatcher::finishSnapshot(quint64 generation, const QString &owner,
                                   const QDBusMessage &reply) {
    m_pending = false;
    if (generation == m_generation && !m_dirty) {
        const bool available = !owner.isEmpty() && reply.type() == QDBusMessage::ReplyMessage &&
                               reply.signature() == u"a{oa{sa{sv}}}";
        if (!available)
            discardProbes();
        setAvailable(available);
        if (available)
            identifyDisks(
                findDisks(qdbus_cast<Objects>(reply.arguments().first()), owner, m_rules));
    }
    if (m_dirty)
        refresh();
    else if (!discovering())
        emit settled();
}

void UdisksWatcher::watchCall(const QDBusMessage &request,
                              std::function<void(QDBusMessage)> handle) {
    auto *pending = new QDBusPendingCallWatcher(m_bus.asyncCall(request, 4000), this);
    const auto finished = [pending, handle = std::move(handle)] {
        const auto reply = pending->reply();
        pending->deleteLater();
        handle(reply);
    };
    if (pending->isFinished())
        QTimer::singleShot(0, pending, finished);
    else
        connect(pending, &QDBusPendingCallWatcher::finished, this, finished);
}

} // namespace iput::daemon
