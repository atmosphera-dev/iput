// SPDX-License-Identifier: GPL-3.0-or-later
#include "device-handle.h"
#include "app-session.h"

#include <utility>

using namespace Qt::StringLiterals;

DeviceHandle::DeviceHandle(AppSession &session, const QString &path, quint64 incarnation)
    : QObject(&session), m_session(session), m_path(path), m_incarnation(incarnation),
      m_settings(session.connection(), path) {
    connect(&m_settings, &IPut::Client::SettingsWriter::changed, this, &DeviceHandle::changed);
    connect(&m_settings, &IPut::Client::SettingsWriter::notice, this,
            [this](const QString &message) { m_session.notify(u"Settings"_s, message); });
    connect(&m_settings, &IPut::Client::SettingsWriter::changed, this,
            &DeviceHandle::submitRenameIpod, Qt::QueuedConnection);
    connect(&session.connection(), &IPut::Client::ServiceConnection::operationFinished, this,
            [this](quint64 id, const IPut::Client::OperationOutcome &, const QString &) {
                if (id && id == m_renameIntent) {
                    m_renameIntent = 0;
                    emit changed();
                }
                if (id && id == m_clockIntent) {
                    m_clockIntent = 0;
                    emit changed();
                }
            });
}

void DeviceHandle::update(const QVariantMap &device, const QVariantMap &job) {
    if (m_device == device && m_job == job)
        return;
    m_device = device;
    m_job = job;
    m_lcd = IPut::Client::deviceLcd(device, job);
    m_setupProgress.observe(m_device.value("SetupStep").toInt());
    m_firstImportPrompt.observe(m_device);
    emit changed();
}

void DeviceHandle::retire() {
    m_current = false;
    m_pendingRename.reset();
    m_renameIntent = 0;
    m_clockIntent = 0;
    emit changed();
}

bool DeviceHandle::ready() const {
    return m_current && !guid().isEmpty();
}

QString DeviceHandle::string(const QString &key, const QString &fallback) const {
    return m_device.value(key, fallback).toString();
}

QString DeviceHandle::sidebarName() const {
    return needsSetup() ? suggestedName() : name();
}

QString DeviceHandle::addingToLabel() const {
    return u"Adding to %1"_s.arg(sidebarName());
}

bool DeviceHandle::connected() const {
    return ready() && connectionState() != u"disconnected"_s;
}

QString DeviceHandle::railConnectionLabel() const {
    return connected() ? u"Connected"_s : u"Disconnected"_s;
}

QString DeviceHandle::sidebarStatus() const {
    const auto fraction = backgroundProgress();
    if (m_job.value("Kind") == u"backup"_s && fraction >= 0)
        return u"Backing up (%1%)"_s.arg(int(100 * fraction));
    return shortStatus();
}

double DeviceHandle::syncProgress() const {
    return connectionState() == u"syncing"_s ? m_job.value("Progress", -1.0).toDouble() : -1;
}

bool DeviceHandle::showBackgroundProgress() const {
    static const QSet<QString> kinds{u"backup"_s,  u"prepare"_s, u"scan"_s, u"sync"_s,
                                     u"restore"_s, u"cleanup"_s, u"edit"_s, u"save-to-library"_s};
    return ready() && m_job.value("State") == u"running"_s &&
           kinds.contains(m_job.value("Kind").toString());
}

bool DeviceHandle::showShortStatus() const {
    return capacityBytes() <= 0 && !showBackgroundProgress() && !canRetry();
}

double DeviceHandle::backgroundProgress() const {
    return showBackgroundProgress() ? m_job.value("Progress", -1.0).toDouble() : -1;
}

QString DeviceHandle::backgroundText() const {
    if (const auto text = statusText(); !text.isEmpty())
        return text;
    return m_job.value("ProgressText").toString();
}

bool DeviceHandle::showBackupHint() const {
    return needsSetup() && showBackgroundProgress() && m_job.value("Kind") == u"backup"_s;
}

QVariantList DeviceHandle::problems() const {
    QVariantList rows;
    const auto problems = m_device.value("Problems").toList();
    for (const auto &entry : problems) {
        const auto problem = entry.toMap();
        auto items = problem.value("items").toStringList();
        const auto title = problem.value("title").toString();
        if (!title.isEmpty())
            items = {title};
        const auto reason = IPut::Client::problemDisplayReason(problem);
        rows.append(QVariantMap{{u"items"_s, items.join(u", "_s)}, {u"reason"_s, reason}});
    }
    return rows;
}

QString DeviceHandle::restoreHint() const {
    return IPut::Client::restoreHint(m_device);
}

bool DeviceHandle::canRetry() const {
    return ready() && recoveryAction() == u"retry-prepare"_s;
}

bool DeviceHandle::renamingIpod() const {
    return m_pendingRename.has_value() || m_renameIntent ||
           (m_job.value("Kind") == u"rename-ipod"_s &&
            (m_job.value("State") == u"running"_s || m_job.value("State") == u"queued"_s));
}

bool DeviceHandle::settingClock() const {
    return m_clockIntent ||
           (m_job.value("Kind") == u"set-clock"_s &&
            (m_job.value("State") == u"running"_s || m_job.value("State") == u"queued"_s));
}

void DeviceHandle::setClock() {
    if (!canSetClock() || settingClock())
        return;
    m_clockIntent = m_session.connection().setClock(m_path);
    m_session.watchIntent(m_clockIntent, u"Set iPod clock"_s, m_path);
    emit changed();
}

void DeviceHandle::renameIpod(const QString &name) {
    const auto target = name.trimmed();
    if (!canRenameIpod() || renamingIpod() || target.isEmpty() || target.contains(u'\0'))
        return;
    m_pendingRename = PendingRename{target, m_settings.pending()};
    submitRenameIpod();
    emit changed();
}

void DeviceHandle::submitRenameIpod() {
    if (!m_pendingRename || m_settings.pending())
        return;
    const auto pending = *std::exchange(m_pendingRename, std::nullopt);
    // Never write to the iPod if saving the field failed or its owner changed.
    if (canRenameIpod() && settingsReady() &&
        (!pending.waitsForSettings || m_settings.error().isEmpty()) &&
        name().trimmed() == pending.name) {
        m_renameIntent = m_session.connection().renameIpod(m_path, pending.name);
        m_session.watchIntent(m_renameIntent, u"Rename iPod"_s, m_path);
    }
    emit changed();
}

void DeviceHandle::sync() {
    if (ready() && canSync())
        m_session.watchIntent(m_session.connection().sync(m_path), u"Sync"_s, m_path);
}

void DeviceHandle::syncAndEject() {
    if (ready() && canSyncAndEject())
        m_session.watchIntent(m_session.connection().syncAndEject(m_path), u"Sync and eject"_s,
                              m_path);
}

void DeviceHandle::eject() {
    if (ready() && canEject())
        m_session.watchIntent(m_session.connection().eject(m_path), u"Eject"_s, m_path);
}

void DeviceHandle::stopSync() {
    if (ready())
        m_session.watchIntent(m_session.connection().stopSync(m_path), u"Stop sync"_s, m_path);
}

void DeviceHandle::backup() {
    if (ready() && canBackup())
        m_session.watchIntent(m_session.connection().backup(m_path), u"Backup"_s, m_path);
}

bool DeviceHandle::canStopBackup() const {
    const auto job = m_device.value("ActiveJob").toString();
    return ready() && backingUp() && !job.isEmpty() && job != u"/"_s;
}

void DeviceHandle::stopBackup() {
    if (canStopBackup())
        m_session.watchIntent(m_session.connection().cancel(m_device.value("ActiveJob").toString()),
                              u"Stop backup"_s, m_path);
}

void DeviceHandle::offerFirstSync() {
    m_firstSyncRequested = true;
    emit changed();
}

void DeviceHandle::offerFirstImport() {
    m_firstImportPrompt.request();
    emit changed();
}

void DeviceHandle::dismissFirstImport() {
    m_firstImportPrompt.dismiss();
    emit changed();
}

void DeviceHandle::chooseFirstImport(const QString &choice) {
    if (!firstImportOpen())
        return;
    if (choice != u"start" && choice != u"later" && choice != u"eject")
        return;
    dismissFirstImport();
    if (choice == u"start")
        m_session.watchIntent(m_session.connection().startFirstImport(m_path), u"Import iPod"_s,
                              m_path);
    else if (choice == u"eject")
        eject();
}

void DeviceHandle::chooseFirstSync(const QString &choice) {
    if (!firstSyncOpen())
        return;
    m_firstSyncRequested = false;
    emit changed();
    m_session.watchIntent(m_session.connection().chooseFirstSync(m_path, choice), u"Sync"_s,
                          m_path);
}

void DeviceHandle::dismissFirstSync() {
    if (std::exchange(m_firstSyncRequested, false))
        emit changed();
}

void DeviceHandle::setBackupPolicy(const QString &value) {
    if (settingsReady() && value != backupPolicy())
        m_session.watchIntent(m_session.connection().setBackupPolicy(m_path, value), u"Backup"_s,
                              m_path);
}

void DeviceHandle::prepare() {
    if (ready())
        m_session.watchIntent(m_session.connection().prepare(m_path), u"Prepare"_s, m_path);
}

void DeviceHandle::restore(const QString &backupId) {
    if (ready())
        m_session.watchIntent(m_session.connection().restore(m_path, backupId), u"Restore"_s,
                              m_path);
}

void DeviceHandle::retry() {
    if (canRetry())
        prepare();
}

void DeviceHandle::stage(const QStringList &ids) {
    if (ready())
        m_session.watchIntent(m_session.connection().stage(m_path, ids), u"Add to iPod"_s, m_path);
}

void DeviceHandle::unstage(const QStringList &ids) {
    if (ready())
        m_session.watchIntent(m_session.connection().unstage(m_path, ids), u"Remove from iPod"_s,
                              m_path);
}

void DeviceHandle::undo(const QString &token, const QString &label) {
    if (ready())
        m_session.watchIntent(m_session.connection().undoUnstage(m_path, token), label, m_path);
}

void DeviceHandle::cleanUp(const QString &scope, const QStringList &ids, const QString &label,
                           const QString &fix) {
    if (ready())
        m_session.watchIntent(m_session.connection().cleanUp(m_path, scope, ids), label, m_path,
                              fix);
}

void DeviceHandle::editItem(const QString &id, const QVariantMap &changes, const QString &label) {
    if (ready())
        m_session.watchIntent(m_session.connection().editItem(m_path, id, changes), label, m_path);
}

void DeviceHandle::saveToLibrary(const QString &id, const QString &folder) {
    if (ready())
        m_session.watchIntent(m_session.connection().saveToLibrary(m_path, {id}, folder),
                              u"Save to library"_s, m_path);
}

IPut::Client::SettingsContext DeviceHandle::settingsContext() const {
    return {m_session.generation(), m_incarnation, m_path, settingsReady()};
}

void DeviceHandle::writeSettings(const QJsonObject &patch) {
    if (settingsReady() && !patch.isEmpty())
        m_settings.enqueue(patch);
}
void DeviceHandle::setAccent(const QString &value) {
    writeSettings(IPut::Client::accentPatch(value));
}
void DeviceHandle::setPlugAction(const QString &value) {
    writeSettings(IPut::Client::plugActionPatch(value));
}
void DeviceHandle::setVideoFraming(const QString &value) {
    writeSettings(IPut::Client::framingPatch(value));
}

void DeviceHandle::setAudioFormat(const QString &value) {
    writeSettings(IPut::Client::audioFormatPatch(value));
}
void DeviceHandle::setSyncEjectLinked(bool linked) {
    writeSettings(IPut::Client::syncEjectLinkPatch(linked));
}
