// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-session.h"
#include "chooser-bridge.h"

#include <QQmlEngine>
#include <QTimer>
#include <algorithm>
#include <utility>

using namespace Qt::StringLiterals;
using namespace IPut::Client;

namespace {
AppSession *instance = nullptr;
enum NoticeRole {
    NoticeId = Qt::UserRole + 1,
    NoticeMessage,
    NoticeLabel,
    NoticeText,
    NoticeCount,
    NoticePersistent,
    NoticeAction,
    NoticeJob,
    NoticeProblemCode
};
enum DeviceRole { Handle = Qt::UserRole + 1, Name, Status, ObjectPath };

QString noticeText(const Notice &notice) {
    auto text = notice.label.isEmpty() || !notice.persistent
                    ? notice.message
                    : notice.label + u": "_s + notice.message;
    return notice.count > 1 ? text + u" (%1 times)"_s.arg(notice.count) : text;
}

QString operationLabel(const QString &kind) {
    if (kind == u"backup"_s || kind == u"prepare"_s)
        return u"Prepare iPod"_s;
    if (kind == u"sync"_s)
        return u"Sync"_s;
    if (kind == u"scan"_s)
        return u"Scan"_s;
    return u"iPut"_s;
}
} // namespace

NoticeModel::NoticeModel(QObject *parent)
    : QAbstractListModel(parent), m_schedule([this](int ms, std::function<void()> done) {
          QTimer::singleShot(ms, this, std::move(done));
      }) {}

const Notice *NoticeModel::notice(quint64 id) const {
    for (const auto &entry : m_center.notices()) {
        if (entry.id == id)
            return &entry;
    }
    return nullptr;
}

void NoticeModel::scheduleDismiss(quint64 id) {
    const auto &notices = m_center.notices();
    const auto notice = std::find_if(notices.cbegin(), notices.cend(),
                                     [id](const auto &entry) { return entry.id == id; });
    if (notice == notices.cend() || notice->persistent) {
        m_dismissals.remove(id);
        return;
    }
    // A repeat restarts the countdown; only the latest one dismisses.
    const auto token = ++m_nextDismissal;
    m_dismissals.insert(id, token);
    m_schedule(IPut::Client::successNoticeMs, [this, id, token] {
        if (m_dismissals.value(id) == token)
            dismiss(id);
    });
}

int NoticeModel::count() const {
    return rowCount();
}
int NoticeModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_center.notices().size());
}

QVariant NoticeModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= count())
        return {};
    const auto &notice = m_center.notices().at(index.row());
    if (role == NoticeId)
        return QVariant::fromValue(notice.id);
    switch (role) {
    case NoticeMessage:
        return noticeText(notice);
    case NoticeLabel:
        return notice.label;
    case NoticeText:
        return notice.message;
    case NoticeCount:
        return notice.count;
    case NoticePersistent:
        return notice.persistent;
    case NoticeAction:
        return notice.action;
    case NoticeJob:
        return notice.jobPath;
    case NoticeProblemCode:
        return notice.problemCode;
    default:
        return {};
    }
}

QHash<int, QByteArray> NoticeModel::roleNames() const {
    return {
        {NoticeId, "noticeId"},   {NoticeMessage, "message"}, {NoticeLabel, "label"},
        {NoticeText, "text"},     {NoticeCount, "count"},     {NoticePersistent, "persistent"},
        {NoticeAction, "action"}, {NoticeJob, "jobPath"},     {NoticeProblemCode, "problemCode"}};
}

void NoticeModel::collect(const OperationOutcome &outcome, const NoticeSource &source,
                          const QString &owner) {
    const auto before = count();
    beginResetModel();
    const auto touched = m_center.collect(outcome, source, owner);
    endResetModel();
    if (touched)
        scheduleDismiss(*touched);
    if (before != count())
        emit changed();
}

void NoticeModel::collectDevice(const OperationOutcome &outcome, NoticeSource source,
                                const QString &owner, const QString &name, bool visible,
                                bool attached) {
    const bool headerOutcome = source.jobKind == u"eject" || source.jobKind == u"prepare" ||
                               source.jobKind == u"backup" || source.jobKind == u"sync";
    if (!attached && (headerOutcome || source.jobKind == u"restore")) {
        // A visible successful eject is already shown by the header. A completion
        // elsewhere is still useful, but no error outlives its attachment.
        if (outcome.state != u"done" || outcome.skippedCount)
            return;
        if (source.jobKind == u"eject")
            clearDevice(source.subject);
    }
    auto presented = outcome;
    if (headerOutcome) {
        source.label = source.jobKind == u"eject"  ? u"Eject"_s
                       : source.jobKind == u"sync" ? u"Sync"_s
                                                   : u"Prepare iPod"_s;
        source.announceSuccess = !visible;
        if (outcome.state == u"done" && !outcome.skippedCount) {
            if (!outcome.jobPath.isEmpty()) {
                auto &seen = m_visibleDeviceJobs[owner];
                if (!visible && seen.contains(outcome.jobPath))
                    return;
                if (visible)
                    seen.insert(outcome.jobPath);
            }
            presented.message = source.jobKind == u"eject"  ? name + u" is safe to unplug."_s
                                : source.jobKind == u"sync" ? name + u" synced."_s
                                                            : name + u" is ready."_s;
        }
    }
    collect(presented, source, owner);
}

void NoticeModel::clearDevice(const QString &path) {
    if (path.isEmpty() || std::none_of(m_center.notices().cbegin(), m_center.notices().cend(),
                                       [&](const auto &notice) { return notice.subject == path; }))
        return;
    const auto before = count();
    beginResetModel();
    for (const auto &notice : m_center.notices()) {
        if (notice.subject == path)
            m_dismissals.remove(notice.id);
    }
    m_center.clearSubject(path);
    endResetModel();
    if (before != count())
        emit changed();
}

void NoticeModel::dismiss(quint64 id) {
    const auto &notices = m_center.notices();
    for (int row = 0; row < count(); ++row) {
        if (notices.at(row).id != id)
            continue;
        beginRemoveRows({}, row, row);
        m_dismissals.remove(id);
        m_center.dismiss(id);
        endRemoveRows();
        emit changed();
        return;
    }
}

void NoticeModel::collectSettingsProblem(const QString &text) {
    if (text.isEmpty())
        return;
    const auto before = count();
    beginResetModel();
    m_center.collectSettingsProblem(text);
    endResetModel();
    if (before != count())
        emit changed();
}

void NoticeModel::observeDeviceStates(const QMap<QString, QVariantMap> &devices) {
    beginResetModel();
    const auto added = m_center.observeDeviceStates(devices);
    endResetModel();
    for (auto id : added)
        scheduleDismiss(id);
    emit changed();
}

DeviceListModel::DeviceListModel(AppSession &session) : m_session(session) {}

int DeviceListModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_handles.size());
}

QVariant DeviceListModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= rowCount())
        return {};
    const auto *device = m_handles.at(index.row());
    switch (role) {
    case Handle:
        return QVariant::fromValue(m_handles.at(index.row()));
    case Name:
        return device->sidebarName();
    case Status:
        return device->sidebarStatus();
    case ObjectPath:
        return device->objectPath();
    default:
        return {};
    }
}

QHash<int, QByteArray> DeviceListModel::roleNames() const {
    return {{Handle, "handle"},
            {Name, "deviceName"},
            {Status, "deviceStatus"},
            {ObjectPath, "devicePath"}};
}

QStringList DeviceListModel::paths() const {
    QStringList paths;
    for (const auto *device : m_handles)
        paths.append(device->objectPath());
    return paths;
}

QVariantList DeviceListModel::choices() const {
    QVariantList options;
    for (const auto &device : m_choices)
        options.append(QVariantMap{{u"label"_s, device.label},
                                   {u"enabled"_s, device.enabled},
                                   {u"device"_s, QVariant::fromValue(deviceAt(device.path))}});
    return options;
}

int DeviceListModel::choiceIndex(const QString &path) const {
    return deviceChoiceIndex(m_choices, path);
}

QString DeviceListModel::choicePath(int index) const {
    return deviceChoicePath(m_choices, index);
}

DeviceHandle *DeviceListModel::deviceAt(const QString &path) const {
    for (auto *device : m_handles)
        if (device->objectPath() == path)
            return device;
    return nullptr;
}

DeviceHandle *DeviceListModel::selected(const QString &guid) const {
    for (auto *device : m_handles)
        if (device->guid() == guid)
            return device;
    return m_handles.isEmpty() ? nullptr : m_handles.first();
}

DeviceHandle *DeviceListModel::firstProgressDevice() const {
    for (auto *device : m_handles)
        if (device->showBackgroundProgress())
            return device;
    return nullptr;
}

void DeviceListModel::update(const Snapshot &snapshot, bool reset) {
    const auto order = stableDeviceOrder(reset ? QStringList() : paths(), snapshot.devices.keys());
    bool pathsChanged = false;
    for (int row = rowCount() - 1; row >= 0; --row) {
        auto *device = m_handles.at(row);
        if (!reset && snapshot.devices.contains(device->objectPath()))
            continue;
        beginRemoveRows({}, row, row);
        m_handles.removeAt(row);
        device->retire();
        device->deleteLater();
        endRemoveRows();
        pathsChanged = true;
    }
    for (const auto &path : order) {
        const auto &values = snapshot.devices[path];
        const auto job = snapshot.jobs.value(values.value("ActiveJob").toString());
        if (auto *device = deviceAt(path)) {
            device->update(values, job);
            const auto row = index(m_handles.indexOf(device));
            emit dataChanged(row, row, {Name, Status});
        } else {
            device = new DeviceHandle(m_session, path, ++m_nextIncarnation);
            device->update(values, job);
            const auto row = rowCount();
            beginInsertRows({}, row, row);
            m_handles.append(device);
            endInsertRows();
            pathsChanged = true;
        }
    }
    if (pathsChanged)
        emit changed();
    QList<DeviceChoice> options;
    for (const auto *device : m_handles)
        options.append({device->objectPath(), device->name(), device->ready()});
    if (m_choices != options) {
        m_choices = std::move(options);
        emit choicesChanged();
    }
}

StatusModel::StatusModel(AppSession &session) : m_session(session) {
    connect(&session, &AppSession::changed, this, &StatusModel::changed);
}

void StatusModel::setPageDevice(DeviceHandle *device) {
    if (m_pageDevice == device)
        return;
    m_pageDevice = device;
    emit changed();
}

DeviceHandle *StatusModel::progressDevice() const {
    if (m_pageDevice && m_pageDevice->showBackgroundProgress())
        return m_pageDevice;
    return m_session.devices()->firstProgressDevice();
}

QVariantMap StatusModel::libraryScan() const {
    return m_session.libraryScan();
}
bool StatusModel::running() const {
    return progressDevice() || !libraryScan().isEmpty();
}

QString StatusModel::text() const {
    if (const auto *device = progressDevice()) {
        const auto prefix = device == m_pageDevice ? QString() : device->name() + u": "_s;
        const auto text = device->backgroundText();
        return prefix + (text.isEmpty() ? u"Scanning library..."_s : text);
    }
    const auto text = libraryScan().value("ProgressText").toString();
    return text.isEmpty() ? u"Scanning library..."_s : text;
}

double StatusModel::fraction() const {
    if (const auto *device = progressDevice())
        return device->backgroundProgress();
    return libraryScan().value("Progress", -1.0).toDouble();
}

QString StatusModel::unplugWarning() const {
    const auto *device = progressDevice();
    return device ? device->unplugWarning() : QString();
}

QString StatusModel::backupHint() const {
    const auto *device = progressDevice();
    return device && device->showBackupHint() ? u"Safe to finish setup while this runs"_s
                                              : QString();
}

AppSession::AppSession(ServiceConnection &service, QDBusConnection portalBus)
    : m_service(service), m_rootSettings(service), m_devices(*this), m_status(*this),
      m_chooser(std::make_unique<ChooserBridge>(*this, std::move(portalBus))) {
    Q_ASSERT(!instance);
    instance = this;
    connect(&service, &ServiceConnection::changed, this, &AppSession::update);
    connect(&service, &ServiceConnection::libraryChanged, this,
            [this] { emit listsInvalidated({}); });
    connect(&service, &ServiceConnection::stagingChanged, this, &AppSession::listsInvalidated);
    connect(&service, &ServiceConnection::operationFinished, this, &AppSession::operationFinished);
    connect(&m_rootSettings, &SettingsWriter::notice, this,
            [this](const QString &message) { notify(u"App icon"_s, message); });
    connect(this, &AppSession::startupInputsChanged, this, &AppSession::loadedChanged);
    update();
}

AppSession::~AppSession() {
    instance = nullptr;
}

AppSession *AppSession::create(QQmlEngine *, QJSEngine *) {
    Q_ASSERT(instance);
    QQmlEngine::setObjectOwnership(instance, QQmlEngine::CppOwnership);
    return instance;
}

AppSession &AppSession::current() {
    Q_ASSERT(instance);
    return *instance;
}

bool AppSession::ready() const {
    // Page readiness does not depend on reading the properties of a job that
    // has just entered the inventory. It must not retire device/page state.
    const auto &root = m_service.snapshot().root;
    return available() && root.value("ApiVersion").toUInt() == 1 && root.contains("Devices");
}
bool AppSession::available() const {
    return !m_service.owner().isEmpty();
}
QString AppSession::error() const {
    return m_service.errorName();
}

bool AppSession::loaded() const {
    return ready() && m_foldersLoaded &&
           (m_devices.rowCount() == 0 ? m_nullPageVisible : m_selectedPageLoaded);
}

QString AppSession::librarySummary() const {
    return ready() ? m_service.snapshot().root.value("LibrarySummary").toString() : QString();
}

QString AppSession::appIconStyle() const {
    return ready() ? m_service.snapshot().root.value("AppIconStyle").toString() : QString();
}

bool AppSession::appSettingsReady() const {
    return m_rootSettings.ready() && !appIconStyle().isEmpty();
}

QVariantMap AppSession::libraryScan() const {
    if (!ready())
        return {};
    const auto &snapshot = m_service.snapshot();
    for (const auto &path : snapshot.root.value("Jobs").toStringList()) {
        const auto job = snapshot.jobs.value(path);
        if (job.value("Kind") == u"scan"_s && job.value("Device") == u"/"_s &&
            job.value("State") == u"running"_s)
            return job;
    }
    return {};
}

DeviceHandle *AppSession::deviceAt(const QString &path) const {
    return m_devices.deviceAt(path);
}

QVariantList AppSession::noticeFiles(quint64 noticeId) const {
    const auto *notice = m_notices.notice(noticeId);
    if (!notice || !ready())
        return {};
    const auto &snapshot = m_service.snapshot();
    auto problems = snapshot.root.value("LibraryProblems").toList();
    for (const auto &device : snapshot.devices)
        problems.append(device.value("Problems").toList());
    return noticeProblemRows(*notice, problems);
}

void AppSession::showNoticeDevice(quint64 noticeId) {
    if (const auto *notice = m_notices.notice(noticeId);
        notice && notice->action == u"show-device") {
        if (const auto *device = deviceAt(notice->subject))
            m_chooser->requestDevice(device->guid());
    }
}

DeviceHandle *AppSession::selectedDevice(const QString &guid) const {
    return m_devices.selected(guid);
}

void AppSession::advanceGeneration() {
    ++m_generation;
    emit generationChanged();
}

void AppSession::reconnect() {
    advanceGeneration();
    m_service.refresh();
}

void AppSession::setAppIconStyle(const QString &style) {
    if (const auto patch = appIconPatch(style); appSettingsReady() && !patch.isEmpty())
        m_rootSettings.enqueue(patch);
}

void AppSession::notify(const QString &label, const QString &message) {
    m_notices.collect({{}, u"failed"_s, {}, message}, {label}, m_owner);
}

void AppSession::addFolder(const QString &path, const QString &kind) {
    if (ready())
        watchIntent(m_service.addLibraryFolder(path, kind), u"Add library folder"_s, path);
}

void AppSession::removeFolder(const QString &path) {
    if (ready())
        watchIntent(m_service.removeLibraryFolder(path), u"Remove library folder"_s, path);
}

void AppSession::changeFolderKind(const QString &path, const QString &kind) {
    if (ready())
        watchIntent(m_service.addLibraryFolder(path, kind), u"Change folder kind"_s, path);
}

void AppSession::watchIntent(quint64 id, const QString &label, const QString &target) {
    m_intents.insert(id, {label, target});
}

void AppSession::operationFinished(quint64 id, const OperationOutcome &outcome,
                                   const QString &owner) {
    const auto job = m_service.snapshot().jobs.value(outcome.jobPath);
    const auto kind = job.value("Kind").toString();
    if (id != 0 && !m_intents.contains(id))
        return;
    const auto intent =
        id == 0 ? Intent{operationLabel(kind), job.value("Device").toString()} : m_intents.take(id);
    if (IPut::Client::offersFirstSyncChoice(outcome)) {
        if (auto *device = deviceAt(intent.target))
            device->offerFirstSync();
        return;
    }
    NoticeSource source{intent.label, intent.target, kind, id != 0};
    if (auto *device = deviceAt(intent.target)) {
        source.failureHasDeviceProblem =
            outcome.state == u"failed" && outcome.skippedCount == 0 &&
            outcome.errorCode != u"Cancelled" &&
            (kind == u"prepare" || kind == u"backup" || kind == u"sync" || kind == u"restore");
        const auto values = m_service.snapshot().devices.value(intent.target);
        for (const auto &problem : values.value("Problems").toList()) {
            if (problem.toMap().value("code").toString() == outcome.errorCode)
                source.failureHasDeviceProblem = true;
        }
        const auto state = values.value("State").toString();
        m_notices.collectDevice(outcome, source, owner, device->name(),
                                m_devicePageVisible && m_status.pageDevice() == device,
                                state != u"disconnected" && state != u"safe-to-unplug");
    } else {
        m_notices.collect(outcome, source, owner);
    }
    if (!m_service.owner().isEmpty()) {
        m_service.refresh();
        emit listsInvalidated(QString());
    } else if (outcome.state == unknownJobResult().state) {
        m_reactivate = true;
    }
}

void AppSession::update() {
    const bool switched = m_owner != m_service.owner();
    if (switched) {
        m_owner = m_service.owner();
        advanceGeneration();
    }
    m_devices.update(ready() ? m_service.snapshot() : Snapshot{}, switched);
    QSet<QString> attached;
    for (const auto &path : m_devices.paths()) {
        const auto state = m_service.snapshot().devices.value(path).value("State").toString();
        if (state != u"disconnected" && state != u"safe-to-unplug")
            attached.insert(path);
    }
    for (const auto &path : m_noticeDevices - attached)
        m_notices.clearDevice(path);
    m_noticeDevices = attached;
    m_notices.observeDeviceStates(ready() ? m_service.snapshot().devices
                                          : QMap<QString, QVariantMap>{});
    if (ready())
        m_notices.collectSettingsProblem(
            m_service.snapshot().root.value("SettingsProblem").toString());
    const auto revision = m_service.settingsRevision();
    if (m_settingsRevision != revision) {
        m_settingsRevision = revision;
        emit foldersInvalidated();
    }
    if (std::exchange(m_reactivate, false) && m_owner.isEmpty()) {
        QTimer::singleShot(0, this, [this] {
            if (!available())
                reconnect();
        });
    }
    emit changed();
    emit loadedChanged();
}
