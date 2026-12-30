// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings.h"
#include "first-sync.h"
#include "folder-kind-compat.h"
#include "io/bounded-read.h"
#include "presentation.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>
#include <fcntl.h>
#include <unistd.h>

namespace iput::daemon {
using namespace Qt::StringLiterals;

QString importSkipReason(const QString &kind, const QString &staging) {
    if (kind == core::stagingFullKey() && !staging.isEmpty())
        return u"The disk is full: no room for this track in %1. Free some space; iPut tries again at the next connection."_s
            .arg(staging);
    return core::importFailureReason(kind);
}

ImportSkips loadImportSkips(const QJsonObject &state) {
    ImportSkips skips;
    const auto staging = state.value(u"StagingPath"_s).toString();
    for (const auto &value : state.value(u"ImportSkipped"_s).toArray()) {
        const auto row = value.toObject();
        const auto id = row.value(u"id"_s).toString();
        const auto path = row.value(u"path"_s).toString();
        const auto kind = row.value(u"kind"_s).toString();
        if (const auto dbid = id.toULongLong(); dbid && !path.isEmpty())
            skips.insert(dbid, {id, path, row.value(u"title"_s).toString(),
                                importSkipReason(kind, staging), row.value(u"artist"_s).toString(),
                                kind});
    }
    return skips;
}

void storeImportSkips(QJsonObject &state, const ImportSkips &skips) {
    QJsonArray rows;
    for (const auto &skip : skips)
        rows.append(QJsonObject{{u"id"_s, skip.id},
                                {u"path"_s, skip.path},
                                {u"title"_s, skip.title},
                                {u"artist"_s, skip.artist},
                                {u"reason"_s, skip.reason},
                                {u"kind"_s, skip.reasonKind}});
    state.insert(u"ImportSkipped"_s, rows);
}

Rows importSkipRows(const ImportSkips &skips) {
    return outcomeRows({skips.values()}, u"ImportSkipped"_s);
}

Paths Paths::standard() {
    using S = QStandardPaths;
    return {S::writableLocation(S::ConfigLocation) + u"/iput"_s,
            S::writableLocation(S::GenericDataLocation) + u"/iput"_s,
            S::writableLocation(S::GenericCacheLocation) + u"/iput"_s,
            S::writableLocation(S::MusicLocation) + u"/iPut"_s};
}

QString Paths::library() const {
    return data + u"/library.db"_s;
}
QString Paths::backups(const QString &guid) const {
    return data + u"/backups/"_s + guid;
}
QString Paths::deviceSettings(const QString &guid) const {
    return config + u"/devices/"_s + guid + u".json"_s;
}
QString Paths::deviceState(const QString &guid) const {
    return data + u"/devices/"_s + guid + u".json"_s;
}

static Result flushSettingsDirectory(const QString &path) {
    const auto directory = QFile::encodeName(path);
    const int fd = ::open(directory.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return {u"Failed"_s, u"Cannot open device state directory for flushing"_s};
    const bool synced = ::syncfs(fd) == 0;
    ::close(fd);
    return synced ? Result{} : Result{u"Failed"_s, u"Cannot flush device state journal"_s};
}

Settings::Settings(QString path, SettingsFile file, Flush flush)
    : m_path(std::move(path)), m_file(file),
      m_flush(flush ? std::move(flush) : Flush(flushSettingsDirectory)) {}

static QString digest(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

struct SettingsRead {
    bool absent = false;
    QByteArray bytes;
    QJsonObject object;
    QString error;
    bool tooLarge = false;
};

static qsizetype settingsBudget(SettingsFile type) {
    switch (type) {
    case SettingsFile::DevicePreferences:
        return core::InputBudget::devicePreferences;
    case SettingsFile::AppSettings:
        return core::InputBudget::appSettings;
    case SettingsFile::DeviceState:
        return core::InputBudget::deviceState;
    }
    Q_UNREACHABLE();
}

static SettingsRead readSettings(const QString &path, SettingsFile type) {
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink())
        return {.absent = true};
    if (info.isSymLink() || !info.isFile())
        return {.error = u"Not a regular settings file"_s};
    auto input = core::readBounded(path, settingsBudget(type));
    if (!input) {
        qWarning().noquote() << path << input.message;
        return {.error = input.error == core::BoundedReadError::TooLarge
                             ? input.message
                             : deviceReason(core::DeviceFailure::RecordsUnreadable),
                .tooLarge = input.error == core::BoundedReadError::TooLarge};
    }
    auto &bytes = input.bytes;
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    auto object = document.object();
    QString problem;
    if (error.error != QJsonParseError::NoError) {
        qWarning().noquote() << path << error.errorString();
        problem = deviceReason(core::DeviceFailure::RecordsUnreadable);
    } else if (!document.isObject())
        problem = u"Expected a settings JSON object"_s;
    else if (type == SettingsFile::AppSettings && !validAppSettings(object))
        problem = u"Invalid app settings values"_s;
    else if (type == SettingsFile::DeviceState && object.contains(u"StateRecovered"_s) &&
             !object.value(u"StateRecovered"_s).isBool())
        problem = u"Invalid StateRecovered value"_s;
    return {false, std::move(bytes), std::move(object), std::move(problem)};
}

static Result writeSettingsBytes(const QString &path, const QByteArray &bytes) {
    if (QFileInfo(path).isSymLink() || !QDir().mkpath(QFileInfo(path).absolutePath()))
        return {u"Failed"_s, u"Cannot create settings file"_s};
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return deviceFailureResult(file.errorString(), core::DeviceFailure::RecordsWriteFailed,
                                   path);
    return {};
}

static QString preserveDamagedFile(const QString &path) {
    for (auto time = QDateTime::currentDateTime();; time = time.addSecs(1)) {
        const auto copy = path + u".damaged-"_s + time.toString(u"yyyyMMddTHHmmss"_s);
        const QFileInfo info(copy);
        if (info.exists() || info.isSymLink())
            continue;
        return QFile::copy(path, copy) ? copy : QString{};
    }
}

static QString recoveryProblem(const QString &path, const QString &error, bool lastGood,
                               const QString &damagedPath) {
    const auto source =
        lastGood ? u"It loaded the last good copy"_s : u"It started with default settings"_s;
    const auto preservation = damagedPath.isEmpty()
                                  ? u"left the original in place (could not keep a damaged copy)"_s
                                  : u"kept the damaged file as %1"_s.arg(damagedPath);
    return u"iPut could not read %1 (%2). %3 and %4."_s.arg(path, error, source, preservation);
}

QString bootIdentity() {
    const auto boot = core::readBounded(u"/proc/sys/kernel/random/boot_id"_s, 64);
    return boot ? QString::fromLatin1(boot.bytes.trimmed()) : QString{};
}

static QString plugClaimKey(core::PlugAction action) {
    return action == core::PlugAction::OpenIPut ? u"opened"_s : u"synced"_s;
}

bool claimPlugAction(Settings &journal, const QString &boot, quint64 attachment,
                     core::PlugAction action) {
    if (boot.isEmpty() || !attachment || action == core::PlugAction::DoNothing ||
        !journal.load().ok())
        return false;
    const auto sequence = QString::number(attachment);
    const auto key = plugClaimKey(action);
    auto next = journal.value;
    if (next.value(u"boot"_s).toString() != boot ||
        next.value(u"attachment"_s).toString() != sequence)
        next = {{u"boot"_s, boot}, {u"attachment"_s, sequence}};
    if (next.value(key).toBool())
        return false;
    next.insert(key, true);
    return journal.saveDurable(next).ok();
}

bool releasePlugAction(Settings &journal, const QString &boot, quint64 attachment,
                       core::PlugAction action) {
    if (!journal.load().ok() || journal.value.value(u"boot"_s).toString() != boot ||
        journal.value.value(u"attachment"_s).toString() != QString::number(attachment))
        return false;
    auto next = journal.value;
    next.remove(plugClaimKey(action));
    return journal.saveDurable(next).ok();
}

bool stateRecovered(const QJsonObject &state) {
    return state.value(u"StateRecovered"_s).toBool();
}

Rows stateRecoveryRows(const QJsonObject &state) {
    return !stateRecovered(state)
               ? Rows{}
               : Rows{{{u"code"_s, u"StateRecovered"_s},
                       {u"count"_s, 1u},
                       {u"items"_s, QStringList{}},
                       {u"detail"_s, state.value(u"StateRecoveryDetail"_s).toString()}}};
}

void clearStateRecovery(QJsonObject &state) {
    state.remove(u"StateRecovered"_s);
    state.remove(u"StateRecoveryDetail"_s);
}

Result Settings::load() {
    const auto primary = readSettings(m_path, m_file);
    if (primary.tooLarge) {
        m_canReplace = false;
        m_problem = primary.error;
        return {u"TooLarge"_s, primary.error};
    }
    if (primary.error.isEmpty()) {
        value = primary.object;
        revision = digest(primary.absent ? QByteArray("absent") : primary.bytes);
        m_problem.clear();
        m_damagedRevision.clear();
        m_damagedPath.clear();
        m_canReplace = true;
        if (!primary.absent && revision != m_unflushedRevision)
            updateLastGood(primary.bytes);
        return {};
    }
    if (m_file == SettingsFile::DevicePreferences)
        return {u"Failed"_s, primary.error};
    revision = digest("damaged\0" + primary.error.toUtf8() + '\0' + primary.bytes);
    if (m_damagedRevision != revision || m_damagedPath.isEmpty()) {
        m_damagedPath = preserveDamagedFile(m_path);
        m_damagedRevision = revision;
    }
    m_canReplace = !m_damagedPath.isEmpty();
    const auto fallback = readSettings(m_path + u".last-good"_s, m_file);
    const auto lastGood = !fallback.absent && fallback.error.isEmpty();
    value = lastGood ? fallback.object : QJsonObject{};
    m_problem = recoveryProblem(m_path, primary.error, lastGood, m_damagedPath);
    if (m_file == SettingsFile::DeviceState) {
        value.insert(u"StateRecovered"_s, true);
        value.insert(u"StateRecoveryDetail"_s, m_problem);
    }
    return {};
}

QString Settings::problem() const {
    return m_problem;
}

void Settings::updateLastGood(const QByteArray &bytes) {
    if (m_file == SettingsFile::DevicePreferences)
        return;
    const auto path = m_path + u".last-good"_s;
    const auto existing = readSettings(path, m_file);
    if (!existing.absent && existing.error.isEmpty() && existing.bytes == bytes)
        return;
    if (const auto saved = writeSettingsBytes(path, bytes); !saved.ok())
        qWarning().noquote() << path << saved.message;
}

Result Settings::replace(const QJsonObject &next, const QByteArray &bytes) {
    if (!m_canReplace)
        return {u"Failed"_s, u"Cannot replace unpreserved settings: %1"_s.arg(m_path)};
    if (bytes.size() > settingsBudget(m_file))
        return {u"TooLarge"_s, u"Settings exceed the %1-byte limit"_s.arg(settingsBudget(m_file))};
    if (const auto written = writeSettingsBytes(m_path, bytes); !written.ok())
        return written;
    value = next;
    revision = digest(bytes);
    return {};
}

void Settings::finishSave(const QByteArray &bytes) {
    m_unflushedRevision.clear();
    m_problem.clear();
    m_damagedRevision.clear();
    m_damagedPath.clear();
    updateLastGood(bytes);
}

Result Settings::save(const QJsonObject &next) {
    const auto bytes = QJsonDocument(next).toJson();
    if (const auto saved = replace(next, bytes); !saved.ok())
        return saved;
    finishSave(bytes);
    return {};
}

DurableSaveResult Settings::saveDurable(const QJsonObject &next) {
    const auto bytes = QJsonDocument(next).toJson();
    if (const auto saved = replace(next, bytes); !saved.ok())
        return {saved, DurableSaveFailure::Replace};
    if (const auto flushed = m_flush(QFileInfo(m_path).absolutePath()); !flushed.ok()) {
        m_unflushedRevision = revision;
        return {flushed, DurableSaveFailure::Flush};
    }
    finishSave(bytes);
    return {};
}

Result Settings::update(const QString &expected, const QString &patch,
                        const std::function<bool(const QJsonObject &)> &valid,
                        const std::function<QJsonObject(QJsonObject)> &normalize) {
    if (const auto result = load(); !result.ok())
        return result;
    if (!revisionMatches(expected, revision))
        return {u"Conflict"_s, u"Settings changed; read the current revision before editing"_s};
    const auto wrapped = QJsonDocument::fromJson('[' + patch.toUtf8() + ']').array();
    if (wrapped.size() != 1)
        return {u"InvalidArgument"_s, u"Expected a JSON merge patch"_s};
    const auto next = mergePatch(value, wrapped.first());
    if (!next.isObject() || !valid(next.toObject()))
        return {u"InvalidArgument"_s, u"Invalid settings values"_s};
    const auto object = normalize ? normalize(next.toObject()) : next.toObject();
    return object == value ? Result{} : save(object);
}

std::optional<QJsonObject> patchedSettings(const QJsonObject &settings, const QString &patch) {
    const auto wrapped = QJsonDocument::fromJson('[' + patch.toUtf8() + ']').array();
    if (wrapped.size() != 1 || !wrapped.first().isObject())
        return std::nullopt;
    return mergePatch(settings, wrapped.first()).toObject();
}

bool patchChangesLibraryFolders(const QJsonObject &settings, const QString &patch) {
    const auto next = patchedSettings(settings, patch);
    return next && next->value(u"libraryFolders"_s) != settings.value(u"libraryFolders"_s);
}

Result Settings::remove() {
    return !QFileInfo::exists(m_path) || QFile::remove(m_path)
               ? Result{}
               : Result{u"Failed"_s, u"Cannot remove settings file"_s};
}

QString Settings::json() const {
    return QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
}

bool absolutePath(const QString &path) {
    return path.startsWith(u'/') && !path.contains(u'\0');
}

bool validDeviceSettings(const QJsonObject &object) {
    static const QRegularExpression hex(u"\\A#[0-9a-fA-F]{6}\\z"_s);
    for (auto it = object.begin(); it != object.end(); ++it) {
        const auto key = it.key();
        const auto text = it.value().toString();
        if ((key == u"name"_s && !text.trimmed().isEmpty() && !text.contains(u'\0')) ||
            ((key == u"bodyColor"_s || key == u"wheelColor"_s) && hex.match(text).hasMatch()) ||
            (key == u"accent"_s && (text == u"body"_s || text == u"wheel"_s)) ||
            (key == u"plugAction"_s &&
             (text == u"nothing"_s || text == u"open"_s || text == u"sync-eject"_s)) ||
            (key == u"videoFraming"_s && (text == u"fill"_s || text == u"whole"_s)) ||
            (key == u"audioFormat"_s && (text == u"aac"_s || text == u"mp3"_s)) ||
            (key == u"backupPolicy"_s && parseBackupPolicy(text).has_value()) ||
            ((key == u"setupCompleted"_s || key == u"linkSyncEject"_s) && it.value().isBool()) ||
            (key == u"setupStep"_s && it.value().isDouble() &&
             std::trunc(it.value().toDouble()) == it.value().toDouble()))
            continue;
        return false;
    }
    return true;
}

static uint setupStep(const QJsonObject &object) {
    return uint(std::clamp(object.value(u"setupStep"_s).toDouble(), 0.0, 2.0));
}

QJsonObject normalizedDeviceSetup(QJsonObject object) {
    object.insert(u"setupCompleted"_s, object.value(u"setupCompleted"_s).toBool());
    object.insert(u"setupStep"_s, int(setupStep(object)));
    return object;
}

QJsonObject migrateDeviceSetup(QJsonObject object, const QString &guid, bool verifiedBackup) {
    if (!object.contains(u"setupCompleted"_s)) {
        const auto name = object.value(u"name"_s).toString();
        object.insert(u"setupCompleted"_s, verifiedBackup || !isDefaultDeviceName(name, guid));
    }
    return normalizedDeviceSetup(object);
}

QVariantMap deviceSetupProperties(const QJsonObject &object, const QString &guid) {
    return {{u"NeedsSetup"_s, !object.value(u"setupCompleted"_s).toBool()},
            {u"SetupStep"_s, setupStep(object)},
            {u"SuggestedName"_s, suggestedDeviceName(object.value(u"name"_s).toString(), guid)}};
}

bool syncEjectLinked(const QJsonObject &deviceSettings) {
    return deviceSettings.value(u"linkSyncEject"_s).toBool();
}

static bool validIconStyle(const QString &style) {
    return style == u"plastic"_s || style == u"neon"_s || style == u"drawing"_s;
}

QString appIconStyle(const QJsonObject &object) {
    const auto style = object.value(u"appIconStyle"_s).toString();
    return validIconStyle(style) ? style : u"plastic"_s;
}

QJsonObject effectiveAppSettings(const QJsonObject &object) {
    auto effective = object;
    effective.insert(u"appIconStyle"_s, appIconStyle(object));
    effective.insert(u"artistAliases"_s, object.value(u"artistAliases"_s).toObject());
    for (const auto &key : {u"librarySort"_s, u"deviceSort"_s})
        effective.insert(key, object.value(key).toString(u"name"_s));
    return effective;
}

core::ArtistAliases artistAliases(const QJsonObject &settings) {
    const auto raw = settings.value(u"artistAliases"_s).toObject();
    core::ArtistAliases aliases;
    for (auto it = raw.begin(); it != raw.end(); ++it) {
        const auto key = core::stripTransportChars(it.key()).toCaseFolded();
        const auto canonical = core::stripTransportChars(it.value().toString());
        if (!key.isEmpty() && !canonical.isEmpty())
            aliases.insert(key, canonical);
    }
    return aliases;
}

bool setArtistAlias(QJsonObject &settings, const QString &oldArtist, const QString &artist) {
    const auto oldKey = core::stripTransportChars(oldArtist).toCaseFolded();
    if (oldKey.isEmpty() || artist.isEmpty() || oldArtist == artist)
        return false;
    const auto previous = settings.value(u"artistAliases"_s).toObject();
    auto aliases = previous;
    for (const auto &key : aliases.keys()) {
        if (core::stripTransportChars(key).toCaseFolded() == oldKey)
            aliases.remove(key);
    }
    aliases.insert(oldArtist, artist);
    if (aliases == previous)
        return false;
    settings.insert(u"artistAliases"_s, aliases);
    return true;
}

Result rememberArtistAlias(Settings &settings, const QString &oldArtist, const QString &artist) {
    if (const auto loaded = settings.load(); !loaded.ok())
        return loaded;
    auto next = settings.value;
    return setArtistAlias(next, oldArtist, artist) ? settings.save(next) : Result{};
}

std::optional<core::FolderKind> configuredFolderKind(const QJsonObject &folder) {
    if (folder.contains(u"kind"_s))
        return core::parseFolderKind(folder.value(u"kind"_s).toString());
    return core::parseFolderKind(
        dbus::folderKindForLegacyVideoKind(folder.value(u"videoKind"_s).toString()).toString());
}

bool validAppSettings(const QJsonObject &object) {
    for (const auto &key : {u"librarySort"_s, u"deviceSort"_s}) {
        const auto value = object.value(key);
        if (!value.isUndefined() && (!value.isString() || !sortOrders().contains(value.toString())))
            return false;
    }
    const auto aliases = object.value(u"artistAliases"_s);
    if (!aliases.isUndefined()) {
        if (!aliases.isObject())
            return false;
        const auto entries = aliases.toObject();
        QSet<QString> keys;
        for (auto it = entries.begin(); it != entries.end(); ++it) {
            const auto key = core::stripTransportChars(it.key()).toCaseFolded();
            if (key.isEmpty() || it.key().contains(u'\0') || keys.contains(key) ||
                !it.value().isString() || it.value().toString().contains(u'\0') ||
                core::stripTransportChars(it.value().toString()).isEmpty())
                return false;
            keys.insert(key);
        }
    }
    const auto style = object.value(u"appIconStyle"_s);
    if (!style.isUndefined() && !validIconStyle(style.toString()))
        return false;
    if ((object.contains(u"stagingRoot"_s) &&
         !absolutePath(object.value(u"stagingRoot"_s).toString())) ||
        (object.contains(u"conversion"_s) && !object.value(u"conversion"_s).isObject()) ||
        (object.contains(u"libraryFolders"_s) && !object.value(u"libraryFolders"_s).isArray()))
        return false;
    QSet<QString> seen;
    for (const auto &value : object.value(u"libraryFolders"_s).toArray()) {
        const auto folder = value.toObject();
        const auto path = folder.value(u"path"_s).toString();
        if (!absolutePath(path) || QDir::cleanPath(path) != path || seen.contains(path) ||
            !configuredFolderKind(folder))
            return false;
        seen.insert(path);
    }
    const auto conversion = object.value(u"conversion"_s).toObject();
    const auto node = conversion.value(u"renderNode"_s);
    return node.isUndefined() ||
           (node.isString() && (node.toString().isEmpty() || absolutePath(node.toString())));
}

} // namespace iput::daemon
