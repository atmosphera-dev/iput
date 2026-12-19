// SPDX-License-Identifier: GPL-3.0-or-later
#include "library/library_index.h"
#include "library/local_scan.h"
#include "library/sqlite_store.h"
#include "media/conversion_cache.h"
#include "media/compatibility.h"
#include "media/primary_stream.h"
#include "media/probe_cache.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>

#include <utility>

namespace iput::core {
namespace {

using detail::SqliteStore;
using namespace Qt::StringLiterals;

constexpr auto schema = R"sql(
    CREATE TABLE IF NOT EXISTS folders (
        path TEXT PRIMARY KEY, video_kind INTEGER NOT NULL, available INTEGER NOT NULL,
        volume_root TEXT NOT NULL);
    CREATE TABLE IF NOT EXISTS items (
        folder TEXT NOT NULL REFERENCES folders ON DELETE CASCADE, path TEXT NOT NULL,
        id TEXT NOT NULL, hash BLOB NOT NULL, kind INTEGER NOT NULL, tags BLOB NOT NULL,
        duration INTEGER NOT NULL, size INTEGER NOT NULL, PRIMARY KEY(folder, path));
    CREATE TABLE IF NOT EXISTS playlists (
        folder TEXT NOT NULL REFERENCES folders ON DELETE CASCADE, path TEXT NOT NULL,
        content BLOB NOT NULL, PRIMARY KEY(folder, path));
    CREATE TABLE IF NOT EXISTS scan_issues (
        folder TEXT NOT NULL REFERENCES folders ON DELETE CASCADE, path TEXT NOT NULL,
        reason TEXT NOT NULL, uncertain INTEGER NOT NULL, walk INTEGER NOT NULL,
        unsupported INTEGER NOT NULL);
)sql";

bool fail(QString *error, const QString &detail) {
    if (error)
        *error = detail;
    return false;
}

bool initialize(const SqliteStore &db, QString *error) {
    if (error)
        error->clear();
    return (db.isOpen() && db.exec(schema)) || fail(error, db.error());
}

QByteArray encodeTags(const TrackTags &tags) {
    const QJsonObject object{{u"title"_s, tags.title},
                             {u"artist"_s, tags.artist},
                             {u"album"_s, tags.album},
                             {u"albumArtist"_s, tags.albumArtist},
                             {u"genre"_s, tags.genre},
                             {u"fromYouTube"_s, tags.fromYouTube},
                             {u"track"_s, tags.trackNumber},
                             {u"disc"_s, tags.discNumber},
                             {u"compilation"_s, tags.compilation},
                             {u"sortArtist"_s, tags.sortArtist},
                             {u"sortTitle"_s, tags.sortTitle},
                             {u"sortAlbum"_s, tags.sortAlbum},
                             {u"sortAlbumArtist"_s, tags.sortAlbumArtist}};
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

TrackTags decodeTags(const QByteArray &bytes, LibraryKind kind) {
    const auto object = QJsonDocument::fromJson(bytes).object();
    TrackTags tags;
    tags.title = object.value(u"title"_s).toString();
    tags.artist = object.value(u"artist"_s).toString();
    tags.album = object.value(u"album"_s).toString();
    tags.albumArtist = object.value(u"albumArtist"_s).toString();
    tags.genre = object.value(u"genre"_s).toString();
    tags.fromYouTube = object.value(u"fromYouTube"_s).toBool();
    tags.trackNumber = object.value(u"track"_s).toInt();
    tags.discNumber = object.value(u"disc"_s).toInt();
    tags.compilation = object.value(u"compilation"_s).toBool();
    tags.sortArtist = object.value(u"sortArtist"_s).toString();
    tags.sortTitle = object.value(u"sortTitle"_s).toString();
    tags.sortAlbum = object.value(u"sortAlbum"_s).toString();
    tags.sortAlbumArtist = object.value(u"sortAlbumArtist"_s).toString();
    tags.kind = kind == LibraryKind::MusicVideo ? MediaKind::MusicVideo : MediaKind::Music;
    return tags;
}

bool mediaCandidate(const QFileInfo &info) {
    static const QStringList extensions{u"mp4"_s, u"m4v"_s,  u"mkv"_s, u"webm"_s, u"mov"_s,
                                        u"avi"_s, u"mpeg"_s, u"mpg"_s, u"wmv"_s,  u"ts"_s,
                                        u"mts"_s, u"flv"_s,  u"3gp"_s, u"ogv"_s};
    return musicAudioFormatForSuffix(info.suffix()).has_value() ||
           extensions.contains(info.suffix().toLower());
}

std::optional<LibraryItem> inspectItem(const QString &path, FolderKind folderKind,
                                       const LibraryReaders &readers, const ProbeResult &probe) {
    const QFileInfo info(path);
    const auto kind = libraryKindFor(probe, folderKind);
    if (!kind || probe.durationMs <= 0 || info.size() <= 0)
        return std::nullopt;
    const auto read = readers.tags(path, probe.container);
    LibraryItem item;
    item.contentHash = sha256File(path);
    item.id = libraryItemId(item.contentHash, path);
    if (item.id.isEmpty())
        return std::nullopt;
    item.path = path;
    item.kind = *kind;
    if (read)
        item.tags = read->tags;
    if (item.tags.title.isEmpty())
        item.tags.title = info.completeBaseName();
    item.tags.kind = *kind == LibraryKind::MusicVideo ? MediaKind::MusicVideo : MediaKind::Music;
    item.durationMs = probe.durationMs;
    item.sizeBytes = info.size();
    item.available = true;
    return item;
}

bool putItem(const SqliteStore &db, const QString &folder, const LibraryItem &item) {
    auto stmt = db.prepare("INSERT OR REPLACE INTO items VALUES(?, ?, ?, ?, ?, ?, ?, ?)");
    return stmt && SqliteStore::bind(stmt.get(), 1, folder) &&
           SqliteStore::bind(stmt.get(), 2, item.path) &&
           SqliteStore::bind(stmt.get(), 3, item.id) &&
           SqliteStore::bind(stmt.get(), 4, item.contentHash) &&
           SqliteStore::bind(stmt.get(), 5, static_cast<qint64>(item.kind)) &&
           SqliteStore::bind(stmt.get(), 6, encodeTags(item.tags)) &&
           SqliteStore::bind(stmt.get(), 7, item.durationMs) &&
           SqliteStore::bind(stmt.get(), 8, item.sizeBytes) &&
           sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool putFolder(const SqliteStore &db, const LibraryFolder &folder, const QString &volume) {
    auto stmt = db.prepare("INSERT INTO folders VALUES(?, ?, ?, ?) ON CONFLICT(path) DO UPDATE "
                           "SET video_kind=excluded.video_kind, available=excluded.available, "
                           "volume_root=excluded.volume_root");
    return stmt && SqliteStore::bind(stmt.get(), 1, folder.path) &&
           SqliteStore::bind(stmt.get(), 2, static_cast<qint64>(folder.kind)) &&
           SqliteStore::bind(stmt.get(), 3, qint64(folder.available)) &&
           SqliteStore::bind(stmt.get(), 4, volume) && sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool putPlaylist(const SqliteStore &db, const QString &folder, const QString &path,
                 const QByteArray &content) {
    auto stmt = db.prepare("INSERT INTO playlists VALUES(?, ?, ?)");
    return stmt && SqliteStore::bind(stmt.get(), 1, folder) &&
           SqliteStore::bind(stmt.get(), 2, path) && SqliteStore::bind(stmt.get(), 3, content) &&
           sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool deleteRows(const SqliteStore &db, const char *sql, const QString &path) {
    auto stmt = db.prepare(sql);
    return stmt && SqliteStore::bind(stmt.get(), 1, path) &&
           sqlite3_step(stmt.get()) == SQLITE_DONE;
}

QString absolute(const QString &path) {
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool inside(const QString &root, const QString &path) {
    return !root.isEmpty() && path != root &&
           path.startsWith(root.endsWith(u'/') ? root : root + u'/');
}

bool online(const QString &path, const QString &expectedRoot) {
    const QStorageInfo volume(path);
    return QFileInfo(path).isDir() && volume.isReady() &&
           (expectedRoot.isEmpty() || volume.rootPath() == expectedRoot);
}

} // namespace

QString libraryItemId(const QByteArray &contentHash, const QString &absolutePath) {
    return absolutePath.startsWith(u'/') && !absolutePath.contains(u'\0')
               ? cacheKey(contentHash, absolutePath)
               : QString();
}

namespace {
struct FolderKindEntry {
    FolderKind kind;
    QStringView key, label;
};
constexpr FolderKindEntry folderKinds[]{
    {FolderKind::Music, u"music", u"Music"},
    {FolderKind::MusicVideos, u"music-videos", u"Music videos"},
    {FolderKind::All, u"all", u"Music & Videos"},
    {FolderKind::Movies, u"movies", u"Movies (legacy)"},
};
} // namespace

std::optional<FolderKind> parseFolderKind(const QString &key) {
    for (const auto &entry : folderKinds)
        if (entry.key == key)
            return entry.kind;
    return std::nullopt;
}

QString folderKindKey(FolderKind kind) {
    for (const auto &entry : folderKinds)
        if (entry.kind == kind)
            return entry.key.toString();
    return {};
}

QString folderKindLabel(FolderKind kind) {
    for (const auto &entry : folderKinds)
        if (entry.kind == kind)
            return entry.label.toString();
    return {};
}

std::optional<LibraryKind> libraryKindFor(const ProbeResult &probe, FolderKind kind) {
    if (musicAudioFormat(probe).format)
        return kind == FolderKind::MusicVideos ? std::nullopt : std::optional{LibraryKind::Music};
    if (kind != FolderKind::Music && selectPrimaryStream(probe, StreamType::Video))
        return kind == FolderKind::Movies ? LibraryKind::Movie : LibraryKind::MusicVideo;
    return std::nullopt;
}

ProbeResult readMediaProbe(const LibraryReaders &readers, const QString &path, QString *error,
                           const MediaProcess &media) {
    if (readers.probe && !media.cancelled()) {
        if (error)
            error->clear();
        return readers.probe(path);
    }
    return probeWithDefaultCache(path, error, media);
}

LibraryIndex::LibraryIndex(const QString &dbPath, LibraryReaders readers, MediaProcess media)
    : m_dbPath(absolute(dbPath)), m_readers(std::move(readers)), m_media(media) {
    if (!m_readers.tags)
        m_readers.tags = readTags;
}

bool unsupportedLibraryAudioSuffix(const QString &suffix) {
    const auto ext = suffix.toLower();
    return ext == u"flac"_s || ext == u"ogg"_s || ext == u"opus"_s || ext == u"wma"_s ||
           ext == u"m4p"_s;
}

bool LibraryIndex::scanFolder(const QString &path, FolderKind kind, QString *error,
                              const LibraryScanReport &report, ItemOutcomes *outcomes) const {
    if (path.isEmpty() || path.contains(u'\0') || folderKindKey(kind).isEmpty())
        return fail(error, u"Invalid library folder or kind"_s);
    const auto folder = absolute(path);
    if (!QDir().mkpath(QFileInfo(m_dbPath).absolutePath()))
        return fail(error, u"Cannot create library database directory"_s);
    const SqliteStore db(m_dbPath);
    if (!initialize(db, error))
        return false;

    QString previousVolume;
    {
        auto stmt = db.prepare("SELECT volume_root FROM folders WHERE path=?");
        if (!stmt || !SqliteStore::bind(stmt.get(), 1, folder))
            return fail(error, db.error());
        const int rc = sqlite3_step(stmt.get());
        if (rc == SQLITE_ROW)
            previousVolume = SqliteStore::text(stmt.get(), 0);
        else if (rc != SQLITE_DONE)
            return fail(error, db.error());
    }
    const QStorageInfo volume(folder);
    if (!online(folder, previousVolume))
        return putFolder(db, {folder, kind, false}, previousVolume) || fail(error, db.error());
    if (!m_readers.probe && !m_media.runner &&
        QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty())
        return fail(error, ProcessResult{ProcessStatus::MissingExecutable}.message(
                               {.tool = u"ffprobe"_s, .step = u"library scan"_s, .file = folder}));
    ItemOutcomes walks, unreadable, skipped, unsupported;
    const auto files = detail::scanLocalPaths(folder, walks);

    QList<LibraryItem> indexed;
    QList<QPair<QString, QByteArray>> playlists;
    QList<QFileInfo> candidates;
    for (const auto &file : files) {
        QFileInfo info(file);
        const auto ext = info.suffix().toLower();
        if (unsupportedLibraryAudioSuffix(ext)) {
            unsupported.skip(file, file, info.completeBaseName(),
                             u"Unsupported audio format: %1"_s.arg(ext));
            continue;
        }
        if (detail::isPlaylist(info) ||
            (mediaCandidate(info) &&
             (kind != FolderKind::Music || musicAudioFormatForSuffix(info.suffix()))))
            candidates.append(std::move(info));
    }
    uint done = 0;
    const auto total = uint(candidates.size());
    for (const auto &info : candidates) {
        if (report && !report({done, total, info.fileName()}))
            return fail(error, u"Library scan cancelled"_s);
        const auto file = info.absoluteFilePath();
        if (detail::isPlaylist(info)) {
            QFile playlist(file);
            const auto bytes =
                playlist.open(QIODevice::ReadOnly) ? playlist.readAll() : QByteArray{};
            if (!playlist.isOpen() || playlist.error() != QFileDevice::NoError) {
                unreadable.skip(file, file, info.completeBaseName(), playlist.errorString());
            } else {
                const auto parsed = parseM3u8(bytes, info.absolutePath());
                if (isLocalPlaylist(parsed))
                    playlists.append({file, bytes});
                for (const auto &issue : parsed.issues)
                    skipped.skip(file, file, info.completeBaseName(),
                                 u"Unsupported playlist entry on line %1: %2"_s.arg(issue.line)
                                     .arg(issue.spelling));
            }
        } else {
            QString probeError;
            const auto probe = readMediaProbe(m_readers, file, &probeError, m_media);
            if (m_media.cancelled())
                return fail(error, u"Library scan cancelled"_s);
            if (!probeError.isEmpty()) {
                unreadable.skip(file, file, info.completeBaseName(), probeError);
            } else if (const auto item = inspectItem(file, kind, m_readers, probe)) {
                indexed.append(*item);
            } else if (!libraryKindFor(probe, FolderKind::All) || probe.durationMs <= 0) {
                auto diagnosis = musicAudioFormat(probe).compatibility.reason;
                if (diagnosis.isEmpty())
                    diagnosis = u"Unreadable or unsupported media"_s;
                auto *target = probe.container == Container::Unknown ? &unreadable : &unsupported;
                target->skip(file, file, info.completeBaseName(), diagnosis);
            } else if (libraryKindFor(probe, kind)) {
                unreadable.skip(file, file, info.completeBaseName(),
                                u"Cannot read media for fingerprinting"_s);
            }
        }
        ++done;
    }
    if (report && !report({done, total, {}}))
        return fail(error, u"Library scan cancelled"_s);
    if (!online(folder, volume.rootPath()))
        return putFolder(db, {folder, kind, false}, previousVolume) || fail(error, db.error());

    if (!db.exec("BEGIN IMMEDIATE"))
        return fail(error, db.error());
    if (!putFolder(db, {folder, kind, true}, volume.rootPath()) ||
        !deleteRows(db, "DELETE FROM scan_issues WHERE folder=?", folder))
        return fail(error, db.error()); // Closing the connection rolls back.
    const auto saveIssues = [&](const ItemOutcomes &items, bool uncertain, bool walk, bool format) {
        for (const auto &item : items.skipped) {
            auto stmt = db.prepare("INSERT INTO scan_issues VALUES(?, ?, ?, ?, ?, ?)");
            if (!stmt || !SqliteStore::bind(stmt.get(), 1, folder) ||
                !SqliteStore::bind(stmt.get(), 2, item.path) ||
                !SqliteStore::bind(stmt.get(), 3, item.reason) ||
                !SqliteStore::bind(stmt.get(), 4, qint64(uncertain)) ||
                !SqliteStore::bind(stmt.get(), 5, qint64(walk)) ||
                !SqliteStore::bind(stmt.get(), 6, qint64(format)) ||
                sqlite3_step(stmt.get()) != SQLITE_DONE)
                return false;
        }
        return true;
    };
    if (!saveIssues(walks, true, true, false) || !saveIssues(unreadable, true, false, false) ||
        !saveIssues(skipped, false, false, false) || !saveIssues(unsupported, false, false, true))
        return fail(error, db.error());
    const auto discardObserved = [&](const char *sql) { return deleteRows(db, sql, folder); };
    if (!discardObserved("DELETE FROM items WHERE folder=? AND NOT EXISTS "
                         "(SELECT 1 FROM scan_issues i WHERE i.folder=items.folder AND i.uncertain "
                         "AND (i.path=items.path OR (i.walk AND "
                         "substr(items.path,1,length(i.path)+1)=i.path||'/')))") ||
        !discardObserved(
            "DELETE FROM playlists WHERE folder=? AND NOT EXISTS "
            "(SELECT 1 FROM scan_issues i WHERE i.folder=playlists.folder AND i.uncertain "
            "AND (i.path=playlists.path OR (i.walk AND "
            "substr(playlists.path,1,length(i.path)+1)=i.path||'/')))"))
        return fail(error, db.error());
    for (const auto &item : indexed) {
        if (!putItem(db, folder, item))
            return fail(error, db.error());
    }
    for (const auto &[itemPath, content] : playlists) {
        if (!putPlaylist(db, folder, itemPath, content))
            return fail(error, db.error());
    }
    if (!db.exec("COMMIT"))
        return fail(error, db.error());
    if (outcomes) {
        outcomes->skipped.append(walks.skipped);
        outcomes->skipped.append(unreadable.skipped);
        outcomes->skipped.append(skipped.skipped);
        outcomes->skipped.append(unsupported.skipped);
    }
    return true;
}

bool LibraryIndex::removeFolder(const QString &path, QString *error) const {
    if (path.isEmpty() || path.contains(u'\0'))
        return fail(error, u"Invalid library folder"_s);
    if (!QDir().mkpath(QFileInfo(m_dbPath).absolutePath()))
        return fail(error, u"Cannot create library database directory"_s);
    const SqliteStore db(m_dbPath);
    return initialize(db, error) &&
           (deleteRows(db, "DELETE FROM folders WHERE path=?", absolute(path)) ||
            fail(error, db.error()));
}

std::optional<LibraryItem> LibraryIndex::indexFile(const QString &folder, const QString &path,
                                                   QString *error) const {
    const auto root = absolute(folder);
    const auto file = absolute(path);
    const auto canonicalRoot = QFileInfo(root).canonicalFilePath();
    const auto canonicalFile = QFileInfo(file).canonicalFilePath();
    if (!inside(canonicalRoot, canonicalFile) || !inside(root, file)) {
        fail(error, u"File is not inside the library folder"_s);
        return std::nullopt;
    }
    const SqliteStore db(m_dbPath);
    if (!initialize(db, error))
        return std::nullopt;
    FolderKind kind;
    {
        auto stmt = db.prepare("SELECT video_kind, volume_root FROM folders WHERE path=?");
        if (!stmt || !SqliteStore::bind(stmt.get(), 1, root) ||
            sqlite3_step(stmt.get()) != SQLITE_ROW ||
            !online(root, SqliteStore::text(stmt.get(), 1))) {
            fail(error, u"Library folder is not indexed or is offline"_s);
            return std::nullopt;
        }
        kind = static_cast<FolderKind>(sqlite3_column_int(stmt.get(), 0));
    }
    QString probeError;
    const auto probe = readMediaProbe(m_readers, file, &probeError, m_media);
    if (!probeError.isEmpty()) {
        fail(error, probeError);
        return std::nullopt;
    }
    auto item = inspectItem(file, kind, m_readers, probe);
    if (!item) {
        fail(error, u"Cannot read library item"_s);
        return std::nullopt;
    }
    if (!putItem(db, root, *item)) {
        fail(error, db.error());
        return std::nullopt;
    }
    item->folder = root;
    return item;
}

namespace {
std::optional<QList<LibraryFolder>> readFolders(const SqliteStore &db, QString *error,
                                                const LibraryReaders &readers) {
    auto stmt = db.prepare("SELECT path, video_kind, available, volume_root, "
                           "EXISTS (SELECT 1 FROM scan_issues WHERE folder=folders.path AND walk), "
                           "(SELECT count(*) FROM scan_issues WHERE folder=folders.path) "
                           "FROM folders ORDER BY path");
    QList<LibraryFolder> result;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        const auto path = SqliteStore::text(stmt.get(), 0);
        const auto volume = SqliteStore::text(stmt.get(), 3);
        const bool connected =
            (!volume.isEmpty() || sqlite3_column_int(stmt.get(), 2) != 0) &&
            (readers.available ? readers.available(path, volume) : online(path, volume));
        const bool incomplete = connected && sqlite3_column_int(stmt.get(), 4) != 0;
        result.append({path, static_cast<FolderKind>(sqlite3_column_int(stmt.get(), 1)), connected,
                       incomplete, uint(sqlite3_column_int(stmt.get(), 5))});
    }
    if (rc == SQLITE_DONE)
        return result;
    fail(error, db.error());
    return std::nullopt;
}

QHash<QString, bool> availabilityByFolder(const QList<LibraryFolder> &folders) {
    QHash<QString, bool> availability;
    for (const auto &folder : folders)
        availability.insert(folder.path, folder.available);
    return availability;
}

std::optional<QList<LibraryItem>>
readItems(const SqliteStore &db, const QHash<QString, bool> &availability, QString *error) {
    auto stmt = db.prepare("SELECT id, path, hash, kind, tags, duration, size, folder, "
                           "EXISTS (SELECT 1 FROM scan_issues i WHERE i.folder=items.folder AND "
                           "i.uncertain AND (i.path=items.path OR (i.walk AND "
                           "substr(items.path,1,length(i.path)+1)=i.path||'/'))) "
                           "FROM items ORDER BY path, folder");
    QList<LibraryItem> result;
    QHash<QString, qsizetype> positions;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        LibraryItem item;
        item.id = SqliteStore::text(stmt.get(), 0);
        item.folder = SqliteStore::text(stmt.get(), 7);
        item.available = availability.value(item.folder) && sqlite3_column_int(stmt.get(), 8) == 0;
        const auto position = positions.value(item.id, -1);
        if (position >= 0 && (result.at(position).available || !item.available))
            continue;
        item.path = SqliteStore::text(stmt.get(), 1);
        item.contentHash = SqliteStore::blob(stmt.get(), 2);
        item.kind = static_cast<LibraryKind>(sqlite3_column_int(stmt.get(), 3));
        item.tags = decodeTags(SqliteStore::blob(stmt.get(), 4), item.kind);
        item.durationMs = sqlite3_column_int64(stmt.get(), 5);
        item.sizeBytes = sqlite3_column_int64(stmt.get(), 6);
        if (position < 0) {
            positions.insert(item.id, result.size());
            result.append(std::move(item));
        } else {
            result[position] = std::move(item);
        }
    }
    if (rc == SQLITE_DONE)
        return result;
    fail(error, db.error());
    return std::nullopt;
}

std::optional<QList<LibraryPlaylist>>
readPlaylists(const SqliteStore &db, const QHash<QString, bool> &availability, QString *error) {
    auto stmt =
        db.prepare("SELECT path, content, folder, EXISTS (SELECT 1 FROM scan_issues i "
                   "WHERE i.folder=playlists.folder AND i.uncertain AND (i.path=playlists.path "
                   "OR (i.walk AND substr(playlists.path,1,length(i.path)+1)=i.path||'/'))) "
                   "FROM playlists ORDER BY path, folder");
    QList<LibraryPlaylist> result;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        const auto path = SqliteStore::text(stmt.get(), 0);
        const bool available = availability.value(SqliteStore::text(stmt.get(), 2)) &&
                               sqlite3_column_int(stmt.get(), 3) == 0;
        const bool duplicate = !result.isEmpty() && result.last().path == path;
        if (duplicate && (result.last().available || !available))
            continue;
        const auto content = SqliteStore::blob(stmt.get(), 1);
        LibraryPlaylist row{path, parseM3u8(content, QFileInfo(path).absolutePath()), available,
                            SqliteStore::text(stmt.get(), 2)};
        if (duplicate)
            result.last() = std::move(row);
        else
            result.append(std::move(row));
    }
    if (rc == SQLITE_DONE)
        return result;
    fail(error, db.error());
    return std::nullopt;
}
} // namespace

std::optional<QList<LibraryFolder>> LibraryIndex::folders(QString *error) const {
    if (!QDir().mkpath(QFileInfo(m_dbPath).absolutePath())) {
        fail(error, u"Cannot create library database directory"_s);
        return std::nullopt;
    }
    const SqliteStore db(m_dbPath);
    return initialize(db, error) ? readFolders(db, error, m_readers) : std::nullopt;
}

std::optional<QList<LibraryItem>> LibraryIndex::items(QString *error) const {
    const SqliteStore db(m_dbPath);
    if (!initialize(db, error))
        return std::nullopt;
    if (!db.exec("BEGIN")) {
        fail(error, db.error());
        return std::nullopt;
    }
    const auto rows = readFolders(db, error, m_readers);
    return rows ? readItems(db, availabilityByFolder(*rows), error) : std::nullopt;
}

std::optional<QList<LibraryPlaylist>> LibraryIndex::playlists(QString *error) const {
    auto all = snapshot(error);
    if (!all)
        return std::nullopt;
    return std::move(all->playlists);
}

std::optional<LibrarySnapshot> LibraryIndex::snapshot(QString *error) const {
    if (m_readers.beginSnapshot && !m_readers.beginSnapshot(error))
        return std::nullopt;
    if (!QDir().mkpath(QFileInfo(m_dbPath).absolutePath())) {
        fail(error, u"Cannot create library database directory"_s);
        return std::nullopt;
    }
    const SqliteStore db(m_dbPath);
    if (!initialize(db, error))
        return std::nullopt;
    if (!db.exec("BEGIN")) {
        fail(error, db.error());
        return std::nullopt;
    }
    auto folders = readFolders(db, error, m_readers);
    if (!folders)
        return std::nullopt;
    const auto availability = availabilityByFolder(*folders);
    auto items = readItems(db, availability, error);
    auto lists = items ? readPlaylists(db, availability, error) : std::nullopt;
    if (!lists)
        return std::nullopt;
    auto stmt = db.prepare(
        "SELECT path, reason, unsupported FROM scan_issues ORDER BY folder, path, reason");
    ItemOutcomes outcomes;
    QSet<QString> unsupportedPaths;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        const auto path = SqliteStore::text(stmt.get(), 0);
        outcomes.skip(path, path, QFileInfo(path).completeBaseName(),
                      SqliteStore::text(stmt.get(), 1));
        if (sqlite3_column_int(stmt.get(), 2) != 0)
            unsupportedPaths.insert(path);
    }
    if (rc != SQLITE_DONE) {
        fail(error, db.error());
        return std::nullopt;
    }
    return LibrarySnapshot{std::move(*folders), std::move(*items), std::move(*lists),
                           std::move(outcomes), std::move(unsupportedPaths)};
}

} // namespace iput::core
