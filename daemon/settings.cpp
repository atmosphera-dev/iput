// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings.h"
#include "presentation.h"

#include <QCryptographicHash>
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

ImportSkips loadImportSkips(const QJsonObject &state) {
    ImportSkips skips;
    for (const auto &value : state.value(u"ImportSkipped"_s).toArray()) {
        const auto row = value.toObject();
        const auto id = row.value(u"id"_s).toString();
        const auto path = row.value(u"path"_s).toString();
        const auto reason = row.value(u"reason"_s).toString();
        if (const auto dbid = id.toULongLong(); dbid && !path.isEmpty() && !reason.isEmpty())
            skips.insert(dbid, {id, path, row.value(u"title"_s).toString(), reason,
                                row.value(u"artist"_s).toString()});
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
                                {u"reason"_s, skip.reason}});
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

Settings::Settings(QString path) : m_path(std::move(path)) {}

static QString digest(const QByteArray &bytes) {
    return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

Result Settings::load() {
    const QFileInfo info(m_path);
    if (!info.exists() && !info.isSymLink()) {
        value = {};
        revision = digest("absent");
        return {};
    }
    QFile file(m_path);
    if (info.isSymLink() || !info.isFile() || !file.open(QIODevice::ReadOnly))
        return {u"Failed"_s, u"Cannot open settings file"_s};
    const auto bytes = file.readAll();
    const auto document = QJsonDocument::fromJson(bytes);
    if (file.error() != QFileDevice::NoError || !document.isObject())
        return {u"Failed"_s, u"Cannot read settings JSON object"_s};
    value = document.object();
    revision = digest(bytes);
    return {};
}

Result Settings::save(const QJsonObject &next) {
    if (QFileInfo(m_path).isSymLink() || !QDir().mkpath(QFileInfo(m_path).absolutePath()))
        return {u"Failed"_s, u"Cannot create settings file"_s};
    QSaveFile file(m_path);
    const auto bytes = QJsonDocument(next).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return {u"Failed"_s, file.errorString()};
    value = next;
    revision = digest(bytes);
    return {};
}

DurableSaveResult Settings::saveDurable(const QJsonObject &next) {
    if (const auto saved = save(next); !saved.ok())
        return {saved, DurableSaveFailure::Replace};
    const auto directory = QFile::encodeName(QFileInfo(m_path).absolutePath());
    const int fd = ::open(directory.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0)
        return {{u"Failed"_s, u"Cannot open device state directory for flushing"_s},
                DurableSaveFailure::Flush};
    const bool synced = ::syncfs(fd) == 0;
    ::close(fd);
    if (!synced)
        return {{u"Failed"_s, u"Cannot flush device state journal"_s}, DurableSaveFailure::Flush};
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
            (key == u"setupCompleted"_s && it.value().isBool()) ||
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
    using core::FolderKind;
    if (folder.contains(u"kind"_s))
        return core::parseFolderKind(folder.value(u"kind"_s).toString());
    const auto legacy = folder.value(u"videoKind"_s).toString();
    if (legacy == u"music-videos"_s)
        return FolderKind::All; // Older settings classified video without filtering audio.
    if (legacy == u"movies"_s)
        return FolderKind::Movies;
    return std::nullopt;
}

bool validAppSettings(const QJsonObject &object) {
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
