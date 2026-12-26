// SPDX-License-Identifier: GPL-3.0-or-later
#include "backup/backup.h"
#include "files/media_generation.h"
#include "io/bounded-read.h"
#include "io/one-pass-io.h"
#include "staging/media_kind.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSaveFile>
#include <QStorageInfo>
#include <QSet>

#include <algorithm>
#include <fcntl.h>
#include <filesystem>
#include <optional>
#include <sys/ioctl.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/fs.h>
#endif

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;
namespace fs = std::filesystem;

enum class Scope { Initial, Small };
using Inventory = QMap<QString, bool>;      // True for directories.
using Manifest = QMap<QString, QByteArray>; // Empty digest denotes a directory.
const QString controlName = u"iPod_Control"_s;
const QString manifestName = u"manifest.json"_s;
const QString captureName = u"SysInfoExtended"_s;
const QString stateName = u"iput-state.json"_s;
// Device size and mtime per file, beside the digests; older readers ignore them.
const QString statsKey = u"files"_s;
// FAT stores mtimes in 2 s steps: a file rewritten right after a backup can keep its
// mtime, so only files older than the previous backup by more than that are reused.
constexpr qint64 racyMs = 2000;
// Backups without recorded stats reuse files only when clearly older than the backup,
// allowing for FAT local-time offsets.
constexpr qint64 legacyMarginMs = 26LL * 60 * 60 * 1000;

struct FileStat {
    qint64 size = -1, mtime = -1;
    bool operator==(const FileStat &) const = default;
};
using Stats = QMap<QString, FileStat>;
using CountChunk = std::function<void(quint64)>;

QByteArray encodeBackupState(const BackupState &state) {
    QJsonObject record, mounts;
    for (auto it = state.lastSync.cbegin(); it != state.lastSync.cend(); ++it)
        record.insert(it.key(), QJsonObject{{u"dbid"_s, QString::number(it->dbid)},
                                            {u"fingerprint"_s,
                                             QString::fromLatin1(it->fingerprint.toHex())}});
    for (auto it = state.mounts.cbegin(); it != state.mounts.cend(); ++it)
        mounts.insert(it.key(), int(it.value()));
    return QJsonDocument(QJsonObject{{u"format"_s, 1},
                                     {u"deviceState"_s, state.deviceState},
                                     {u"lastSync"_s, record},
                                     {u"mounts"_s, mounts}})
        .toJson(QJsonDocument::Compact);
}

std::optional<BackupState> decodeBackupState(const QByteArray &bytes) {
    const auto object = QJsonDocument::fromJson(bytes).object();
    if (object.value(u"format"_s).toInt() != 1 || !object.value(u"deviceState"_s).isObject() ||
        !object.value(u"lastSync"_s).isObject() || !object.value(u"mounts"_s).isObject())
        return std::nullopt;
    BackupState state{.deviceState = object.value(u"deviceState"_s).toObject()};
    const auto record = object.value(u"lastSync"_s).toObject();
    for (auto it = record.begin(); it != record.end(); ++it) {
        const auto row = it.value().toObject();
        bool ok = false;
        const auto dbid = row.value(u"dbid"_s).toString().toULongLong(&ok);
        const auto hex = row.value(u"fingerprint"_s).toString().toLatin1();
        const auto fingerprint = QByteArray::fromHex(hex);
        if (!ok || !dbid || !mediaKindForStagingPath(it.key()) ||
            !row.value(u"fingerprint"_s).isString() || fingerprint.toHex() != hex)
            return std::nullopt;
        state.lastSync.insert(it.key(), {dbid, fingerprint});
    }
    const auto mounts = object.value(u"mounts"_s).toObject();
    for (auto it = mounts.begin(); it != mounts.end(); ++it) {
        const int flag = it.value().toInt(-1);
        if (flag != 0 && flag != 1)
            return std::nullopt;
        state.mounts.insert(it.key(), flag == 1);
    }
    return state;
}

QString check(const BackupGuard &guard) {
    return guard ? guard() : QString{};
}

bool isWithin(const QString &path, const QString &root) {
    return path == root || path.startsWith(root.endsWith(u'/') ? root : root + u'/');
}

bool isDatabase(const QString &relative) {
    return relative.toLower() == u"ipod_control/itunes/itunesdb"_s;
}

bool smallEntry(const QString &relative, bool directory) {
    const QString lower = relative.toLower();
    if (isWithin(lower, u"ipod_control/device"_s))
        return true;
    if (directory)
        return false;
    if (lower.endsWith(u".ithmb"_s) || lower == u"ipod_control/artwork/artworkdb"_s ||
        isDatabase(relative))
        return true;
    // Libgpod consumes or renames these on write; preserve both spellings.
    static const QSet<QString> auxiliary{
        u"play counts"_s,         u"play counts.bak"_s, u"playcounts.plist"_s,
        u"itunesstats"_s,         u"itunesstats.bak"_s, u"otgplaylistinfo"_s,
        u"otgplaylistinfo.bak"_s, u"itunesshuffle"_s,   u"itunesshuffle.bak"_s};
    const QString prefix = u"ipod_control/itunes/"_s;
    return lower.startsWith(prefix) && auxiliary.contains(lower.mid(prefix.size()));
}

QString scanControl(const QString &root, Inventory &files, const BackupGuard &guard,
                    const ReportBackup &report = {}, const QString &phase = u"list"_s) {
    if (report)
        report({.phase = phase});
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    const QFileInfo control(QDir(root).filePath(controlName));
    if (!control.isDir() || control.isSymLink())
        return u"Missing or unsafe iPod_Control in %1"_s.arg(root);

    files.insert(controlName, true);
    QSet<QString> folded;
    const fs::path base(QFile::encodeName(control.filePath()).constData());
    const fs::recursive_directory_iterator end;
    std::error_code error;
    for (fs::recursive_directory_iterator it(base, error); !error && it != end;
         it.increment(error)) {
        const auto status = it->symlink_status(error);
        const QString path =
            controlName + u'/' + QFile::decodeName(it->path().lexically_relative(base).c_str());
        if (error || (!fs::is_directory(status) && !fs::is_regular_file(status)) ||
            folded.contains(path.toCaseFolded()))
            return u"Unsupported, inaccessible or ambiguous backup path: %1"_s.arg(path);
        folded.insert(path.toCaseFolded());
        files.insert(path, fs::is_directory(status));
        if (report)
            report({phase, quint32(files.size()), 0, 0, 0, path});
    }
    return error ? u"Cannot enumerate iPod_Control in %1: %2"_s.arg(
                       root, QString::fromLocal8Bit(error.message().c_str()))
                 : check(guard);
}

bool inScope(const QString &path, bool directory, Scope scope) {
    return path == controlName || scope == Scope::Initial || smallEntry(path, directory);
}

// Where the bytes of a backup come from: what the phase reads, a local file that stands in for it,
// or the new copy, which is read once more to check it.
enum class BytesFrom { Source, LocalCopy, Check };

// The files of a new backup that don't have to be read from the device.
struct LocalFiles {
    QSet<QString> paths;
    quint64 bytes = 0;
};

class BackupReporter {
public:
    explicit BackupReporter(const ReportBackup &report) : m_report(report) {}

    void start(const QString &phase, const QString &root, const Inventory &files, Scope scope,
               const QList<quint64> &extraSizes = {},
               const std::optional<LocalFiles> &newBackup = std::nullopt) {
        if (!m_report)
            return;
        m_progress = {};
        m_progress.phase = phase;
        m_checking = phase == u"verify"_s;
        const QDir dir(root);
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            if (!it.value() && inScope(it.key(), false, scope)) {
                ++m_progress.itemsTotal;
                m_progress.bytesTotal += QFileInfo(dir.filePath(it.key())).size();
            }
        }
        for (const auto size : extraSizes) {
            ++m_progress.itemsTotal;
            m_progress.bytesTotal += size;
        }
        m_localFiles = newBackup ? newBackup->paths : QSet<QString>{};
        m_work.reset();
        if (newBackup)
            m_work.emplace(backupWork(m_progress.bytesTotal, newBackup->bytes));
        publish();
    }

    void beginItem(const QString &path, quint64 bytes = 0) {
        if (!m_report)
            return;
        m_progress.currentItem = path;
        m_itemCounted = m_itemTried = 0;
        if (m_work)
            m_work->beginItem(bytes, m_localFiles.contains(path));
        if (m_progress.itemsDone == 0 || m_timer.elapsed() >= 100)
            publish();
    }

    void advance(quint64 bytes, BytesFrom from = BytesFrom::Source) {
        if (!m_report)
            return;
        const bool source = from == BytesFrom::Source;
        if (source)
            m_progress.bytesRead += bytes;
        if (!source || m_checking)
            m_progress.diskBytes += bytes;
        if (m_work && source)
            m_work->readDevice(bytes);
        else if (m_work)
            m_work->usedDisk(bytes);
        if (from != BytesFrom::Check)
            count(bytes);
        m_moved += bytes;
        if (m_moved - m_publishedMoved >= 1024 * 1024 &&
            (m_publishedMoved == 0 || m_timer.elapsed() >= 100))
            publish();
    }

    // The current file is read from the device, although a local copy was expected or tried.
    void readsDevice() {
        m_itemTried = 0;
        if (m_work)
            m_work->localCopyRejected();
    }

    void endItem() {
        if (!m_report)
            return;
        ++m_progress.itemsDone;
        if (m_work)
            m_work->endItem();
        if (m_progress.itemsDone == m_progress.itemsTotal) {
            m_progress.bytesDone = m_progress.bytesTotal;
            m_progress.currentItem.clear();
            publish();
        } else if (m_timer.elapsed() >= 100) {
            publish();
        }
    }

private:
    // A second try at the same file counts only what goes beyond the first one.
    void count(quint64 bytes) {
        m_itemTried += bytes;
        if (m_itemTried <= m_itemCounted)
            return;
        const auto more = m_itemTried - std::exchange(m_itemCounted, m_itemTried);
        m_progress.bytesDone += qMin(more, m_progress.bytesTotal - m_progress.bytesDone);
    }

    void publish() {
        m_timer.start();
        m_publishedMoved = m_moved;
        if (m_checking)
            m_progress.left = backupCheckWork(m_progress.bytesTotal - m_progress.bytesDone);
        else if (m_work)
            m_progress.left = m_work->left();
        m_report(m_progress);
    }

    const ReportBackup &m_report;
    BackupProgress m_progress;
    quint64 m_moved = 0, m_publishedMoved = 0;
    quint64 m_itemTried = 0, m_itemCounted = 0;
    bool m_checking = false;
    QSet<QString> m_localFiles;
    std::optional<BackupCountdown> m_work; // Only for a new backup.
    QElapsedTimer m_timer;
};

bool hashBackupChunk(QCryptographicHash &hash, BackupReporter *progress, QByteArrayView chunk,
                     BytesFrom from = BytesFrom::Source) {
    hash.addData(chunk);
    if (progress)
        progress->advance(chunk.size(), from);
    return true;
}

QByteArray hashFile(const QString &path, BackupReporter *progress = nullptr,
                    BytesFrom from = BytesFrom::Source) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto consume = [&](QByteArrayView chunk) {
        return hashBackupChunk(hash, progress, chunk, from);
    };
    return streamFile(path, consume) ? hash.result().toHex() : QByteArray{};
}

CountChunk countFor(const CountSourceRead &sourceRead, const QString &relative) {
    if (!sourceRead)
        return {};
    return [&sourceRead, relative](quint64 bytes) { sourceRead(relative, bytes); };
}

QString makeManifest(const QString &root, const Inventory &all, Scope scope, Manifest &manifest,
                     const BackupGuard &guard, BackupReporter *progress = nullptr) {
    for (auto it = all.cbegin(); it != all.cend(); ++it) {
        if (!inScope(it.key(), it.value(), scope))
            continue;
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        const auto path = QDir(root).filePath(it.key());
        if (!it.value() && progress)
            progress->beginItem(it.key());
        const QByteArray digest = it.value() ? QByteArray{} : hashFile(path, progress);
        if (!it.value() && digest.isEmpty())
            return u"Cannot hash %1 in %2"_s.arg(it.key(), root);
        manifest.insert(it.key(), digest);
        if (!it.value() && progress)
            progress->endItem();
    }
    return check(guard);
}

QString writeBytes(const QString &path, const QByteArray &bytes) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return u"Cannot write %1: %2"_s.arg(path, file.errorString());
    return {};
}

// Copies and hashes in one pass. A digest that is already known must match; otherwise it is
// filled in.
QString copyHashed(const QString &source, const QString &dest, QByteArray &digest,
                   const BackupGuard &guard, BackupReporter *progress, const CountChunk &counted,
                   BytesFrom from) {
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    QSaveFile output(dest);
    if (!output.open(QIODevice::WriteOnly))
        return u"Cannot open %1 for copying"_s.arg(dest);

    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto consume = [&](QByteArrayView chunk) {
        if (counted)
            counted(chunk.size());
        return hashBackupChunk(hash, progress, chunk, from);
    };
    if (!copyFile(source, output, consume))
        return u"Copy failed: %1 -> %2"_s.arg(source, dest);
    const auto copied = hash.result().toHex();
    if (!digest.isEmpty() && copied != digest)
        return u"Source changed during copy: %1"_s.arg(source);
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    const bool committed = output.commit();
    // Durability point: release the queued cache with it.
    WritebackQueue::shared().flush();
    if (!committed || hashFile(dest, progress, BytesFrom::Check) != copied)
        return u"Cannot commit or verify copy: %1"_s.arg(dest);
    digest = copied;
    return {};
}

QString copyVerified(const QString &source, const QString &dest, QByteArray expected,
                     const BackupGuard &guard, BackupReporter *progress = nullptr,
                     const CountChunk &counted = {}, BytesFrom from = BytesFrom::Source) {
    if (expected.isEmpty())
        return u"No digest to verify the copy of %1"_s.arg(source);
    return copyHashed(source, dest, expected, guard, progress, counted, from);
}

bool entryNeedsCopy(const QString &dest, const QString &relative, const QByteArray &expected) {
    return isDatabase(relative) || hashFile(dest) != expected;
}

// The database goes last, after the files it may reference.
QStringList copyOrder(QStringList paths) {
    const auto database = std::find_if(paths.begin(), paths.end(), isDatabase);
    if (database != paths.end())
        std::rotate(database, database + 1, paths.end());
    return paths;
}

QString copyBackupEntry(const QString &source, const QString &dest, const QString &relative,
                        const QByteArray &expected, const BackupGuard &guard,
                        BackupReporter *progress) {
    if (progress)
        progress->beginItem(relative);
    QString error;
    if (!entryNeedsCopy(dest, relative, expected)) {
        if (progress)
            progress->advance(QFileInfo(dest).size(), BytesFrom::LocalCopy);
    } else {
        error = copyVerified(source, dest, expected, guard, progress);
    }
    if (progress && error.isEmpty())
        progress->endItem();
    return error;
}

// The new path must not exist.
bool reflinkFile(const QString &from, const QString &to) {
#ifdef FICLONE
    const auto source = QFile::encodeName(from), target = QFile::encodeName(to);
    if (const int in = ::open(source.constData(), O_RDONLY | O_CLOEXEC); in >= 0) {
        const int out = ::open(target.constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        const bool cloned = out >= 0 && ::ioctl(out, FICLONE, in) == 0;
        if (out >= 0)
            ::close(out);
        ::close(in);
        if (cloned)
            return true;
        if (out >= 0)
            ::unlink(target.constData());
    }
#else
    Q_UNUSED(from)
    Q_UNUSED(to)
#endif
    return false;
}

// Only for a source that is never edited, like another backup.
bool hardlinkFile(const QString &from, const QString &to) {
    return ::link(QFile::encodeName(from).constData(), QFile::encodeName(to).constData()) == 0;
}

// Takes a file from a local copy and checks its bytes. On failure nothing is left at dest.
QString takeLocalCopy(const QString &copy, const QString &dest, const QByteArray &expected,
                      bool mayHardlink, const BackupGuard &guard, BackupReporter *progress) {
    const bool linked = reflinkFile(copy, dest) || (mayHardlink && hardlinkFile(copy, dest));
    const auto error =
        !linked ? copyVerified(copy, dest, expected, guard, progress, {}, BytesFrom::LocalCopy)
        : hashFile(dest, progress, BytesFrom::LocalCopy) == expected
            ? QString{}
            : u"The local copy %1 is damaged"_s.arg(copy);
    if (!error.isEmpty())
        QFile::remove(dest);
    return error;
}

QString copyManifest(const QString &from, const QString &to, const Manifest &manifest,
                     const BackupGuard &guard, const QString &preserved = {},
                     BackupReporter *progress = nullptr) {
    for (const auto &relative : copyOrder(manifest.keys())) {
        const auto &digest = manifest[relative];
        const QFileInfo target(QDir(to).filePath(relative));
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        if (relative == preserved) {
            if (hashFile(target.filePath()) != digest)
                return u"Device-file identity changed during restore"_s;
            continue;
        }
        if (!QDir().mkpath(digest.isEmpty() ? target.filePath() : target.path()))
            return u"Cannot create directory for %1"_s.arg(target.filePath());
        if (digest.isEmpty())
            continue;
        const auto error = copyBackupEntry(QDir(from).filePath(relative), target.filePath(),
                                           relative, digest, guard, progress);
        if (!error.isEmpty())
            return error;
    }
    return {};
}

QJsonObject manifestObject(const Manifest &manifest) {
    QJsonObject entries;
    for (auto it = manifest.cbegin(); it != manifest.cend(); ++it)
        entries.insert(it.key(), QString::fromLatin1(it.value()));
    return entries;
}

QString loadVerified(const QString &dest, Scope &scope, Manifest &manifest,
                     const BackupGuard &guard, const ReportBackup &report = {},
                     std::optional<BackupState> *state = nullptr) {
    const QFileInfo root(dest);
    const QFileInfo manifestInfo(QDir(dest).filePath(manifestName));
    if (!root.isAbsolute() || !root.isDir() || root.isSymLink() || !manifestInfo.isFile() ||
        manifestInfo.isSymLink())
        return u"Cannot open backup manifest in %1"_s.arg(dest);
    const auto input = readBounded(manifestInfo.filePath(), InputBudget::backupManifest);
    if (!input)
        return u"Cannot read backup manifest in %1: %2"_s.arg(dest, input.message);
    const auto saved = QJsonDocument::fromJson(input.bytes).object();
    const auto mode = saved.value(u"scope"_s).toString();
    if (saved.value(u"version"_s).toInt() != 1 || (mode != u"initial"_s && mode != u"small"_s))
        return u"Invalid backup manifest in %1"_s.arg(dest);
    scope = mode == u"initial"_s ? Scope::Initial : Scope::Small;

    Inventory all;
    if (const auto error = scanControl(dest, all, guard, report); !error.isEmpty())
        return error;
    const QFileInfo capture(QDir(dest).filePath(captureName));
    const bool hasCapture = capture.exists() || capture.isSymLink();
    if (hasCapture && (scope != Scope::Initial || capture.isSymLink() || !capture.isFile()))
        return u"Unexpected probe capture in %1"_s.arg(dest);
    const QFileInfo sidecar(QDir(dest).filePath(stateName));
    const bool hasSidecar = sidecar.exists() || sidecar.isSymLink();
    QList<quint64> extras;
    if (hasCapture)
        extras.append(capture.size());
    if (hasSidecar)
        extras.append(sidecar.size());
    BackupReporter progress(report);
    progress.start(u"verify"_s, dest, all, scope, extras);
    if (const auto error =
            makeManifest(dest, all, scope, manifest, guard, report ? &progress : nullptr);
        !error.isEmpty())
        return error;
    if (hasCapture) {
        progress.beginItem(captureName);
        const auto digest = hashFile(capture.filePath(), report ? &progress : nullptr);
        if (digest.isEmpty())
            return u"Cannot hash the probe capture in %1"_s.arg(dest);
        manifest.insert(captureName, digest);
        progress.endItem();
    }
    std::optional<BackupState> snapshot;
    if (hasSidecar) {
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        progress.beginItem(stateName);
        if (!sidecar.isSymLink() && sidecar.isFile()) {
            const auto input = readBounded(sidecar.filePath(), InputBudget::backupState);
            if (!input)
                return u"Backup %1: %2"_s.arg(root.fileName(), input.message);
            snapshot = decodeBackupState(input.bytes);
            const auto digest = QCryptographicHash::hash(input.bytes, QCryptographicHash::Sha256);
            manifest.insert(stateName, digest.toHex());
            progress.advance(input.bytes.size());
        }
        if (!snapshot)
            return u"Backup %1 has an unreadable iput-state.json"_s.arg(root.fileName());
        progress.endItem();
    }
    for (auto it = all.cbegin(); it != all.cend(); ++it) {
        if (!it.value() && !manifest.contains(it.key()))
            return u"File outside the backup scope: %1"_s.arg(it.key());
    }
    if (saved.value(u"entries"_s).toObject() != manifestObject(manifest))
        return u"Backup paths or SHA-256 digests do not match in %1"_s.arg(dest);
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    if (state)
        *state = std::move(snapshot);
    return {};
}

FileStat statOf(const FileGeneration &file) {
    return {file.size, file.mtimeSeconds * 1000 + file.mtimeNs / 1000000};
}

FileStat statFile(const QString &path) {
    const auto file = FileGeneration::read(path);
    return file ? statOf(*file) : FileStat{};
}

QJsonObject statsObject(const Stats &stats) {
    QJsonObject object;
    for (auto it = stats.cbegin(); it != stats.cend(); ++it)
        object.insert(it.key(), QJsonObject{{u"size"_s, it->size}, {u"mtime"_s, it->mtime}});
    return object;
}

Stats statsFromObject(const QJsonObject &object) {
    Stats stats;
    for (auto it = object.begin(); it != object.end(); ++it) {
        const auto row = it.value().toObject();
        stats.insert(it.key(),
                     {row.value(u"size"_s).toInteger(-1), row.value(u"mtime"_s).toInteger(-1)});
    }
    return stats;
}

struct BaseBackup {
    QString root;
    Manifest digests;
    Stats stats; // Empty with legacy.
    bool legacy = true;
    qint64 created = 0;
};

// The digest to reuse for an unchanged media file, or none to read it from the device.
std::optional<QByteArray> reusableDigest(const BaseBackup &base, const QString &relative,
                                         const FileStat &now) {
    const auto digest = base.digests.value(relative);
    if (digest.isEmpty() || now.size < 0 || smallEntry(relative, false))
        return std::nullopt;
    const bool unchanged =
        base.legacy ? QFileInfo(QDir(base.root).filePath(relative)).size() == now.size &&
                          now.mtime < base.created - legacyMarginMs
                    : base.stats.value(relative) == now && now.mtime < base.created - racyMs;
    return unchanged ? std::optional(digest) : std::nullopt;
}

// The newest published full backup in parent with the same probe capture.
// Published backups were verified before publication; reused files are checked again.
std::optional<BaseBackup> findBaseBackup(const QString &parent, const QByteArray &raw,
                                         const ReportBackup &report) {
    BackupProgress progress{.phase = u"find-base"_s};
    if (report)
        report(progress);
    const auto capture =
        raw.isEmpty() ? QString{}
                      : QString::fromLatin1(
                            QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex());
    std::optional<BaseBackup> best;
    const auto backups = QDir(parent).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot |
                                                    QDir::NoSymLinks | QDir::Hidden);
    progress.itemsTotal = quint32(backups.size());
    for (const auto &info : backups) {
        progress.currentItem = info.fileName();
        if (report)
            report(progress);
        ++progress.itemsDone;
        const QFileInfo manifest(QDir(info.filePath()).filePath(manifestName));
        if (info.fileName().endsWith(u".partial"_s) || !manifest.isFile() || manifest.isSymLink())
            continue;
        const auto created = manifest.lastModified().toMSecsSinceEpoch();
        if (best && created <= best->created)
            continue;
        const auto input = readBounded(manifest.filePath(), InputBudget::backupManifest);
        if (!input)
            continue;
        progress.bytesDone = progress.bytesRead += quint64(input.bytes.size());
        if (report) {
            auto reading = progress;
            --reading.itemsDone;
            report(reading);
        }
        const auto saved = QJsonDocument::fromJson(input.bytes).object();
        const auto entries = saved.value(u"entries"_s).toObject();
        if (saved.value(u"version"_s).toInt() != 1 ||
            saved.value(u"scope"_s).toString() != u"initial"_s ||
            entries.value(captureName).toString() != capture)
            continue;
        BaseBackup base{.root = info.absoluteFilePath(),
                        .stats = statsFromObject(saved.value(statsKey).toObject()),
                        .legacy = !saved.contains(statsKey),
                        .created = created};
        for (auto it = entries.begin(); it != entries.end(); ++it)
            base.digests.insert(it.key(), it.value().toString().toLatin1());
        best = std::move(base);
    }
    progress.currentItem.clear();
    if (report)
        report(progress);
    return best;
}

// Where a new backup may take files from instead of the device, in this order.
struct LocalSources {
    QString previousRoot;
    Manifest previous; // Unchanged media in the previous backup, which nobody edits.
    FindStoredCopy storedCopy;
};

struct LocalFile {
    QString path;
    QByteArray digest;
    bool mayHardlink = false;
};

std::optional<LocalFile> localFileFor(const LocalSources &local, const QString &mount,
                                      const QString &relative) {
    if (const auto known = local.previous.value(relative); !known.isEmpty())
        return LocalFile{QDir(local.previousRoot).filePath(relative), known, true};
    if (!local.storedCopy || smallEntry(relative, false))
        return std::nullopt;
    const auto file = MountedFileGeneration::find(mount, QDir(mount).filePath(relative));
    const auto stored = file ? local.storedCopy(*file) : std::nullopt;
    return stored ? std::optional(LocalFile{stored->path, stored->sha256.toHex(), false})
                  : std::nullopt;
}

LocalFiles expectedLocalFiles(const LocalSources &local, const QString &mount, const Stats &stats) {
    LocalFiles files;
    for (auto it = stats.cbegin(); it != stats.cend(); ++it) {
        if (it->size < 0 || !localFileFor(local, mount, it.key()))
            continue;
        files.paths.insert(it.key());
        files.bytes += quint64(it->size);
    }
    return files;
}

// Copies one file into a new backup and returns its digest.
QString backupFile(const QString &mount, const QString &relative, const FileStat &inspected,
                   const QString &dest, const LocalSources &local, const BackupGuard &guard,
                   BackupReporter *progress, const CountChunk &counted, QByteArray &digest) {
    const auto source = QDir(mount).filePath(relative);
    if (const auto file = localFileFor(local, mount, relative);
        file && takeLocalCopy(file->path, dest, file->digest, file->mayHardlink, guard, progress)
                    .isEmpty()) {
        digest = file->digest;
        return {};
    }
    // Taking a local copy may have ended because the backup was cancelled or the device left.
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    const OpenMediaGeneration opened(source, true);
    if (!opened.identity)
        return u"Cannot read %1 in %2"_s.arg(relative, mount);
    if (statOf(*opened.identity) != inspected)
        return u"Source changed during backup: %1"_s.arg(source);
    if (progress)
        progress->readsDevice();
    digest.clear();
    if (const auto error = copyHashed(opened.descriptorPath(), dest, digest, guard, progress,
                                      counted, BytesFrom::Source);
        !error.isEmpty())
        return error;
    return opened.unchanged() ? QString{} : u"Source changed during copy: %1"_s.arg(source);
}

// Copies the device into a new folder. The manifest describes the bytes that were copied.
QString copyDevice(const QString &mount, const QString &to, const Inventory &all, Scope scope,
                   const Stats &stats, const LocalSources &local, const BackupGuard &guard,
                   BackupReporter *progress, const CountSourceRead &sourceRead,
                   Manifest &manifest) {
    for (const auto &relative : copyOrder(all.keys())) {
        const bool directory = all.value(relative);
        if (!inScope(relative, directory, scope))
            continue;
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        const QFileInfo target(QDir(to).filePath(relative));
        if (!QDir().mkpath(directory ? target.filePath() : target.path()))
            return u"Cannot create directory for %1"_s.arg(target.filePath());
        QByteArray digest; // Stays empty for a directory.
        if (!directory) {
            if (progress)
                progress->beginItem(relative, quint64(qMax<qint64>(0, stats.value(relative).size)));
            const auto error =
                backupFile(mount, relative, stats.value(relative), target.filePath(), local, guard,
                           progress, countFor(sourceRead, relative), digest);
            if (!error.isEmpty())
                return error;
            if (progress)
                progress->endItem();
        }
        manifest.insert(relative, digest);
    }
    return {};
}

// Every file is read once, so a change is noticed by its size and time instead of a second read.
QString changedSource(const QString &mount, const Stats &stats, const BackupGuard &guard) {
    for (auto it = stats.cbegin(); it != stats.cend(); ++it) {
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        const auto path = QDir(mount).filePath(it.key());
        if (statFile(path) != *it)
            return u"Source changed during backup: %1"_s.arg(path);
    }
    return {};
}

QString createBackup(const QString &mountPoint, const QString &dest, Scope scope,
                     const QByteArray &raw, const BackupGuard &guard, const ReportBackup &report,
                     const std::optional<BackupState> &state,
                     const CountSourceRead &sourceRead = {},
                     const FindStoredCopy &storedCopy = {}) {
    if (!QDir::isAbsolutePath(mountPoint) || !QDir::isAbsolutePath(dest) ||
        mountPoint.contains(u'\0') || dest.contains(u'\0'))
        return u"Backup requires absolute mount and destination paths"_s;
    const QFileInfo final(QDir::cleanPath(dest));
    const auto finalParent = QFileInfo(final.path()).canonicalFilePath();
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    const auto canonicalMount = QFileInfo(mountPoint).canonicalFilePath();
    const auto partial = final.filePath() + u".partial"_s;
    if (canonicalMount.isEmpty() || finalParent.isEmpty() ||
        isWithin(finalParent, canonicalMount) || final.exists() || final.isSymLink())
        return u"Backup needs an existing parent off the mount and a new destination: %1"_s.arg(
            dest);

    Inventory all;
    Manifest manifest;
    if (const auto error = scanControl(mountPoint, all, guard, report); !error.isEmpty())
        return error;
    Stats stats;
    BackupProgress inspecting{.phase = u"inspect-source"_s, .itemsTotal = quint32(all.size())};
    if (report)
        report(inspecting);
    for (auto it = all.cbegin(); it != all.cend(); ++it) {
        inspecting.currentItem = it.key();
        if (report)
            report(inspecting);
        ++inspecting.itemsDone;
        if (!it.value() && inScope(it.key(), false, scope))
            stats.insert(it.key(), statFile(QDir(mountPoint).filePath(it.key())));
    }
    LocalSources local{.storedCopy = scope == Scope::Initial ? storedCopy : FindStoredCopy{}};
    if (const auto base =
            scope == Scope::Initial ? findBaseBackup(finalParent, raw, report) : std::nullopt) {
        local.previousRoot = base->root;
        BackupProgress comparing{.phase = u"compare-base"_s, .itemsTotal = quint32(stats.size())};
        if (report)
            report(comparing);
        for (auto it = stats.cbegin(); it != stats.cend(); ++it) {
            comparing.currentItem = it.key();
            if (report)
                report(comparing);
            ++comparing.itemsDone;
            if (const auto digest = reusableDigest(*base, it.key(), *it))
                local.previous.insert(it.key(), *digest);
        }
    }
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    if (!QDir().mkdir(partial))
        return u"Cannot create new backup workspace: %1"_s.arg(partial);
    QMap<QString, QByteArray> extraFiles;
    if (!raw.isEmpty())
        extraFiles.insert(captureName, raw);
    if (state)
        extraFiles.insert(stateName, encodeBackupState(*state));
    QList<quint64> extraSizes;
    for (const auto &bytes : std::as_const(extraFiles))
        extraSizes.append(bytes.size());
    BackupReporter progress(report);
    progress.start(u"copy"_s, mountPoint, all, scope, extraSizes,
                   report ? expectedLocalFiles(local, mountPoint, stats) : LocalFiles{});
    QString error = copyDevice(mountPoint, partial, all, scope, stats, local, guard,
                               report ? &progress : nullptr, sourceRead, manifest);
    if (error.isEmpty())
        error = changedSource(mountPoint, stats, guard);
    if (error.isEmpty())
        error = check(guard);
    for (auto it = extraFiles.cbegin(); error.isEmpty() && it != extraFiles.cend(); ++it) {
        progress.beginItem(it.key(), quint64(it.value().size()));
        error = writeBytes(QDir(partial).filePath(it.key()), it.value());
        if (!error.isEmpty())
            break;
        progress.advance(it.value().size(), BytesFrom::LocalCopy);
        progress.endItem();
        manifest.insert(it.key(),
                        QCryptographicHash::hash(it.value(), QCryptographicHash::Sha256).toHex());
        error = check(guard);
    }
    if (error.isEmpty())
        error = check(guard);
    if (error.isEmpty()) {
        const QJsonObject saved{{u"version"_s, 1},
                                {u"scope"_s, scope == Scope::Initial ? u"initial"_s : u"small"_s},
                                {u"entries"_s, manifestObject(manifest)},
                                {statsKey, statsObject(stats)}};
        error = writeBytes(QDir(partial).filePath(manifestName), QJsonDocument(saved).toJson());
    }
    if (error.isEmpty()) {
        Scope verifiedScope;
        Manifest verified;
        error = loadVerified(partial, verifiedScope, verified, guard, report);
    }
    if (error.isEmpty())
        error = check(guard);
    if (error.isEmpty() && report)
        report({.phase = u"publish"_s, .left = BackupWork{}});
    if (error.isEmpty() && !QDir().rename(partial, final.filePath()))
        error = u"Cannot publish backup at %1"_s.arg(dest);
    // Keep a failed workspace visibly partial. Never remove a user's earlier backup.
    return error;
}

QString checkRestorePaths(const Inventory &present, const Manifest &expected) {
    QMap<QString, QString> spellings;
    for (auto it = present.cbegin(); it != present.cend(); ++it)
        spellings.insert(it.key().toCaseFolded(), it.key());
    for (auto it = expected.cbegin(); it != expected.cend(); ++it) {
        // Also check parents not stored by the small manifest.
        QString path = it.key();
        bool directory = it.value().isEmpty();
        while (!path.isEmpty()) {
            const auto existing = spellings.value(path.toCaseFolded());
            if (!existing.isEmpty() && (existing != path || present.value(existing) != directory))
                return u"Restore path conflict: %1 and %2"_s.arg(existing, path);
            const auto slash = path.lastIndexOf(u'/');
            path = slash < 0 ? QString{} : path.left(slash);
            directory = true;
        }
    }
    return {};
}

QString removeExtras(const QString &mount, const Inventory &present, Scope scope,
                     const Manifest &expected, const BackupGuard &guard,
                     const ReportBackup &report) {
    const auto phase = u"clean-restore"_s;
    if (report)
        report({.phase = phase});
    quint32 done = 0;
    // Reverse lexical order visits children before parents. Never recursively delete.
    for (auto it = present.cend(); it != present.cbegin();) {
        --it;
        if (expected.contains(it.key()) || !inScope(it.key(), it.value(), scope))
            continue;
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        if (report)
            report({phase, done, 0, 0, 0, it.key()});
        const auto file = QDir(mount).filePath(it.key());
        if (!(it.value() ? QDir().rmdir(file) : QFile::remove(file)))
            return u"Cannot remove entry not in backup: %1"_s.arg(file);
        ++done;
    }
    return {};
}

} // namespace

QString createSmallBackup(const QString &mountPoint, const QString &dest, const BackupGuard &guard,
                          const std::optional<BackupState> &state, const ReportBackup &progress) {
    return createBackup(mountPoint, dest, Scope::Small, {}, guard, progress, state);
}

QString createInitialBackup(const QString &mountPoint, const QString &dest,
                            const QByteArray &rawSysInfoExtended, const BackupGuard &guard,
                            const ReportBackup &progress, const std::optional<BackupState> &state,
                            const CountSourceRead &sourceRead, const FindStoredCopy &storedCopy) {
    return createBackup(mountPoint, dest, Scope::Initial, rawSysInfoExtended, guard, progress,
                        state, sourceRead, storedCopy);
}

std::optional<BackupScope> backupScope(const QString &directory) {
    const QFileInfo manifest(QDir(directory).filePath(manifestName));
    if (!manifest.isFile() || manifest.isSymLink())
        return std::nullopt;
    const auto input = readBounded(manifest.filePath(), InputBudget::backupManifest);
    if (!input)
        return std::nullopt;
    const auto doc = QJsonDocument::fromJson(input.bytes).object();
    if (doc.value(u"version"_s).toInt() != 1)
        return std::nullopt;
    const auto scope = doc.value(u"scope"_s).toString();
    if (scope == u"initial"_s)
        return BackupScope::Full;
    if (scope == u"small"_s)
        return BackupScope::Database;
    return std::nullopt;
}

QString backupScopeName(BackupScope scope) {
    return scope == BackupScope::Full ? u"full"_s : u"database"_s;
}

QString verifyBackup(const QString &dest, const BackupGuard &guard, BackupScope *verifiedScope,
                     std::optional<BackupState> *state, const ReportBackup &progress) {
    Scope scope;
    Manifest manifest;
    const auto error = loadVerified(dest, scope, manifest, guard, progress, state);
    if (error.isEmpty() && verifiedScope)
        *verifiedScope = scope == Scope::Initial ? BackupScope::Full : BackupScope::Database;
    return error;
}

QString verifyInitialBackup(const QString &dest, const BackupGuard &guard, BackupSizes *sizes,
                            const ReportBackup &progress) {
    Scope scope;
    Manifest manifest;
    if (const auto error = loadVerified(dest, scope, manifest, guard, progress); !error.isEmpty())
        return error;
    if (scope != Scope::Initial || !manifest.contains(captureName))
        return u"Expected a full backup with raw SysInfoExtended"_s;
    if (sizes) {
        sizes->clear();
        for (auto it = manifest.cbegin(); it != manifest.cend(); ++it)
            sizes->insert(it.key(), it.value().isEmpty()
                                        ? -1
                                        : QFileInfo(QDir(dest).filePath(it.key())).size());
    }
    return check(guard);
}

QString checkInitialBackupSizes(const QString &dest, const BackupSizes &sizes,
                                const BackupGuard &guard, const ReportBackup &report) {
    const QFileInfo root(dest), manifest(QDir(dest).filePath(manifestName));
    if (sizes.isEmpty() || !root.isDir() || root.isSymLink() || !manifest.isFile() ||
        manifest.isSymLink())
        return u"Verified backup manifest is unavailable"_s;
    BackupProgress progress{u"verify"_s, 0, quint32(sizes.size())};
    if (report)
        report(progress);
    for (auto it = sizes.cbegin(); it != sizes.cend(); ++it) {
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        progress.currentItem = it.key();
        if (report)
            report(progress);
        const QFileInfo entry(QDir(dest).filePath(it.key()));
        if (entry.isSymLink() ||
            (it.value() < 0 ? !entry.isDir() : !entry.isFile() || entry.size() != it.value()))
            return u"Verified backup entry is missing or changed size: %1"_s.arg(it.key());
        ++progress.itemsDone;
    }
    return check(guard);
}
static QString checkRestoreSpace(const QDir &source, const QDir &mount, const Manifest &expected,
                                 const Inventory &present, const QString &preserved,
                                 quint64 available, const BackupGuard &preflight,
                                 const ReportBackup &report) {
    auto space = available;
    const auto order = copyOrder(expected.keys());
    BackupProgress progress{u"check-restore"_s, 0, quint32(order.size())};
    for (const auto &relative : order) {
        if (const auto error = check(preflight); !error.isEmpty())
            return error;
        progress.currentItem = relative;
        if (report)
            report(progress);
        ++progress.itemsDone;
        const auto &digest = expected[relative];
        if (digest.isEmpty() || relative == preserved)
            continue;
        const auto target = mount.filePath(relative);
        if (!entryNeedsCopy(target, relative, digest))
            continue;
        const auto bytes = quint64(QFileInfo(source.filePath(relative)).size());
        if (bytes > space)
            return u"Not enough space to restore: %1 needs %2 bytes; %3 bytes available at this copy"_s
                .arg(relative)
                .arg(bytes)
                .arg(space);
        space -= bytes;
        if (!present.value(relative, true))
            space += quint64(QFileInfo(target).size()); // The old file is freed only at commit.
    }
    return {};
}

QString restoreBackup(const QString &backup, const QString &mountPoint, const BackupGuard &guard,
                      const BackupGuard &beginCommit, const BackupGuard &preflight,
                      bool preserveIdentity, std::optional<BackupScope> requiredScope,
                      std::optional<BackupState> *state,
                      const RestoreAvailableBytes &availableBytes, const ReportBackup &report) {
    if (!QDir::isAbsolutePath(mountPoint) || mountPoint.contains(u'\0'))
        return u"Restore requires an absolute mount path"_s;
    const auto mount = QFileInfo(mountPoint).canonicalFilePath();
    const auto source = QFileInfo(backup).canonicalFilePath();
    if (mount.isEmpty() || source.isEmpty() || isWithin(source, mount) || isWithin(mount, source))
        return u"Restore requires a backup separate from the mounted device"_s;
    Scope scope;
    Manifest expected;
    std::optional<BackupState> snapshot;
    if (const auto error = loadVerified(backup, scope, expected, preflight, report, &snapshot);
        !error.isEmpty())
        return error;
    if (requiredScope &&
        *requiredScope != (scope == Scope::Initial ? BackupScope::Full : BackupScope::Database))
        return u"Backup scope changed before restore"_s;
    expected.remove(captureName);
    expected.remove(stateName);

    Inventory present;
    if (const auto error = scanControl(mountPoint, present, guard, report, u"check-restore"_s);
        !error.isEmpty())
        return error;
    if (const auto error = checkRestorePaths(present, expected); !error.isEmpty())
        return error;
    const auto preserved = preserveIdentity ? u"iPod_Control/Device/SysInfoExtended"_s : QString{};
    if (preserveIdentity &&
        (expected.value(preserved).isEmpty() || present.value(preserved, true) ||
         hashFile(QDir(mountPoint).filePath(preserved)) != expected.value(preserved)))
        return u"Cannot restore a backup with different on-device SysInfoExtended bytes"_s;
    if (scope == Scope::Initial) {
        const QStorageInfo storage(mount);
        const auto free = availableBytes      ? availableBytes(mount)
                          : storage.isReady() ? storage.bytesAvailable()
                                              : -1;
        if (free < 0)
            return u"Cannot determine free space for iPod restore"_s;
        if (const auto error = checkRestoreSpace(QDir(source), QDir(mountPoint), expected, present,
                                                 preserved, quint64(free), preflight, report);
            !error.isEmpty())
            return error;
    }
    if (const auto error = check(beginCommit); !error.isEmpty())
        return error;
    Inventory sourceFiles;
    for (auto it = expected.cbegin(); it != expected.cend(); ++it)
        if (it.key() != preserved)
            sourceFiles.insert(it.key(), it.value().isEmpty());
    BackupReporter progress(report);
    progress.start(u"copy-restore"_s, source, sourceFiles, scope);
    if (const auto error = copyManifest(source, mountPoint, expected, guard, preserved,
                                        report ? &progress : nullptr);
        !error.isEmpty())
        return error;
    if (const auto error = removeExtras(mountPoint, present, scope, expected, guard, report);
        !error.isEmpty())
        return error;

    Inventory restored;
    Manifest actual;
    if (const auto error = scanControl(mountPoint, restored, guard, report, u"finish-restore"_s);
        !error.isEmpty())
        return error;
    progress.start(u"finish-restore"_s, mountPoint, restored, scope);
    if (const auto error =
            makeManifest(mountPoint, restored, scope, actual, guard, report ? &progress : nullptr);
        !error.isEmpty())
        return error;
    if (actual != expected)
        return u"Restored device does not match backup"_s;
    if (state)
        *state = std::move(snapshot);
    return {};
}

} // namespace iput::core
