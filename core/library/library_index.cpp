// SPDX-License-Identifier: GPL-3.0-or-later
#include "library/library_index.h"
#include "library/local_scan.h"
#include "library/sqlite_store.h"
#include "files/media_generation.h"
#include "media/conversion_cache.h"
#include "media/compatibility.h"
#include "media/primary_stream.h"
#include "media/probe_cache.h"

#include <QDir>
#include <QDateTime>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <algorithm>
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>

#include <utility>
#include <variant>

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
    CREATE TABLE IF NOT EXISTS index_clock (generation INTEGER NOT NULL);
    CREATE TABLE IF NOT EXISTS library_exclusions (
        path TEXT NOT NULL, hash BLOB NOT NULL, PRIMARY KEY(path, hash));
    CREATE TABLE IF NOT EXISTS library_edit_ids (
        old_id TEXT PRIMARY KEY, new_id TEXT NOT NULL);
    CREATE TABLE IF NOT EXISTS library_tree_observations (
        folder TEXT PRIMARY KEY REFERENCES folders ON DELETE CASCADE, stamp BLOB NOT NULL);
    CREATE TABLE IF NOT EXISTS library_added (
        folder TEXT NOT NULL REFERENCES folders ON DELETE CASCADE, path TEXT NOT NULL,
        added INTEGER NOT NULL, PRIMARY KEY(folder, path));
    CREATE INDEX IF NOT EXISTS library_added_path ON library_added(path);
    INSERT INTO index_clock SELECT 0 WHERE NOT EXISTS (SELECT 1 FROM index_clock);
)sql";

bool fail(QString *error, const QString &detail) {
    if (error)
        *error = detail;
    return false;
}

std::optional<LibraryExclusions> readExclusions(const SqliteStore &db) {
    auto query = db.prepare("SELECT path,hash FROM library_exclusions");
    if (!query) {
        auto legacy = db.prepare("SELECT 1 FROM sqlite_master WHERE name='library_exclusions'");
        return legacy && sqlite3_step(legacy.get()) == SQLITE_DONE
                   ? std::optional(LibraryExclusions{})
                   : std::nullopt;
    }
    LibraryExclusions exclusions;
    int rc;
    while ((rc = sqlite3_step(query.get())) == SQLITE_ROW)
        exclusions.insert({SqliteStore::text(query.get(), 0), SqliteStore::blob(query.get(), 1)});
    return rc == SQLITE_DONE ? std::optional(std::move(exclusions)) : std::nullopt;
}

bool writeExclusion(const SqliteStore &db, const char *sql, const QString &path,
                    const QByteArray &hash) {
    auto query = db.prepare(sql);
    return query && SqliteStore::bind(query.get(), 1, path) &&
           SqliteStore::bind(query.get(), 2, hash) && sqlite3_step(query.get()) == SQLITE_DONE;
}

bool recordEditedId(const SqliteStore &db, const QString &before, const QString &after) {
    if (before == after)
        return true;
    auto remove = db.prepare("DELETE FROM library_edit_ids WHERE old_id=?");
    if (!remove || !SqliteStore::bind(remove.get(), 1, after) ||
        sqlite3_step(remove.get()) != SQLITE_DONE)
        return false;
    auto redirects = db.prepare("UPDATE library_edit_ids SET new_id=? WHERE new_id=?");
    auto edge = db.prepare("INSERT OR REPLACE INTO library_edit_ids VALUES(?,?)");
    return redirects && SqliteStore::bind(redirects.get(), 1, after) &&
           SqliteStore::bind(redirects.get(), 2, before) &&
           sqlite3_step(redirects.get()) == SQLITE_DONE && edge &&
           SqliteStore::bind(edge.get(), 1, before) && SqliteStore::bind(edge.get(), 2, after) &&
           sqlite3_step(edge.get()) == SQLITE_DONE;
}

std::optional<bool> hasColumn(const SqliteStore &db, const char *columns, QStringView name) {
    auto rows = db.prepare(columns);
    if (!rows)
        return std::nullopt;
    int rc;
    while ((rc = sqlite3_step(rows.get())) == SQLITE_ROW)
        if (SqliteStore::text(rows.get(), 1) == name)
            return true;
    return rc == SQLITE_DONE ? std::optional(false) : std::nullopt;
}

bool ensureColumn(const SqliteStore &db, const char *columns, const QString &name,
                  const char *alter, bool *added = nullptr) {
    const auto exists = hasColumn(db, columns, name);
    if (!exists)
        return false;
    if (*exists)
        return true;
    if (added)
        *added = true;
    return db.exec(alter);
}

qint64 reachableFileDate(const QString &path, bool rootOnline) {
    if (sourceStatusFor(path, rootOnline) != SourceStatus::Available)
        return 0;
    const auto modified = QFileInfo(path).lastModified();
    return modified.isValid() ? modified.toSecsSinceEpoch() : 0;
}

bool online(const QString &path, const QString &expectedRoot);

bool putAddedDate(const SqliteStore &db, const QString &folder, const QString &path, qint64 date) {
    auto row = db.prepare("INSERT INTO library_added(folder,path,added) VALUES(?,?,?) "
                          "ON CONFLICT(folder,path) DO UPDATE SET added=excluded.added");
    return row && SqliteStore::bind(row.get(), 1, folder) &&
           SqliteStore::bind(row.get(), 2, path) && SqliteStore::bind(row.get(), 3, date) &&
           sqlite3_step(row.get()) == SQLITE_DONE;
}

bool backfillAddedDates(const SqliteStore &db) {
    auto folders =
        db.prepare("SELECT path,volume_root FROM folders WHERE EXISTS "
                   "(SELECT 1 FROM items LEFT JOIN library_added d ON d.folder=items.folder AND "
                   "d.path=items.path WHERE items.folder=folders.path AND COALESCE(d.added,0)=0)");
    if (!folders)
        return false;
    int rc;
    QStringList connected;
    while ((rc = sqlite3_step(folders.get())) == SQLITE_ROW) {
        const auto folder = SqliteStore::text(folders.get(), 0);
        if (online(folder, SqliteStore::text(folders.get(), 1)))
            connected.append(folder);
    }
    if (rc != SQLITE_DONE)
        return false;
    for (const auto &folder : connected) {
        auto rows = db.prepare(
            "SELECT items.path FROM items LEFT JOIN library_added d ON d.folder=items.folder "
            "AND d.path=items.path WHERE items.folder=? AND COALESCE(d.added,0)=0");
        if (!rows || !SqliteStore::bind(rows.get(), 1, folder))
            return false;
        QList<QPair<QString, qint64>> dates;
        while ((rc = sqlite3_step(rows.get())) == SQLITE_ROW) {
            const auto path = SqliteStore::text(rows.get(), 0);
            const auto date = libraryAddedAt(0, {}, reachableFileDate(path, true), 0, false);
            if (date > 0)
                dates.append({path, date});
        }
        if (rc != SQLITE_DONE)
            return false;
        for (const auto &[path, date] : dates)
            if (!putAddedDate(db, folder, path, date))
                return false;
    }
    return true;
}

bool initialize(const SqliteStore &db, QString *error) {
    if (error)
        error->clear();
    bool issueGenerationAdded = false;
    bool addedScanMarker = false;
    return (db.isOpen() && db.exec("BEGIN IMMEDIATE") && db.exec(schema) &&
            ensureColumn(
                db, "PRAGMA table_info(folders)", u"scan_policy_key"_s,
                "ALTER TABLE folders ADD COLUMN scan_policy_key TEXT NOT NULL DEFAULT ''") &&
            ensureColumn(db, "PRAGMA table_info(items)", u"generation"_s,
                         "ALTER TABLE items ADD COLUMN generation INTEGER NOT NULL DEFAULT 0") &&
            ensureColumn(
                db, "PRAGMA table_info(playlists)", u"generation"_s,
                "ALTER TABLE playlists ADD COLUMN generation INTEGER NOT NULL DEFAULT 0") &&
            ensureColumn(
                db, "PRAGMA table_info(items)", u"scan_available"_s,
                "ALTER TABLE items ADD COLUMN scan_available INTEGER NOT NULL DEFAULT 1") &&
            ensureColumn(db, "PRAGMA table_info(folders)", u"added_scan_complete"_s,
                         "ALTER TABLE folders ADD COLUMN added_scan_complete INTEGER NOT NULL "
                         "DEFAULT 0",
                         &addedScanMarker) &&
            (!addedScanMarker ||
             db.exec("UPDATE folders SET added_scan_complete=EXISTS "
                     "(SELECT 1 FROM library_tree_observations WHERE folder=folders.path)")) &&
            ensureColumn(
                db, "PRAGMA table_info(playlists)", u"scan_available"_s,
                "ALTER TABLE playlists ADD COLUMN scan_available INTEGER NOT NULL DEFAULT 1") &&
            ensureColumn(db, "PRAGMA table_info(scan_issues)", u"generation"_s,
                         "ALTER TABLE scan_issues ADD COLUMN generation INTEGER NOT NULL DEFAULT 0",
                         &issueGenerationAdded) &&
            ensureColumn(db, "PRAGMA table_info(scan_issues)", u"kind"_s,
                         "ALTER TABLE scan_issues ADD COLUMN kind TEXT NOT NULL DEFAULT ''") &&
            (!issueGenerationAdded ||
             db.exec("UPDATE scan_issues SET generation=(SELECT generation FROM index_clock)")) &&
            backfillAddedDates(db) && db.exec("COMMIT")) ||
           fail(error, db.error());
}

std::optional<qint64> generation(const SqliteStore &db, bool advance = false) {
    auto stmt =
        db.prepare(advance ? "UPDATE index_clock SET generation=generation+1 RETURNING generation"
                           : "SELECT generation FROM index_clock");
    if (!stmt || sqlite3_step(stmt.get()) != SQLITE_ROW)
        return std::nullopt;
    const auto value = sqlite3_column_int64(stmt.get(), 0);
    return sqlite3_step(stmt.get()) == SQLITE_DONE ? std::optional<qint64>(value) : std::nullopt;
}

QByteArray encodeTags(const TrackTags &tags) {
    const QJsonObject object{{u"title"_s, tags.title},
                             {u"artists"_s, QJsonArray::fromStringList(tags.artists)},
                             {u"album"_s, tags.album},
                             {u"albumArtists"_s, QJsonArray::fromStringList(tags.albumArtists)},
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

QStringList decodeCredits(const QJsonObject &object, const QString &key, const QString &legacy) {
    if (!object.value(key).isArray())
        return singleCredit(object.value(legacy).toString());
    QStringList result;
    for (const auto &value : object.value(key).toArray()) {
        if (value.isString())
            result.append(value.toString());
    }
    return result;
}

TrackTags decodeTags(const QByteArray &bytes, LibraryKind kind) {
    const auto object = QJsonDocument::fromJson(bytes).object();
    TrackTags tags;
    tags.title = object.value(u"title"_s).toString();
    tags.artists = decodeCredits(object, u"artists"_s, u"artist"_s);
    tags.album = object.value(u"album"_s).toString();
    tags.albumArtists = decodeCredits(object, u"albumArtists"_s, u"albumArtist"_s);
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
    return libraryMusicSuffix(info.suffix()) || extensions.contains(info.suffix().toLower());
}

std::optional<LibraryItem> inspectGeneration(const QString &path, const QString &descriptorPath,
                                             qint64 size, FolderKind folderKind,
                                             const LibraryReaders &readers,
                                             const ProbeResult &probe,
                                             const ReportReadBytes &progress) {
    const QFileInfo info(path);
    const auto kind = libraryKindFor(probe, folderKind);
    if (!kind || probe.durationMs <= 0 || size <= 0)
        return std::nullopt;
    const auto read = readers.tags ? readers.tags(path, probe.container)
                                   : readTags(descriptorPath, probe.container);
    LibraryItem item;
    item.contentHash = sha256FileProgress(descriptorPath, progress);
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
    item.sizeBytes = size;
    item.available = true;
    item.sourceStatus = SourceStatus::Available;
    return item;
}

using InspectionFailure = std::variant<MediaError, ScanIssueKind>;

struct ItemInspection {
    ProbeResult probe;
    std::optional<LibraryItem> item;
    std::optional<InspectionFailure> error;
};

ScanIssueKind scanClassification(bool uncertain, bool walk, bool unsupported) {
    return walk          ? ScanIssueKind::Directory
           : unsupported ? ScanIssueKind::UnsupportedAudio
           : uncertain   ? ScanIssueKind::Unreadable
                         : ScanIssueKind::PlaylistEntry;
}

QString scanIssueKey(ScanIssueKind classification) {
    switch (classification) {
    case ScanIssueKind::Directory:
        return u"directory"_s;
    case ScanIssueKind::UnsupportedAudio:
        return u"unsupported-audio"_s;
    case ScanIssueKind::PlaylistEntry:
        return u"playlist-entry"_s;
    case ScanIssueKind::MediaOpen:
        return u"media-open"_s;
    case ScanIssueKind::MediaChanged:
        return u"media-changed"_s;
    case ScanIssueKind::Unreadable:
        return u"unreadable"_s;
    }
    return {};
}

QString scanIssueReason(QStringView key, ScanIssueKind classification) {
    if (const auto media = mediaFailureFromKey(key))
        return userReason(*media, MediaOperation::Scan);
    for (auto kind :
         {ScanIssueKind::Directory, ScanIssueKind::UnsupportedAudio, ScanIssueKind::PlaylistEntry,
          ScanIssueKind::MediaOpen, ScanIssueKind::MediaChanged})
        if (key == scanIssueKey(kind))
            return userReason(kind, MediaOperation::Scan);
    return userReason(classification, MediaOperation::Scan);
}

QString inspectionFailureKey(const InspectionFailure &failure) {
    if (const auto media = std::get_if<MediaError>(&failure))
        return mediaFailureKey(media->kind);
    return scanIssueKey(std::get<ScanIssueKind>(failure));
}

ItemInspection inspectItem(const QString &path, FolderKind kind, const LibraryReaders &readers,
                           const MediaProcess &media, const ReportReadBytes &progress = {}) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        OpenMediaGeneration generation(path);
        if (!generation.identity)
            return {{}, {}, attempt ? ScanIssueKind::MediaChanged : ScanIssueKind::MediaOpen};
        const auto descriptor = generation.descriptorPath();
        ItemInspection inspected;
        std::optional<MediaError> probeError;
        inspected.probe = readers.probe
                              ? readers.probe(path)
                              : probeWithDefaultCache(path, descriptor, &probeError, media);
        if (probeError)
            inspected.error = std::move(*probeError);
        if (!inspected.error && !media.cancelled())
            inspected.item = inspectGeneration(path, descriptor, generation.identity->size, kind,
                                               readers, inspected.probe, progress);
        if (generation.unchanged() || media.cancelled())
            return inspected;
    }
    return {{}, {}, ScanIssueKind::MediaChanged};
}

bool putItem(const SqliteStore &db, const QString &folder, const LibraryItem &item, qint64 stamp,
             qint64 replaceThrough) {
    auto stmt = db.prepare("INSERT INTO items(folder,path,id,hash,kind,tags,duration,size,"
                           "generation,scan_available) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, 1) "
                           "ON CONFLICT(folder,path) DO UPDATE SET id=excluded.id, "
                           "hash=excluded.hash, kind=excluded.kind, tags=excluded.tags, "
                           "duration=excluded.duration, size=excluded.size, "
                           "generation=excluded.generation, scan_available=1 "
                           "WHERE items.generation<=?");
    return stmt && SqliteStore::bind(stmt.get(), 1, folder) &&
           SqliteStore::bind(stmt.get(), 2, item.path) &&
           SqliteStore::bind(stmt.get(), 3, item.id) &&
           SqliteStore::bind(stmt.get(), 4, item.contentHash) &&
           SqliteStore::bind(stmt.get(), 5, static_cast<qint64>(item.kind)) &&
           SqliteStore::bind(stmt.get(), 6, encodeTags(item.tags)) &&
           SqliteStore::bind(stmt.get(), 7, item.durationMs) &&
           SqliteStore::bind(stmt.get(), 8, item.sizeBytes) &&
           SqliteStore::bind(stmt.get(), 9, stamp) &&
           SqliteStore::bind(stmt.get(), 10, replaceThrough) &&
           sqlite3_step(stmt.get()) == SQLITE_DONE &&
           putAddedDate(db, folder, item.path, item.addedAt);
}

bool putFolder(const SqliteStore &db, const LibraryFolder &folder, const QString &volume) {
    auto stmt =
        db.prepare("INSERT INTO folders(path,video_kind,available,volume_root,scan_policy_key) "
                   "VALUES(?, ?, ?, ?, ?) ON CONFLICT(path) DO UPDATE "
                   "SET video_kind=excluded.video_kind, available=excluded.available, "
                   "volume_root=excluded.volume_root, "
                   "scan_policy_key=CASE WHEN excluded.scan_policy_key<>'' OR "
                   "folders.video_kind<>excluded.video_kind THEN excluded.scan_policy_key "
                   "ELSE folders.scan_policy_key END");
    return stmt && SqliteStore::bind(stmt.get(), 1, folder.path) &&
           SqliteStore::bind(stmt.get(), 2, static_cast<qint64>(folder.kind)) &&
           SqliteStore::bind(stmt.get(), 3, qint64(folder.available)) &&
           SqliteStore::bind(stmt.get(), 4, volume) &&
           SqliteStore::bind(stmt.get(), 5,
                             folder.scanPolicyKey.isNull() ? u""_s : folder.scanPolicyKey) &&
           sqlite3_step(stmt.get()) == SQLITE_DONE;
}

bool putPlaylist(const SqliteStore &db, const QString &folder, const QString &path,
                 const QByteArray &content, qint64 stamp, qint64 replaceThrough) {
    auto stmt = db.prepare("INSERT INTO playlists VALUES(?, ?, ?, ?, 1) "
                           "ON CONFLICT(folder,path) DO UPDATE SET content=excluded.content, "
                           "generation=excluded.generation, scan_available=1 "
                           "WHERE playlists.generation<=?");
    return stmt && SqliteStore::bind(stmt.get(), 1, folder) &&
           SqliteStore::bind(stmt.get(), 2, path) && SqliteStore::bind(stmt.get(), 3, content) &&
           SqliteStore::bind(stmt.get(), 4, stamp) &&
           SqliteStore::bind(stmt.get(), 5, replaceThrough) &&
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
           ::access(QFile::encodeName(path).constData(), R_OK | X_OK) == 0 &&
           (expectedRoot.isEmpty() || volume.rootPath() == expectedRoot);
}

using AddedDates = QHash<QString, qint64>;

std::optional<AddedDates> readAddedDates(const SqliteStore &db) {
    auto rows = db.prepare(
        "SELECT path,COALESCE(MIN(NULLIF(added,0)),0) FROM "
        "(SELECT path,added FROM library_added UNION ALL SELECT path,0 FROM items) GROUP BY path");
    AddedDates dates;
    int rc = SQLITE_ERROR;
    while (rows && (rc = sqlite3_step(rows.get())) == SQLITE_ROW)
        dates.insert(SqliteStore::text(rows.get(), 0), sqlite3_column_int64(rows.get(), 1));
    return rc == SQLITE_DONE ? std::optional(std::move(dates)) : std::nullopt;
}

std::optional<AddedDates> readAddedDate(const SqliteStore &db, const QString &folder,
                                        const QString &path) {
    auto row = db.prepare("SELECT COALESCE(MIN(NULLIF(added,0)),0),count(*) FROM "
                          "(SELECT added FROM library_added WHERE path=? UNION ALL "
                          "SELECT 0 FROM items WHERE folder=? AND path=?)");
    if (!row || !SqliteStore::bind(row.get(), 1, path) ||
        !SqliteStore::bind(row.get(), 2, folder) || !SqliteStore::bind(row.get(), 3, path) ||
        sqlite3_step(row.get()) != SQLITE_ROW)
        return std::nullopt;
    AddedDates dates;
    if (sqlite3_column_int64(row.get(), 1) > 0)
        dates.insert(path, sqlite3_column_int64(row.get(), 0));
    return sqlite3_step(row.get()) == SQLITE_DONE ? std::optional(std::move(dates)) : std::nullopt;
}

std::optional<bool> firstAddedScan(const SqliteStore &db, const QString &folder) {
    auto row = db.prepare("SELECT added_scan_complete FROM folders WHERE path=?");
    if (!row || !SqliteStore::bind(row.get(), 1, folder))
        return std::nullopt;
    const auto rc = sqlite3_step(row.get());
    if (rc == SQLITE_DONE)
        return true;
    return rc == SQLITE_ROW ? std::optional(sqlite3_column_int(row.get(), 0) == 0) : std::nullopt;
}

void assignAddedDate(LibraryItem &item, const AddedDates &previous,
                     const QHash<QByteArray, qint64> &moved, qint64 observedAt, bool firstScan) {
    const auto prior = previous.constFind(item.path);
    const auto renamed = moved.constFind(item.contentHash);
    item.addedAt = libraryAddedAt(prior == previous.cend() ? std::nullopt : std::optional(*prior),
                                  renamed == moved.cend() ? std::nullopt : std::optional(*renamed),
                                  reachableFileDate(item.path, true), observedAt, firstScan);
}

} // namespace

qint64 libraryAddedAt(std::optional<qint64> previous, std::optional<qint64> moved, qint64 fileDate,
                      qint64 observedAt, bool firstScan) {
    const auto retained = previous ? previous : moved;
    if (retained)
        return *retained > 0 ? *retained : fileDate;
    return firstScan ? fileDate : observedAt;
}

SourceStatus sourceStatusFor(const QString &path, bool rootOnline) {
    if (!rootOnline)
        return SourceStatus::Offline;
    if (path.contains(u'\0'))
        return SourceStatus::Unreadable;
    const auto native = QFile::encodeName(path);
    struct stat file{};
    if (::stat(native.constData(), &file) != 0)
        return errno == ENOENT ? SourceStatus::Missing : SourceStatus::Unreadable;
    return S_ISREG(file.st_mode) && ::access(native.constData(), R_OK) == 0
               ? SourceStatus::Available
               : SourceStatus::Unreadable;
}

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

std::optional<LibraryKind> classifyLibraryMedia(MediaKind media, FolderKind folder) {
    if (media == MediaKind::Music)
        return folder == FolderKind::MusicVideos ? std::nullopt : std::optional{LibraryKind::Music};
    if (folder == FolderKind::Music)
        return std::nullopt;
    return folder == FolderKind::Movies ? LibraryKind::Movie : LibraryKind::MusicVideo;
}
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
    if (musicAudioFormat(probe).format || convertibleMusic(probe))
        return classifyLibraryMedia(MediaKind::Music, kind);
    if (selectPrimaryStream(probe, StreamType::Video))
        return classifyLibraryMedia(MediaKind::MusicVideo, kind);
    return std::nullopt;
}

bool folderAllowsLibraryKind(FolderKind folder, LibraryKind item) {
    const auto media = item == LibraryKind::Music ? MediaKind::Music : MediaKind::MusicVideo;
    return classifyLibraryMedia(media, folder) == item;
}

ProbeResult readMediaProbe(const LibraryReaders &readers, const QString &path,
                           std::optional<MediaError> *error, const MediaProcess &media) {
    if (readers.probe && !media.cancelled()) {
        if (error)
            error->reset();
        return readers.probe(path);
    }
    return probeWithDefaultCache(path, error, media);
}

LibraryIndex::LibraryIndex(const QString &dbPath, LibraryReaders readers, MediaProcess media,
                           bool readOnly, const QStringList &excluded,
                           std::optional<LibraryFolderKinds> configured)
    : m_dbPath(absolute(dbPath)), m_readers(std::move(readers)), m_media(media),
      m_readOnly(readOnly), m_policy(excluded), m_configured(std::move(configured)) {}

bool unsupportedLibraryAudioSuffix(const QString &suffix) {
    const auto ext = suffix.toLower();
    return ext == u"ogg"_s || ext == u"opus"_s || ext == u"wma"_s || ext == u"m4p"_s;
}

bool libraryMusicSuffix(const QString &suffix) {
    return musicAudioFormatForSuffix(suffix).has_value() || convertibleMusicSuffix(suffix);
}

QString libraryScanIssueReason(QStringView key) {
    return scanIssueReason(key, ScanIssueKind::Unreadable);
}

bool LibraryIndex::prepare(QString *error) const {
    if (!QDir().mkpath(QFileInfo(m_dbPath).absolutePath()))
        return fail(error, u"Cannot create library database directory"_s);
    return initialize(SqliteStore(m_dbPath), error);
}

bool LibraryIndex::reconcileFolders(const QSet<QString> &desired, QString *error) const {
    if (!prepare(error))
        return false;
    const SqliteStore db(m_dbPath);
    if (!db.exec("BEGIN IMMEDIATE"))
        return fail(error, db.error());
    QStringList removed;
    {
        auto stmt = db.prepare("SELECT path FROM folders");
        int rc = SQLITE_ERROR;
        while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
            const auto folder = SqliteStore::text(stmt.get(), 0);
            if (!desired.contains(folder))
                removed.append(folder);
        }
        if (rc != SQLITE_DONE)
            return fail(error, db.error());
    }
    for (const auto &folder : removed)
        if (!deleteRows(db, "DELETE FROM folders WHERE path=?", folder))
            return fail(error, db.error());
    return db.exec("COMMIT") || fail(error, db.error());
}

namespace {
bool inListedDirectory(const QString &path, const QSet<QString> &listed) {
    return listed.contains(QFileInfo(path).absolutePath());
}

bool directoryConfirmedAbsent(const QString &directory, const QString &folder,
                              const QSet<QString> &listed, const QSet<QString> &walkFailures) {
    auto child = directory;
    while (inside(folder, child)) {
        if (walkFailures.contains(child) || listed.contains(child))
            return false;
        const auto parent = QFileInfo(child).absolutePath();
        // An observed directory was either listed or recorded as a walk failure.
        if (listed.contains(parent))
            return true;
        child = parent;
    }
    return false;
}

std::optional<QHash<QByteArray, qint64>>
removeMissingAddedDates(const SqliteStore &db, const QString &folder, qint64 start,
                        const QSet<QString> &listed, const QSet<QString> &walkFailures) {
    auto rows = db.prepare(
        "SELECT d.path,items.hash,d.added,EXISTS "
        "(SELECT 1 FROM scan_issues i WHERE i.folder=d.folder AND i.path=d.path AND i.uncertain) "
        "FROM library_added d LEFT JOIN items ON items.folder=d.folder AND items.path=d.path "
        "WHERE d.folder=? AND (items.generation IS NULL OR items.generation<=?)");
    if (!rows || !SqliteStore::bind(rows.get(), 1, folder) ||
        !SqliteStore::bind(rows.get(), 2, start))
        return std::nullopt;
    QHash<QByteArray, qint64> dates;
    QStringList removed;
    int rc;
    while ((rc = sqlite3_step(rows.get())) == SQLITE_ROW) {
        const auto path = SqliteStore::text(rows.get(), 0);
        const auto parent = QFileInfo(path).absolutePath();
        if ((!((listed.contains(parent) && sqlite3_column_int(rows.get(), 3) == 0) ||
               directoryConfirmedAbsent(parent, folder, listed, walkFailures))) ||
            sourceStatusFor(path, true) != SourceStatus::Missing)
            continue;
        removed.append(path);
        const auto hash = SqliteStore::blob(rows.get(), 1);
        if (hash.isEmpty())
            continue;
        const auto date = sqlite3_column_int64(rows.get(), 2);
        const auto prior = dates.constFind(hash);
        if (prior == dates.cend() || (*prior == 0 && date > 0) || (date > 0 && date < *prior))
            dates.insert(hash, date);
    }
    if (rc != SQLITE_DONE)
        return std::nullopt;
    auto drop = db.prepare("DELETE FROM library_added WHERE folder=? AND path=?");
    if (!drop || !SqliteStore::bind(drop.get(), 1, folder))
        return std::nullopt;
    for (const auto &path : removed)
        if (sqlite3_reset(drop.get()) != SQLITE_OK || !SqliteStore::bind(drop.get(), 2, path) ||
            sqlite3_step(drop.get()) != SQLITE_DONE)
            return std::nullopt;
    return dates;
}

bool reconcileScannedPaths(const SqliteStore &db, const QString &folder, qint64 start,
                           const QSet<QString> &listed, const QSet<QString> &walkFailures,
                           const LibraryPolicy &policy, const char *query, const char *drop,
                           const char *unavailable) {
    QStringList removed, unknown;
    {
        auto rows = db.prepare(query);
        if (!rows || !SqliteStore::bind(rows.get(), 1, folder) ||
            !SqliteStore::bind(rows.get(), 2, start))
            return false;
        int rc;
        while ((rc = sqlite3_step(rows.get())) == SQLITE_ROW) {
            const auto path = SqliteStore::text(rows.get(), 0);
            const auto parent = QFileInfo(path).absolutePath();
            const bool parentListed = listed.contains(parent);
            if (policy.excludes(path, folder) ||
                (parentListed && sqlite3_column_int(rows.get(), 1) == 0) ||
                directoryConfirmedAbsent(parent, folder, listed, walkFailures))
                removed.append(path);
            else if (!parentListed)
                unknown.append(path);
        }
        if (rc != SQLITE_DONE)
            return false;
    }
    const auto apply = [&](const QStringList &paths, const char *sql) {
        auto stmt = db.prepare(sql);
        if (!stmt || !SqliteStore::bind(stmt.get(), 1, folder))
            return false;
        for (const auto &path : paths)
            if (sqlite3_reset(stmt.get()) != SQLITE_OK || !SqliteStore::bind(stmt.get(), 2, path) ||
                sqlite3_step(stmt.get()) != SQLITE_DONE)
                return false;
        return true;
    };
    return apply(removed, drop) && apply(unknown, unavailable);
}

bool recordPlaylistIssues(const QFileInfo &info, const PlaylistReadResult &parsed,
                          ItemOutcomes &unreadable, ItemOutcomes &skipped) {
    bool readable = true;
    const auto path = info.absoluteFilePath();
    const auto name = info.completeBaseName();
    for (const auto &issue : parsed.issues) {
        if (classifyPlaylistEntry(playlistIssueEvidence(issue.kind)) ==
            PlaylistEntryClass::Uncertain) {
            readable = false;
            unreadable.skip(path, path, name,
                            u"Unreadable playlist text on line %1"_s.arg(issue.line));
        } else {
            skipped.skip(
                path, path, name,
                u"Unsupported playlist entry on line %1: %2"_s.arg(issue.line).arg(issue.spelling));
        }
    }
    return readable;
}
} // namespace

namespace {
class TreeObservation {
public:
    explicit TreeObservation(QString root) : m_root(std::move(root)) { note(m_root); }
    void note(const QString &path) {
        m_paths.append(path);
        struct stat info{};
        const auto native = QFile::encodeName(path);
        const auto status = ::lstat(native.constData(), &info);
        m_entries.append(QDir(m_root).relativeFilePath(path).toUtf8() + '\0' +
                         QByteArray::number(status) + ':' + QByteArray::number(info.st_mode) + ':' +
                         QByteArray::number(qint64(info.st_size)) + ':' +
                         QByteArray::number(qint64(info.st_mtim.tv_sec)) + ':' +
                         QByteArray::number(qint64(info.st_mtim.tv_nsec)) + ':' +
                         QByteArray::number(qint64(info.st_ctim.tv_sec)) + ':' +
                         QByteArray::number(qint64(info.st_ctim.tv_nsec)));
    }
    QByteArray stamp(const ItemOutcomes &walks) {
        for (const auto &issue : walks.skipped)
            m_entries.append(issue.path.toUtf8() + '\0' + issue.reason.toUtf8());
        std::sort(m_entries.begin(), m_entries.end());
        QCryptographicHash hash(QCryptographicHash::Sha256);
        for (const auto &entry : m_entries) {
            hash.addData(entry);
            hash.addData(QByteArrayView("\0", 1));
        }
        return hash.result();
    }
    const QStringList &paths() const { return m_paths; }

private:
    QString m_root;
    QList<QByteArray> m_entries;
    QStringList m_paths;
};
} // namespace

std::optional<QStringList>
LibraryIndex::changedFolders(QString *error, const std::function<bool()> &cancelled,
                             const QStringList &selectedRoots,
                             QMap<QString, QStringList> *observed) const {
    const auto roots = folders(error);
    if (!roots)
        return std::nullopt;
    const SqliteStore db(m_dbPath, true);
    QStringList changed;
    for (const auto &root : *roots) {
        if (!root.available || (!selectedRoots.isEmpty() && !selectedRoots.contains(root.path)))
            continue;
        TreeObservation observation(root.path);
        if (m_readers.beforeDiscovery)
            m_readers.beforeDiscovery(root.path);
        ItemOutcomes walks;
        QSet<QString> listed;
        if (!m_policy.excludes(root.path, root.path))
            detail::scanLocalPaths(root.path, walks, listed, root.kind, m_policy,
                                   [&](const auto &entry) {
                                       if (m_policy.admits(entry, root.path, root.kind))
                                           observation.note(entry);
                                       return !cancelled || !cancelled();
                                   });
        if (cancelled && cancelled())
            return std::nullopt;
        if (observed)
            observed->insert(root.path, observation.paths());
        auto query = db.prepare("SELECT stamp FROM library_tree_observations WHERE folder=?");
        if (!query || !SqliteStore::bind(query.get(), 1, root.path) ||
            sqlite3_step(query.get()) != SQLITE_ROW ||
            SqliteStore::blob(query.get(), 0) != observation.stamp(walks))
            changed.append(root.path);
    }
    return changed;
}

bool LibraryIndex::scanFolder(const QString &path, FolderKind kind, QString *error,
                              const LibraryScanReport &report, ItemOutcomes *outcomes,
                              const QStringList &excludedRoots, const LibraryWrite &write) const {
    if (path.isEmpty() || path.contains(u'\0') || folderKindKey(kind).isEmpty())
        return fail(error, u"Invalid library folder or kind"_s);
    const auto folder = absolute(path);
    const auto observedAt = QDateTime::currentSecsSinceEpoch();
    const auto mutate = [&](const std::function<bool()> &action) {
        return write ? write(action) : action();
    };
    if (!mutate([&] { return prepare(error); }))
        return false;

    QString previousVolume;
    std::optional<qint64> start;
    {
        const SqliteStore db(m_dbPath, true);
        start = generation(db);
        if (!start)
            return fail(error, db.error());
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
    const auto offline = [&] {
        const SqliteStore db(m_dbPath);
        return putFolder(db, {folder, kind, false}, previousVolume) || fail(error, db.error());
    };
    if (!online(folder, previousVolume))
        return mutate(offline);
    if (!m_readers.probe && !m_media.runner &&
        QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty()) {
        auto failure =
            processFailure({ProcessStatus::MissingExecutable},
                           {.tool = u"ffprobe"_s, .step = u"library scan"_s, .file = folder},
                           MediaFailure::Unreadable);
        m_media.logFailure(folder, failure);
        return fail(error, userReason(failure.kind, MediaOperation::Scan));
    }
    ItemOutcomes walks, unreadable, skipped, unsupported;
    QSet<QString> listed;
    const auto policy = excludedRoots.isEmpty() ? m_policy : LibraryPolicy(excludedRoots);
    const bool rootExcluded = policy.excludes(folder, folder);
    using enum LibraryScanProgress::Activity;
    if (report && !report({.currentItem = folder, .activity = List}))
        return fail(error, u"Library scan cancelled"_s);
    uint listedCount = 0;
    bool stopListing = false;
    TreeObservation observation(folder);
    const auto visiting = [&](const QString &entry) {
        if (policy.admits(entry, folder, kind))
            observation.note(entry);
        ++listedCount;
        stopListing =
            m_media.cancelled() ||
            (report && !report({.itemsDone = listedCount, .currentItem = entry, .activity = List}));
        return !stopListing;
    };
    const auto files = rootExcluded
                           ? QStringList{}
                           : detail::scanLocalPaths(folder, walks, listed, kind, policy, visiting);
    if (stopListing)
        return fail(error, u"Library scan cancelled"_s);
    QSet<QString> walkFailures;
    for (const auto &issue : walks.skipped)
        walkFailures.insert(issue.path);
    if (m_readers.afterEnumeration)
        m_readers.afterEnumeration();

    QList<LibraryItem> indexed;
    QList<QPair<QString, QByteArray>> playlists;
    QList<QFileInfo> candidates;
    for (const auto &file : files) {
        if (!inListedDirectory(file, listed))
            continue;
        QFileInfo info(file);
        const auto ext = info.suffix().toLower();
        if (unsupportedLibraryAudioSuffix(ext)) {
            unsupported.skip(file, file, info.completeBaseName(),
                             u"Unsupported audio format: %1"_s.arg(ext));
            continue;
        }
        if (detail::isPlaylist(info) ||
            (mediaCandidate(info) &&
             (kind != FolderKind::Music || libraryMusicSuffix(info.suffix()))))
            candidates.append(std::move(info));
    }
    uint done = 0;
    const auto total = uint(candidates.size());
    for (const auto &info : candidates) {
        LibraryScanProgress progress{done, total, info.fileName(), 0,
                                     quint64(qMax<qint64>(0, info.size()))};
        if (report && !report(progress))
            return fail(error, u"Library scan cancelled"_s);
        bool stopped = false;
        const auto bytesRead = [&](quint64 bytes) {
            progress.bytesDone += bytes;
            if (report && !stopped && !report(progress))
                stopped = true;
        };
        const auto file = info.absoluteFilePath();
        if (detail::isPlaylist(info)) {
            auto playlist = readPlaylistBytes(file);
            if (!playlist) {
                const auto reason =
                    playlist.error == BoundedReadError::TooLarge ? u"TooLarge"_s : QString{};
                unreadable.skip(file, file, info.completeBaseName(), playlist.message, {}, reason);
            } else {
                bytesRead(playlist.bytes.size());
                const auto parsed = parseM3u8(playlist.bytes, info.absolutePath());
                if (recordPlaylistIssues(info, parsed, unreadable, skipped) &&
                    isLocalPlaylist(parsed))
                    playlists.append({file, std::move(playlist.bytes)});
            }
        } else {
            const auto inspection = inspectItem(file, kind, m_readers, m_media, bytesRead);
            const auto &probe = inspection.probe;
            if (m_media.cancelled())
                return fail(error, u"Library scan cancelled"_s);
            if (inspection.error) {
                const auto key = inspectionFailureKey(*inspection.error);
                unreadable.skip(file, file, info.completeBaseName(),
                                scanIssueReason(key, ScanIssueKind::Unreadable), {}, key);
            } else if (inspection.item &&
                       policy.admits(file, folder, kind, inspection.item->kind)) {
                indexed.append(*inspection.item);
            } else if (!libraryKindFor(probe, FolderKind::All) || probe.durationMs <= 0) {
                const auto compatibility = musicAudioFormat(probe).compatibility;
                const bool flac = convertibleMusicSuffix(info.suffix());
                auto diagnosis = flac ? userReason(MediaFailure::Unreadable, MediaOperation::Scan)
                                      : compatibility.reason;
                if (diagnosis.isEmpty())
                    diagnosis = u"Unreadable or unsupported media"_s;
                auto *target = !flac && compatibility.status == CompatibilityStatus::NeedsConversion
                                   ? &unsupported
                                   : &unreadable;
                target->skip(file, file, info.completeBaseName(), diagnosis);
            } else if (libraryKindFor(probe, kind)) {
                unreadable.skip(file, file, info.completeBaseName(),
                                u"Cannot read media for fingerprinting"_s);
            }
        }
        if (stopped)
            return fail(error, u"Library scan cancelled"_s);
        ++done;
    }
    if (report && !report({done, total, {}}))
        return fail(error, u"Library scan cancelled"_s);
    if (!online(folder, volume.rootPath()))
        return mutate(offline);

    const auto assignKinds = [](ItemOutcomes &items, ScanIssueKind classification) {
        const auto key = scanIssueKey(classification);
        for (auto &item : items.skipped)
            if (item.reasonKind.isEmpty())
                item.reasonKind = key;
    };
    assignKinds(walks, ScanIssueKind::Directory);
    assignKinds(unreadable, ScanIssueKind::Unreadable);
    assignKinds(skipped, ScanIssueKind::PlaylistEntry);
    assignKinds(unsupported, ScanIssueKind::UnsupportedAudio);

    const auto commit = [&] {
        LibraryScanProgress writing{.itemsTotal =
                                        uint(walks.skipped.size() + unreadable.skipped.size() +
                                             skipped.skipped.size() + unsupported.skipped.size() +
                                             indexed.size() + playlists.size()),
                                    .activity = Write};
        const auto writingItem = [&](const QString &path) {
            writing.currentItem = path;
            if (report && !report(writing)) {
                fail(error, u"Library scan cancelled"_s);
                return false;
            }
            ++writing.itemsDone;
            return true;
        };
        const SqliteStore db(m_dbPath);
        if (!db.exec("BEGIN IMMEDIATE"))
            return fail(error, db.error());
        const auto stamp = generation(db, true);
        const auto hidden = readExclusions(db);
        const auto previousDates = readAddedDates(db);
        const auto firstScan = firstAddedScan(db, folder);
        if (!stamp || !hidden || !previousDates || !firstScan ||
            !putFolder(db,
                       {.path = folder,
                        .kind = kind,
                        .available = true,
                        .scanPolicyKey = rootExcluded || listed.contains(folder)
                                             ? policy.scanPolicyKey(kind)
                                             : QString{}},
                       volume.rootPath()) ||
            !deleteRows(db, "DELETE FROM scan_issues WHERE folder=?", folder))
            return fail(error, db.error()); // Closing the connection rolls back.
        const auto saveIssues = [&](const ItemOutcomes &items, bool uncertain, bool walk,
                                    bool format) {
            for (const auto &item : items.skipped) {
                if (!writingItem(item.path))
                    return false;
                auto stmt = db.prepare(
                    "INSERT INTO scan_issues(folder,path,reason,uncertain,walk,unsupported,"
                    "generation,kind) VALUES(?, ?, ?, ?, ?, ?, ?, ?)");
                if (!stmt || !SqliteStore::bind(stmt.get(), 1, folder) ||
                    !SqliteStore::bind(stmt.get(), 2, item.path) ||
                    !SqliteStore::bind(stmt.get(), 3, item.reason) ||
                    !SqliteStore::bind(stmt.get(), 4, qint64(uncertain)) ||
                    !SqliteStore::bind(stmt.get(), 5, qint64(walk)) ||
                    !SqliteStore::bind(stmt.get(), 6, qint64(format)) ||
                    !SqliteStore::bind(stmt.get(), 7, *start) ||
                    !SqliteStore::bind(stmt.get(), 8, item.reasonKind) ||
                    sqlite3_step(stmt.get()) != SQLITE_DONE)
                    return false;
            }
            return true;
        };
        if (!saveIssues(walks, true, true, false) || !saveIssues(unreadable, true, false, false) ||
            !saveIssues(skipped, false, false, false) ||
            !saveIssues(unsupported, false, false, true))
            return fail(error, db.error());
        const auto movedDates = removeMissingAddedDates(db, folder, *start, listed, walkFailures);
        if (!movedDates)
            return fail(error, db.error());
        for (auto &item : indexed)
            assignAddedDate(item, *previousDates, *movedDates, observedAt, *firstScan);
        if (!reconcileScannedPaths(db, folder, *start, listed, walkFailures, policy,
                                   "SELECT path,EXISTS (SELECT 1 FROM scan_issues i WHERE "
                                   "i.folder=items.folder AND i.uncertain AND i.path=items.path) "
                                   "FROM items WHERE folder=? AND generation<=?",
                                   "DELETE FROM items WHERE folder=? AND path=?",
                                   "UPDATE items SET scan_available=0 WHERE folder=? AND path=?") ||
            !reconcileScannedPaths(
                db, folder, *start, listed, walkFailures, policy,
                "SELECT path,EXISTS (SELECT 1 FROM scan_issues i WHERE "
                "i.folder=playlists.folder AND i.uncertain AND i.path=playlists.path) "
                "FROM playlists WHERE folder=? AND generation<=?",
                "DELETE FROM playlists WHERE folder=? AND path=?",
                "UPDATE playlists SET scan_available=0 WHERE folder=? AND path=?"))
            return fail(error, db.error());
        for (const auto &item : indexed) {
            if (!writingItem(item.path))
                return false;
            if (policy.admits(item.path, folder, kind, item.kind, item.contentHash, *hidden) &&
                !putItem(db, folder, item, *stamp, *start))
                return fail(error, db.error());
        }
        for (const auto &[itemPath, content] : playlists) {
            if (!writingItem(itemPath))
                return false;
            const auto hash = QCryptographicHash::hash(content, QCryptographicHash::Sha256);
            if (policy.admits(itemPath, folder, kind, {}, hash, *hidden) &&
                !putPlaylist(db, folder, itemPath, content, *stamp, *start))
                return fail(error, db.error());
        }
        auto observed = db.prepare("INSERT OR REPLACE INTO library_tree_observations VALUES(?,?)");
        if (!observed || !SqliteStore::bind(observed.get(), 1, folder) ||
            !SqliteStore::bind(observed.get(), 2, observation.stamp(walks)) ||
            sqlite3_step(observed.get()) != SQLITE_DONE ||
            (walks.skipped.isEmpty() && listed.contains(folder) &&
             !deleteRows(db, "UPDATE folders SET added_scan_complete=1 WHERE path=?", folder)) ||
            !db.exec("COMMIT"))
            return fail(error, db.error());
        return true;
    };
    if (report && !report({.currentItem = folder, .activity = Write}))
        return fail(error, u"Library scan cancelled"_s);
    if (!mutate(commit))
        return false;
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
    return indexFile(folder, path, error, false);
}

std::optional<LibraryItem> LibraryIndex::indexFile(const QString &folder, const QString &path,
                                                   QString *error, bool restore) const {
    const auto root = absolute(folder);
    const auto file = absolute(path);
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
        if (m_configured && !m_configured->contains(root)) {
            fail(error, u"Library folder is no longer configured"_s);
            return std::nullopt;
        }
        kind = m_configured ? m_configured->value(root)
                            : static_cast<FolderKind>(sqlite3_column_int(stmt.get(), 0));
    }
    if (!m_policy.admits(file, root, kind)) {
        fail(error, u"File is not admitted by library scan policy"_s);
        return std::nullopt;
    }
    auto inspection = inspectItem(file, kind, m_readers, m_media);
    if (inspection.error) {
        fail(error,
             scanIssueReason(inspectionFailureKey(*inspection.error), ScanIssueKind::Unreadable));
        return std::nullopt;
    }
    auto item = std::move(inspection.item);
    if (!item || !m_policy.admits(file, root, kind, item->kind)) {
        fail(error, u"Cannot read library item"_s);
        return std::nullopt;
    }
    if (!db.exec("BEGIN IMMEDIATE")) {
        fail(error, db.error());
        return std::nullopt;
    }
    const auto hidden = readExclusions(db);
    const auto previousDates = readAddedDate(db, root, file);
    const auto firstScan = firstAddedScan(db, root);
    const auto canonical = libraryCanonicalPath(file);
    if (!hidden || !previousDates || !firstScan ||
        (restore && !hidden->contains({canonical, item->contentHash})) ||
        (!restore && !m_policy.admits(file, root, kind, item->kind, item->contentHash, *hidden))) {
        fail(error, u"The file does not match the requested library admission"_s);
        return std::nullopt;
    }
    assignAddedDate(*item, *previousDates, {}, QDateTime::currentSecsSinceEpoch(), *firstScan);
    const auto stamp = generation(db, true);
    if (!stamp ||
        (restore && !writeExclusion(db, "DELETE FROM library_exclusions WHERE path=? AND hash=?",
                                    canonical, item->contentHash)) ||
        !putItem(db, root, *item, *stamp, *stamp) || !db.exec("COMMIT")) {
        fail(error, db.error());
        return std::nullopt;
    }
    item->folder = root;
    return item;
}

bool LibraryIndex::excludeItem(const LibraryItem &item, QString *error) const {
    const SqliteStore db(m_dbPath);
    if (!initialize(db, error) || !db.exec("BEGIN IMMEDIATE"))
        return fail(error, db.error());
    {
        auto row = db.prepare("SELECT 1 FROM items WHERE folder=? AND path=? AND id=? AND hash=?");
        if (!row || !SqliteStore::bind(row.get(), 1, item.folder) ||
            !SqliteStore::bind(row.get(), 2, item.path) ||
            !SqliteStore::bind(row.get(), 3, item.id) ||
            !SqliteStore::bind(row.get(), 4, item.contentHash) ||
            sqlite3_step(row.get()) != SQLITE_ROW)
            return fail(error, u"The library item no longer exists"_s);
    }
    const auto canonical = libraryCanonicalPath(item.path);
    return (writeExclusion(db, "INSERT OR IGNORE INTO library_exclusions VALUES(?,?)", canonical,
                           item.contentHash) &&
            db.exec("COMMIT")) ||
           fail(error, db.error());
}

bool LibraryIndex::excludePlaylist(const LibraryPlaylist &playlist, QString *error) const {
    const SqliteStore db(m_dbPath);
    if (!initialize(db, error) || !db.exec("BEGIN IMMEDIATE"))
        return fail(error, db.error());
    QByteArray hash;
    {
        auto row = db.prepare("SELECT content FROM playlists WHERE folder=? AND path=?");
        if (!row || !SqliteStore::bind(row.get(), 1, playlist.folder) ||
            !SqliteStore::bind(row.get(), 2, playlist.path) ||
            sqlite3_step(row.get()) != SQLITE_ROW)
            return fail(error, u"The library playlist no longer exists"_s);
        hash =
            QCryptographicHash::hash(SqliteStore::blob(row.get(), 0), QCryptographicHash::Sha256);
    }
    return (writeExclusion(db, "INSERT OR IGNORE INTO library_exclusions VALUES(?,?)",
                           libraryCanonicalPath(playlist.path), hash) &&
            db.exec("COMMIT")) ||
           fail(error, db.error());
}

std::optional<LibraryItem> LibraryIndex::restoreItem(const QString &path, QString *error) const {
    if (path.contains(u'\0') || !QDir::isAbsolutePath(path) || !QFileInfo(path).isFile()) {
        fail(error, u"Expected an existing library file"_s);
        return std::nullopt;
    }
    const auto roots = folders(error);
    if (!roots)
        return std::nullopt;
    for (const auto &root : *roots) {
        if (!root.available)
            continue;
        const auto file = absolute(path);
        const auto canonicalRoot = libraryCanonicalPath(root.path);
        const auto candidate =
            inside(root.path, file)
                ? file
                : QDir(root.path).filePath(QDir(canonicalRoot).relativeFilePath(file));
        if (m_policy.admits(candidate, root.path, root.kind)) {
            const auto suffix = QFileInfo(candidate).suffix().toLower();
            if (suffix == u"m3u"_s || suffix == u"m3u8"_s) {
                const auto playlist = readPlaylistBytes(candidate);
                if (!playlist) {
                    fail(error, playlist.message);
                    continue;
                }
                const auto &bytes = playlist.bytes;
                const auto list = parseM3u8(bytes, QFileInfo(candidate).absolutePath());
                if (!isLocalPlaylist(list))
                    continue;
                const auto hash = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
                const SqliteStore db(m_dbPath);
                if (!db.exec("BEGIN IMMEDIATE"))
                    continue;
                const auto hidden = readExclusions(db);
                const auto stamp = generation(db, true);
                const auto canonical = libraryCanonicalPath(candidate);
                if (!hidden || !hidden->contains({canonical, hash}) || !stamp ||
                    !writeExclusion(db, "DELETE FROM library_exclusions WHERE path=? AND hash=?",
                                    canonical, hash) ||
                    !putPlaylist(db, root.path, candidate, bytes, *stamp, *stamp) ||
                    !db.exec("COMMIT"))
                    continue;
                return LibraryItem{.id = candidate, .path = candidate, .contentHash = hash};
            }
            if (auto item = indexFile(root.path, candidate, error, true))
                return item;
        }
    }
    if (error && error->isEmpty())
        *error = u"The path is not in an available library folder"_s;
    return std::nullopt;
}

std::optional<LibraryItem> LibraryIndex::reindexEditedFile(const LibraryItem &previous,
                                                           QString *error) const {
    const SqliteStore db(m_dbPath);
    if (!initialize(db, error) || !db.exec("BEGIN IMMEDIATE")) {
        fail(error, db.error());
        return std::nullopt;
    }
    QList<LibraryItem> updated;
    QStringList priorIds;
    const auto observedAt = QDateTime::currentSecsSinceEpoch();
    const auto canonical = libraryCanonicalPath(previous.path);
    {
        auto rows = db.prepare("SELECT folders.path, folders.video_kind, folders.volume_root, "
                               "items.path, items.id "
                               "FROM items JOIN folders ON folders.path=items.folder "
                               "WHERE items.hash=?");
        if (!rows || !SqliteStore::bind(rows.get(), 1, previous.contentHash)) {
            fail(error, db.error());
            return std::nullopt;
        }
        int rc;
        while ((rc = sqlite3_step(rows.get())) == SQLITE_ROW) {
            const auto folder = SqliteStore::text(rows.get(), 0);
            const auto spelling = SqliteStore::text(rows.get(), 3);
            if (libraryCanonicalPath(spelling) != canonical)
                continue;
            if (m_configured && !m_configured->contains(folder))
                continue;
            const auto kind = m_configured
                                  ? m_configured->value(folder)
                                  : static_cast<FolderKind>(sqlite3_column_int(rows.get(), 1));
            if (!online(folder, SqliteStore::text(rows.get(), 2)) ||
                !m_policy.admits(spelling, folder, kind))
                continue;
            auto inspection = inspectItem(spelling, kind, m_readers, m_media);
            if (inspection.error || !inspection.item ||
                !m_policy.admits(spelling, folder, kind, inspection.item->kind)) {
                fail(error, inspection.error
                                ? scanIssueReason(inspectionFailureKey(*inspection.error),
                                                  ScanIssueKind::Unreadable)
                                : u"Cannot read edited library item"_s);
                return std::nullopt;
            }
            inspection.item->folder = folder;
            const auto previousDates = readAddedDate(db, folder, spelling);
            if (!previousDates) {
                fail(error, db.error());
                return std::nullopt;
            }
            assignAddedDate(*inspection.item, *previousDates, {}, observedAt, false);
            updated.append(std::move(*inspection.item));
            priorIds.append(SqliteStore::text(rows.get(), 4));
        }
        if (rc != SQLITE_DONE) {
            fail(error, db.error());
            return std::nullopt;
        }
    }
    const auto edited = std::find_if(updated.cbegin(), updated.cend(), [&](const auto &item) {
        const auto slot = &item - updated.constData();
        return item.folder == previous.folder && item.path == previous.path &&
               priorIds.at(slot) == previous.id;
    });
    if (edited == updated.cend() ||
        std::any_of(updated.cbegin(), updated.cend(),
                    [&](const auto &item) { return item.contentHash != edited->contentHash; })) {
        fail(error, u"The edited library item changed while reindexing"_s);
        return std::nullopt;
    }
    const auto stamp = generation(db, true);
    bool saved = stamp.has_value();
    for (qsizetype i = 0; saved && i < updated.size(); ++i) {
        const auto &item = updated.at(i);
        saved = putItem(db, item.folder, item, *stamp, *stamp) &&
                recordEditedId(db, priorIds.at(i), item.id);
    }
    if (!saved || !db.exec("COMMIT")) {
        fail(error, db.error());
        return std::nullopt;
    }
    // Library playlists persist local paths; the next snapshot projects those
    // same ordered entries against the new item ID without rewriting any m3u.
    return *edited;
}

QMap<QString, QString> LibraryIndex::editedIds() const {
    const SqliteStore db(m_dbPath, true);
    auto query = db.prepare("SELECT old_id,new_id FROM library_edit_ids");
    QMap<QString, QString> result;
    int rc = SQLITE_ERROR;
    while (query && (rc = sqlite3_step(query.get())) == SQLITE_ROW)
        result.insert(SqliteStore::text(query.get(), 0), SqliteStore::text(query.get(), 1));
    return rc == SQLITE_DONE ? result : QMap<QString, QString>{};
}

namespace {
std::optional<QList<LibraryFolder>>
readFolders(const SqliteStore &db, QString *error, const LibraryReaders &readers,
            const LibraryPolicy &policy, const std::optional<LibraryFolderKinds> &configured) {
    auto stmt = db.prepare("SELECT path, video_kind, available, volume_root, "
                           "EXISTS (SELECT 1 FROM scan_issues WHERE folder=folders.path AND walk), "
                           "(SELECT count(*) FROM scan_issues WHERE folder=folders.path), "
                           "scan_policy_key "
                           "FROM folders ORDER BY path");
    QList<LibraryFolder> result;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        const auto path = SqliteStore::text(stmt.get(), 0);
        if (configured && !configured->contains(path))
            continue;
        const auto volume = SqliteStore::text(stmt.get(), 3);
        const bool connected =
            (!volume.isEmpty() || sqlite3_column_int(stmt.get(), 2) != 0) &&
            (readers.available ? readers.available(path, volume) : online(path, volume));
        const bool incomplete = connected && sqlite3_column_int(stmt.get(), 4) != 0;
        const auto kind = configured ? configured->value(path)
                                     : static_cast<FolderKind>(sqlite3_column_int(stmt.get(), 1));
        const auto key = SqliteStore::text(stmt.get(), 6);
        result.append({path, kind, connected, incomplete, uint(sqlite3_column_int(stmt.get(), 5)),
                       key, folderCovered(key, policy, kind)});
    }
    if (rc == SQLITE_DONE)
        return result;
    fail(error, db.error());
    return std::nullopt;
}

QHash<QString, LibraryFolder> foldersByPath(const QList<LibraryFolder> &folders) {
    QHash<QString, LibraryFolder> result;
    for (const auto &folder : folders)
        result.insert(folder.path, folder);
    return result;
}

class SourceStatuses {
public:
    SourceStatus get(const QString &path, bool online, bool uncertain) {
        if (!online)
            return SourceStatus::Offline;
        auto found = m_live.constFind(path);
        if (found == m_live.cend())
            found = m_live.insert(path, sourceStatusFor(path, true));
        return uncertain && *found == SourceStatus::Available ? SourceStatus::Unreadable : *found;
    }

private:
    QHash<QString, SourceStatus> m_live;
};

std::optional<QList<LibraryItem>> readItems(const SqliteStore &db,
                                            const QHash<QString, LibraryFolder> &folders,
                                            const LibraryPolicy &policy, SourceStatuses &sources,
                                            QString *error) {
    const auto hidden = readExclusions(db);
    if (!hidden) {
        fail(error, db.error());
        return std::nullopt;
    }
    const auto hasAdded = hasColumn(db, "PRAGMA table_info(library_added)", u"added");
    if (!hasAdded) {
        fail(error, db.error());
        return std::nullopt;
    }
    const auto sql =
        QByteArray(
            "SELECT id, path, hash, kind, tags, duration, size, folder, "
            "NOT scan_available OR EXISTS (SELECT 1 FROM scan_issues i WHERE i.folder=items.folder "
            "AND "
            "i.uncertain AND items.generation<=i.generation AND (i.path=items.path OR (i.walk AND "
            "substr(items.path,1,length(i.path)+1)=i.path||'/'))), ") +
        (*hasAdded ? "(SELECT added FROM library_added WHERE library_added.folder=items.folder "
                     "AND library_added.path=items.path) "
                   : "0 ") +
        "FROM items ORDER BY path, folder";
    auto stmt = db.prepare(sql.constData());
    QList<LibraryItem> result;
    QHash<QString, qsizetype> positions;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        LibraryItem item;
        item.folder = SqliteStore::text(stmt.get(), 7);
        item.kind = static_cast<LibraryKind>(sqlite3_column_int(stmt.get(), 3));
        const auto folder = folders.constFind(item.folder);
        if (folder == folders.cend())
            continue;
        item.path = SqliteStore::text(stmt.get(), 1);
        item.contentHash = SqliteStore::blob(stmt.get(), 2);
        item.unverified = !folder->covered;
        if ((!item.unverified && !policy.admits(item.path, item.folder, folder->kind, item.kind,
                                                item.contentHash, *hidden)) ||
            (item.unverified &&
             hidden->contains({libraryCanonicalPath(item.path), item.contentHash})))
            continue;
        item.id = SqliteStore::text(stmt.get(), 0);
        item.sourceStatus =
            sources.get(item.path, folder->available, sqlite3_column_int(stmt.get(), 8) != 0);
        item.available = !item.unverified && item.sourceStatus == SourceStatus::Available;
        const auto position = positions.value(item.id, -1);
        if (position >= 0 && (result.at(position).available || !item.available))
            continue;
        item.tags = decodeTags(SqliteStore::blob(stmt.get(), 4), item.kind);
        item.durationMs = sqlite3_column_int64(stmt.get(), 5);
        item.sizeBytes = sqlite3_column_int64(stmt.get(), 6);
        item.addedAt = sqlite3_column_int64(stmt.get(), 9);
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

std::optional<QList<LibraryPlaylist>> readPlaylists(const SqliteStore &db,
                                                    const QHash<QString, LibraryFolder> &folders,
                                                    const LibraryPolicy &policy,
                                                    SourceStatuses &sources, QString *error) {
    const auto hidden = readExclusions(db);
    if (!hidden) {
        fail(error, db.error());
        return std::nullopt;
    }
    auto stmt = db.prepare(
        "SELECT path, content, folder, NOT scan_available OR EXISTS (SELECT 1 FROM scan_issues i "
        "WHERE i.folder=playlists.folder AND i.uncertain AND (i.path=playlists.path "
        "OR (i.walk AND substr(playlists.path,1,length(i.path)+1)=i.path||'/'))) "
        "FROM playlists ORDER BY path, folder");
    QList<LibraryPlaylist> result;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        const auto path = SqliteStore::text(stmt.get(), 0);
        const auto folderPath = SqliteStore::text(stmt.get(), 2);
        const auto folder = folders.constFind(folderPath);
        if (folder == folders.cend())
            continue;
        const bool unverified = !folder->covered;
        if (!unverified && !policy.admits(path, folderPath, folder->kind))
            continue;
        const auto status =
            sources.get(path, folder->available, sqlite3_column_int(stmt.get(), 3) != 0);
        const bool available = !unverified && status == SourceStatus::Available;
        const bool duplicate = !result.isEmpty() && result.last().path == path;
        if (duplicate && (result.last().available || !available))
            continue;
        const auto content = SqliteStore::blob(stmt.get(), 1);
        const auto hash = QCryptographicHash::hash(content, QCryptographicHash::Sha256);
        if (hidden->contains({libraryCanonicalPath(path), hash}))
            continue;
        LibraryPlaylist row{path,       parseM3u8(content, QFileInfo(path).absolutePath()),
                            available,  folderPath,
                            unverified, status};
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
    if (!m_readOnly && !prepare(error))
        return std::nullopt;
    const SqliteStore db(m_dbPath, true);
    return readFolders(db, error, m_readers, m_policy, m_configured);
}

std::optional<QList<LibraryItem>> LibraryIndex::items(QString *error) const {
    if (!m_readOnly && !prepare(error))
        return std::nullopt;
    const SqliteStore db(m_dbPath, true);
    if (!db.exec("BEGIN")) {
        fail(error, db.error());
        return std::nullopt;
    }
    const auto rows = readFolders(db, error, m_readers, m_policy, m_configured);
    SourceStatuses sources;
    return rows ? readItems(db, foldersByPath(*rows), m_policy, sources, error) : std::nullopt;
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
    if (!m_readOnly && !prepare(error))
        return std::nullopt;
    const SqliteStore db(m_dbPath, true);
    if (!db.exec("BEGIN")) {
        fail(error, db.error());
        return std::nullopt;
    }
    auto folders = readFolders(db, error, m_readers, m_policy, m_configured);
    if (!folders)
        return std::nullopt;
    const auto foldersById = foldersByPath(*folders);
    SourceStatuses sources;
    auto items = readItems(db, foldersById, m_policy, sources, error);
    auto lists = items ? readPlaylists(db, foldersById, m_policy, sources, error) : std::nullopt;
    if (!lists)
        return std::nullopt;
    const auto hasKind = hasColumn(db, "PRAGMA table_info(scan_issues)", u"kind");
    if (!hasKind) {
        fail(error, db.error());
        return std::nullopt;
    }
    auto stmt = db.prepare(*hasKind ? "SELECT folder,path,kind,uncertain,walk,unsupported FROM "
                                      "scan_issues ORDER BY folder,path,reason"
                                    : "SELECT folder,path,'',uncertain,walk,unsupported FROM "
                                      "scan_issues ORDER BY folder,path,reason");
    ItemOutcomes outcomes;
    QSet<QString> unsupportedPaths;
    QStringList convertibleFolders;
    int rc = SQLITE_ERROR;
    while (stmt && (rc = sqlite3_step(stmt.get())) == SQLITE_ROW) {
        const auto folder = SqliteStore::text(stmt.get(), 0);
        if (!foldersById.contains(folder))
            continue;
        const auto path = SqliteStore::text(stmt.get(), 1);
        const auto unsupported = sqlite3_column_int(stmt.get(), 5) != 0;
        const auto classification =
            scanClassification(sqlite3_column_int(stmt.get(), 3) != 0,
                               sqlite3_column_int(stmt.get(), 4) != 0, unsupported);
        const auto kind = SqliteStore::text(stmt.get(), 2);
        outcomes.skip(path, path, QFileInfo(path).completeBaseName(),
                      scanIssueReason(kind, classification), {}, kind);
        if (!unsupported)
            continue;
        unsupportedPaths.insert(path);
        if (convertibleMusicSuffix(QFileInfo(path).suffix()) &&
            !convertibleFolders.contains(folder))
            convertibleFolders.append(folder);
    }
    if (rc != SQLITE_DONE) {
        fail(error, db.error());
        return std::nullopt;
    }
    return LibrarySnapshot{std::move(*folders),         std::move(*items),
                           std::move(*lists),           std::move(outcomes),
                           std::move(unsupportedPaths), std::move(convertibleFolders)};
}

} // namespace iput::core
