// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-session.h"
#include "chooser-bridge.h"
#include "browser-model.h"

#include <QQmlEngine>
#include <QJsonDocument>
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
    NoticeProblemCode,
    NoticeEntry
};
enum DeviceRole { Handle = Qt::UserRole + 1, Name, Status, ObjectPath };

QString noticeText(const Notice &notice) {
    auto text = notice.label.isEmpty() || !notice.persistent
                    ? notice.message
                    : notice.label + u": "_s + notice.message;
    return notice.count > 1 ? text + u" (%1 times)"_s.arg(notice.count) : text;
}

QString operationLabel(const QString &kind) {
    if (kind == u"setup"_s)
        return u"Set up iPod"_s;
    if (kind == u"backup"_s || kind == u"prepare"_s)
        return u"Prepare iPod"_s;
    if (kind == u"sync"_s)
        return u"Sync"_s;
    if (kind == u"scan"_s)
        return u"Scan"_s;
    if (kind == u"restore"_s)
        return u"Restore iPod"_s;
    if (kind == u"stage"_s)
        return u"Add to iPod"_s;
    if (kind == u"unstage"_s)
        return u"Remove from iPod"_s;
    if (kind == u"save-to-library"_s)
        return u"Save to Library"_s;
    if (kind == u"cleanup"_s)
        return u"Clean up"_s;
    if (kind == u"edit"_s)
        return u"Edit item"_s;
    if (kind == u"eject"_s)
        return u"Eject"_s;
    return u"iPut"_s;
}
} // namespace

NoticeModel::NoticeModel(QObject *parent)
    : QAbstractListModel(parent), m_schedule([this](int ms, std::function<void()> done) {
          QTimer::singleShot(ms, this, std::move(done));
      }) {
    m_elapsed.start();
    m_clock = [this] { return m_elapsed.elapsed(); };
}

const Notice *NoticeModel::notice(quint64 id) const {
    for (const auto &entry : m_center.notices()) {
        if (entry.id == id)
            return &entry;
    }
    return nullptr;
}

void NoticeModel::scheduleDismiss(quint64 id) {
    m_dismissals.remove(id);
    m_countdowns.remove(id);
    if (const auto *entry = notice(id); entry && !entry->persistent)
        m_countdowns.insert(id, {IPut::Client::successNoticeMs});
    updateTimers();
}

void NoticeModel::updateTimers() {
    const bool paused = !m_windowActive || m_interacting || m_expanded || !undoMessage().isEmpty();
    const auto now = m_clock();
    for (auto it = m_countdowns.begin(); it != m_countdowns.end(); ++it) {
        auto &timer = it.value();
        const auto id = it.key();
        if (paused && timer.running) {
            timer.remaining = qMax<qint64>(0, timer.remaining - (now - timer.started));
            timer.running = false;
            m_dismissals.remove(id);
        } else if (!paused && !timer.running) {
            timer.started = now;
            timer.running = true;
            const auto token = ++m_nextDismissal;
            m_dismissals.insert(id, token);
            m_schedule(int(timer.remaining), [this, id, token] {
                if (m_dismissals.value(id) == token)
                    dismiss(id);
            });
        }
    }
}

QVariantMap NoticeModel::describe(const Notice &entry) const {
    const QString icon = entry.action == u"set-clock"        ? u"clock"_s
                         : entry.severity == Notice::Error   ? u"alert-circle"_s
                         : entry.severity == Notice::Partial ? u"notice-alert-triangle"_s
                         : entry.severity == Notice::Info    ? u"info-circle"_s
                                                             : u"notice-circle-check"_s;
    return {{"noticeId", QVariant::fromValue(entry.id)},
            {"text", entry.message},
            {"detail", entry.label},
            {"occurrences", entry.count},
            {"severity", int(entry.severity)},
            {"icon", icon},
            {"action", entry.action},
            {"actionText", entry.action == u"set-clock"     ? u"Set to this computer's time"_s
                           : entry.action == u"show-device" ? u"Show iPod"_s
                           : entry.skippedCount == 1
                               ? u"Show 1 skipped file"_s
                               : u"Show %1 skipped files"_s.arg(entry.skippedCount)},
            {"dismissText", u"Dismiss: "_s + entry.message}};
}

QVariantMap NoticeModel::current() const {
    if (m_interacting && !m_heldCurrent.isEmpty() &&
        notice(m_heldCurrent.value("noticeId").toULongLong()))
        return m_heldCurrent;
    const auto *entry = m_rows.isEmpty() ? nullptr : notice(m_rows.first());
    return entry ? describe(*entry) : QVariantMap{};
}

void NoticeModel::syncRows() {
    for (int row = int(m_rows.size()) - 1; row >= 0; --row) {
        if (notice(m_rows.at(row)))
            continue;
        beginRemoveRows({}, row, row);
        m_countdowns.remove(m_rows.at(row));
        m_dismissals.remove(m_rows.at(row));
        m_recency.remove(m_rows.at(row));
        m_rows.removeAt(row);
        endRemoveRows();
    }
    const bool holdArrivals = (m_interacting || m_expanded) && !m_rows.isEmpty();
    for (const auto &entry : m_center.notices()) {
        // Arrivals wait until inspection ends, so existing targets do not move.
        if (m_rows.contains(entry.id) || holdArrivals)
            continue;
        if (!m_recency.contains(entry.id))
            m_recency[entry.id] = ++m_sequence;
        const int row = int(m_rows.size());
        beginInsertRows({}, row, row);
        m_rows.append(entry.id);
        endInsertRows();
    }
    if (!m_interacting && !m_expanded) {
        auto ordered = m_rows;
        std::sort(ordered.begin(), ordered.end(), [this](quint64 a, quint64 b) {
            const auto *one = notice(a), *two = notice(b);
            return one->severity != two->severity ? one->severity > two->severity
                                                  : m_recency.value(a) > m_recency.value(b);
        });
        for (int to = 0; to < ordered.size(); ++to) {
            const int from = int(m_rows.indexOf(ordered.at(to)));
            if (from == to)
                continue;
            beginMoveRows({}, from, from, {}, to);
            m_rows.move(from, to);
            endMoveRows();
        }
    }
    if (m_rows.isEmpty()) {
        m_expanded = false;
        if (m_undoSource)
            m_undoSource->setUndoPaused(false);
    }
    if (!m_rows.isEmpty())
        emit dataChanged(index(0), index(count() - 1));
    updateTimers();
    emit changed();
}

void NoticeModel::setExpanded(bool value) {
    if (m_expanded == value || (value && !count()))
        return;
    m_expanded = value;
    if (m_undoSource)
        m_undoSource->setUndoPaused(value);
    syncRows();
}

void NoticeModel::setWindowActive(bool value) {
    if (m_windowActive == value)
        return;
    m_windowActive = value;
    updateTimers();
    emit changed();
}

void NoticeModel::setInteracting(bool value) {
    if (m_interacting == value)
        return;
    m_heldCurrent = value ? current() : QVariantMap{};
    m_interacting = value;
    syncRows();
}

BrowserModel *NoticeModel::undoSource() const {
    return m_undoSource;
}
QString NoticeModel::undoMessage() const {
    return m_undoSource ? m_undoSource->undoMessage() : QString();
}
bool NoticeModel::undoEnabled() const {
    return m_undoSource && m_undoSource->ready();
}
void NoticeModel::undo() {
    if (m_undoSource)
        m_undoSource->undo();
}

void NoticeModel::setUndoSource(BrowserModel *source) {
    if (m_undoSource == source)
        return;
    if (m_undoSource) {
        m_undoSource->setUndoPaused(false);
        disconnect(m_undoSource, nullptr, this, nullptr);
    }
    m_undoSource = source;
    if (source) {
        source->setUndoPaused(m_expanded);
        connect(source, &BrowserModel::undoMessageChanged, this, [this] {
            updateTimers();
            emit changed();
        });
        connect(source, &BrowserModel::changed, this, &NoticeModel::changed);
    }
    updateTimers();
    emit changed();
}

void NoticeModel::requestFiles(quint64 id) {
    if (const auto *entry = notice(id); entry && entry->action == QLatin1String(showFilesAction))
        emit filesRequested(id);
}

void NoticeModel::requestAction(quint64 id) {
    const auto *entry = notice(id);
    if (!entry)
        return;
    if (entry->action == u"show-device")
        emit deviceRequested(id);
    else if (entry->action == u"set-clock")
        emit clockRequested(id);
    else
        requestFiles(id);
}

void NoticeModel::openFiles(quint64 id, const QVariantList &rows) {
    if (!notice(id) || rows.isEmpty())
        return;
    m_filesId = id;
    m_files = rows;
    setExpanded(false);
    emit filesChanged();
}

void NoticeModel::filesShown() {
    if (m_filesId)
        dismiss(m_filesId);
}

void NoticeModel::closeFiles() {
    m_filesId = 0;
    m_files.clear();
    emit filesChanged();
}

int NoticeModel::count() const {
    return rowCount();
}
int NoticeModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant NoticeModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= count())
        return {};
    const auto &notice = *this->notice(m_rows.at(index.row()));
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
    case NoticeEntry:
        return describe(notice);
    default:
        return {};
    }
}

QHash<int, QByteArray> NoticeModel::roleNames() const {
    return {
        {NoticeId, "noticeId"},   {NoticeMessage, "message"}, {NoticeLabel, "label"},
        {NoticeText, "text"},     {NoticeCount, "count"},     {NoticePersistent, "persistent"},
        {NoticeAction, "action"}, {NoticeJob, "jobPath"},     {NoticeProblemCode, "problemCode"},
        {NoticeEntry, "entry"}};
}

void NoticeModel::collect(const OperationOutcome &outcome, const NoticeSource &source,
                          const QString &owner) {
    auto presentation = source;
    // Undo already presents a successful deletion; do not count the same result twice.
    if (!outcome.undoToken.isEmpty())
        presentation.announceSuccess = false;
    const auto touched = m_center.collect(outcome, presentation, owner);
    if (touched)
        m_recency[*touched] = ++m_sequence;
    syncRows();
    if (touched)
        scheduleDismiss(*touched);
    if (touched) {
        if (const auto *entry = notice(*touched))
            emit announced(entry->message);
    }
}

void NoticeModel::collectDevice(const OperationOutcome &outcome, NoticeSource source,
                                const QString &owner, const QString &name, bool visible,
                                bool attached) {
    if (outcome.state == unknownJobResult().state) {
        auto contextual = outcome;
        contextual.deviceName = name;
        collect(contextual, source, owner);
        return;
    }
    const bool headerOutcome = source.jobKind == u"eject" || source.jobKind == u"prepare" ||
                               source.jobKind == u"backup" || source.jobKind == u"sync";
    if (!attached && (headerOutcome || source.jobKind == u"restore")) {
        // A visible successful eject is already shown by the header. A completion
        // elsewhere is still useful, but no error outlives its attachment.
        if (outcome.state != u"done" || outcome.skippedCount)
            return;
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
    m_center.clearSubject(path);
    syncRows();
}

void NoticeModel::dismiss(quint64 id) {
    m_center.dismiss(id);
    syncRows();
}

void NoticeModel::collectSettingsProblem(const QString &text) {
    if (text.isEmpty())
        return;
    m_center.collectSettingsProblem(text);
    syncRows();
}

void NoticeModel::observeDeviceStates(const QMap<QString, QVariantMap> &devices) {
    const auto added = m_center.observeDeviceStates(devices);
    for (auto id : added)
        m_recency[id] = ++m_sequence;
    syncRows();
    for (auto id : added) {
        scheduleDismiss(id);
        if (const auto *entry = notice(id))
            emit announced(entry->message);
    }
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
            connect(device, &DeviceHandle::changed, &m_session, &AppSession::changed);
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

QVariantMap StatusModel::libraryActivity() const {
    return m_session.libraryActivity();
}
bool StatusModel::running() const {
    return progressDevice() || !libraryActivity().isEmpty();
}

QString StatusModel::text() const {
    if (const auto *device = progressDevice()) {
        const auto prefix = device == m_pageDevice ? QString() : device->name() + u": "_s;
        const auto text = device->backgroundText();
        return prefix + (text.isEmpty() ? u"Scanning library..."_s : text);
    }
    const auto text = libraryActivity().value("ProgressText").toString();
    return text.isEmpty() ? u"Scanning library..."_s : text;
}

double StatusModel::fraction() const {
    if (const auto *device = progressDevice())
        return device->backgroundProgress();
    return libraryActivity().value("Progress", -1.0).toDouble();
}

QString StatusModel::unplugWarning() const {
    const auto *shown = progressDevice();
    if (shown && !shown->unplugWarning().isEmpty())
        return shown->unplugWarning();
    // The bar shows other work, but the warning of any iPod still counts: name that iPod.
    for (const auto &path : m_session.devices()->paths()) {
        const auto *device = m_session.devices()->deviceAt(path);
        if (device && device->ready() && !device->unplugWarning().isEmpty())
            return device->unplugWarning() + u' ' + device->name();
    }
    return {};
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
    connect(&m_rootSettings, &SettingsWriter::notice, this, [this](const QString &message) {
        refreshListSort(true);
        notify(u"App settings"_s, message);
    });
    connect(&service, &ServiceConnection::intentFinished, this,
            [this](quint64 id, const QVariant &value, const QString &error, const QString &) {
                completeListSort(id, value, error);
            });
    connect(this, &AppSession::startupInputsChanged, this, &AppSession::loadedChanged);
    connect(&m_notices, &NoticeModel::filesRequested, this,
            [this](quint64 id) { m_notices.openFiles(id, noticeFiles(id)); });
    connect(&m_notices, &NoticeModel::deviceRequested, this, &AppSession::showNoticeDevice);
    connect(&m_notices, &NoticeModel::clockRequested, this, &AppSession::setNoticeClock);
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

QVariantMap AppSession::libraryActivity() const {
    if (!ready())
        return {};
    static const QSet<QString> kinds{u"scan"_s, u"fix-library-metadata"_s, u"edit-library-item"_s};
    const auto &snapshot = m_service.snapshot();
    for (const auto &path : snapshot.root.value("Jobs").toStringList()) {
        const auto job = snapshot.jobs.value(path);
        if (kinds.contains(job.value("Kind").toString()) && job.value("Device") == u"/"_s &&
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

void AppSession::setNoticeClock(quint64 noticeId) {
    if (const auto *notice = m_notices.notice(noticeId); notice && notice->action == u"set-clock") {
        if (auto *device = m_devices.deviceAt(notice->subject))
            device->setClock();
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

QString AppSession::listSort(bool library) const {
    return library ? m_librarySort : m_deviceSort;
}

void AppSession::setListSort(bool library, const QString &order) {
    if (!appSettingsReady() || choiceIndex(ChoiceKind::SortOrder, order) < 0 ||
        !m_service.snapshot().root.value("SortOrders").toStringList().contains(order))
        return;
    auto &current = library ? m_librarySort : m_deviceSort;
    if (current == order)
        return;
    current = order;
    m_sortReadObsolete = true; // Keep the request pending, but never undo this choice.
    m_rootSettings.enqueue({{library ? u"librarySort"_s : u"deviceSort"_s, order}});
    emit changed();
}

void AppSession::refreshListSort(bool force) {
    if (force)
        m_sortRevision.clear();
    const auto revision = m_service.settingsRevision();
    if (!ready() || m_service.snapshot().root.value("SortOrders").toStringList().isEmpty() ||
        revision.isEmpty() || m_sortRevision == revision || m_sortRead)
        return;
    m_sortReadRevision = revision;
    m_sortReadObsolete = false;
    m_sortRead = m_service.getSettings();
}

void AppSession::completeListSort(quint64 id, const QVariant &value, const QString &error) {
    if (!m_sortRead || id != m_sortRead)
        return;
    m_sortRead = 0;
    const auto revision = std::exchange(m_sortReadRevision, {});
    const auto obsolete = std::exchange(m_sortReadObsolete, false);
    if (!error.isEmpty())
        return;
    if (!obsolete) {
        const auto settings =
            QJsonDocument::fromJson(value.toMap().value("json").toString().toUtf8()).object();
        m_sortRevision = value.toMap().value("revision").toString();
        const auto order = [&settings](const QString &key) {
            const auto value = settings.value(key).toString();
            return choiceIndex(ChoiceKind::SortOrder, value) >= 0 ? value : u"name"_s;
        };
        m_librarySort = order(u"librarySort"_s);
        m_deviceSort = order(u"deviceSort"_s);
        emit changed();
    }
    if (m_service.settingsRevision() != revision)
        refreshListSort();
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

void AppSession::watchIntent(quint64 id, const QString &label, const QString &target,
                             const QString &fix) {
    m_intents.insert(id, {label, target, fix});
    if (!fix.isEmpty())
        emit fixesChanged();
}

bool AppSession::fixing(const QString &fix) const {
    return std::any_of(m_intents.cbegin(), m_intents.cend(),
                       [&fix](const Intent &intent) { return intent.fix == fix; });
}

DeviceHandle *AppSession::firstImportDevice() const {
    for (const auto &path : m_devices.paths()) {
        auto *device = m_devices.deviceAt(path);
        if (device && device->firstImportOpen())
            return device;
    }
    return nullptr;
}

void AppSession::operationFinished(quint64 id, const OperationOutcome &outcome,
                                   const QString &owner) {
    const auto job = m_service.snapshot().jobs.value(outcome.jobPath);
    const auto kind = outcome.jobKind.isEmpty() ? job.value("Kind").toString() : outcome.jobKind;
    if (id != 0 && !m_intents.contains(id))
        return;
    const auto intent = id == 0
                            ? Intent{operationLabel(kind),
                                     outcome.devicePath.isEmpty() ? job.value("Device").toString()
                                                                  : outcome.devicePath,
                                     {}}
                            : m_intents.take(id);
    if (!intent.fix.isEmpty())
        emit fixesChanged();
    if (IPut::Client::offersFirstSyncChoice(outcome)) {
        if (auto *device = deviceAt(intent.target))
            device->offerFirstSync();
        return;
    }
    if (IPut::Client::offersFirstImportChoice(outcome)) {
        if (auto *device = deviceAt(intent.target))
            device->offerFirstImport();
        return;
    }
    NoticeSource source{intent.label, intent.target, kind, id != 0};
    if (auto *device = deviceAt(intent.target)) {
        const auto values = m_service.snapshot().devices.value(intent.target);
        source.failureHasDeviceProblem =
            hasDeviceFailureProblem(outcome, values.value("Problems").toList());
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
    }
}

void AppSession::update() {
    const bool switched = m_owner != m_service.owner();
    if (switched) {
        m_owner = m_service.owner();
        m_sortRead = 0;
        m_sortReadRevision.clear();
        m_sortReadObsolete = false;
        m_sortRevision.clear();
        m_librarySort = m_deviceSort = u"name"_s;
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
    refreshListSort();
    emit changed();
    emit loadedChanged();
}
