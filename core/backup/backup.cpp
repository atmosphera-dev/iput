// SPDX-License-Identifier: GPL-3.0-or-later
#include "backup/backup.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QSaveFile>
#include <QSet>

#include <filesystem>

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

QString scanControl(const QString &root, Inventory &files, const BackupGuard &guard) {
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
    }
    return error ? u"Cannot enumerate iPod_Control in %1: %2"_s.arg(
                       root, QString::fromLocal8Bit(error.message().c_str()))
                 : check(guard);
}

bool inScope(const QString &path, bool directory, Scope scope) {
    return path == controlName || scope == Scope::Initial || smallEntry(path, directory);
}

QByteArray hashFile(const QString &path) {
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        return {};
    return hash.result().toHex();
}

QString makeManifest(const QString &root, const Inventory &all, Scope scope, Manifest &manifest,
                     const BackupGuard &guard) {
    for (auto it = all.cbegin(); it != all.cend(); ++it) {
        if (!inScope(it.key(), it.value(), scope))
            continue;
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        const auto path = QDir(root).filePath(it.key());
        const QByteArray digest = it.value() ? QByteArray{} : hashFile(path);
        if (!it.value() && digest.isEmpty())
            return u"Cannot hash %1 in %2"_s.arg(it.key(), root);
        manifest.insert(it.key(), digest);
    }
    return check(guard);
}

QString writeBytes(const QString &path, const QByteArray &bytes) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return u"Cannot write %1: %2"_s.arg(path, file.errorString());
    return {};
}

QString copyVerified(const QString &source, const QString &dest, const QByteArray &expected,
                     const BackupGuard &guard) {
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    QFile input(source);
    QSaveFile output(dest);
    if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly))
        return u"Cannot open %1 or %2 for copying"_s.arg(source, dest);

    QCryptographicHash hash(QCryptographicHash::Sha256);
    char buffer[64 * 1024];
    for (;;) {
        const qint64 count = input.read(buffer, sizeof(buffer));
        if (count < 0 || (count > 0 && output.write(buffer, count) != count))
            return u"Copy failed: %1 -> %2"_s.arg(source, dest);
        if (count == 0)
            break;
        hash.addData(QByteArrayView(buffer, count));
    }
    if (hash.result().toHex() != expected)
        return u"Source changed during copy: %1"_s.arg(source);
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    if (!output.commit() || hashFile(dest) != expected)
        return u"Cannot commit or verify copy: %1"_s.arg(dest);
    return {};
}

QString copyManifest(const QString &from, const QString &to, const Manifest &manifest,
                     const BackupGuard &guard, const QString &preserved = {}) {
    QString database;
    for (auto it = manifest.cbegin(); it != manifest.cend(); ++it) {
        const QFileInfo target(QDir(to).filePath(it.key()));
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        if (it.key() == preserved) {
            if (hashFile(target.filePath()) != it.value())
                return u"Device-file identity changed during restore"_s;
            continue;
        }
        if (!QDir().mkpath(it.value().isEmpty() ? target.filePath() : target.path()))
            return u"Cannot create directory for %1"_s.arg(target.filePath());
        if (it.value().isEmpty())
            continue;
        if (isDatabase(it.key())) {
            database = it.key();
            continue;
        }
        if (hashFile(target.filePath()) == it.value())
            continue;
        const auto source = QDir(from).filePath(it.key());
        const auto error = copyVerified(source, target.filePath(), it.value(), guard);
        if (!error.isEmpty())
            return error;
    }
    // Install the DB after the files it may reference.
    return database.isEmpty()
               ? QString{}
               : copyVerified(QDir(from).filePath(database), QDir(to).filePath(database),
                              manifest.value(database), guard);
}

QJsonObject manifestObject(const Manifest &manifest) {
    QJsonObject entries;
    for (auto it = manifest.cbegin(); it != manifest.cend(); ++it)
        entries.insert(it.key(), QString::fromLatin1(it.value()));
    return entries;
}

QString loadVerified(const QString &dest, Scope &scope, Manifest &manifest,
                     const BackupGuard &guard) {
    const QFileInfo root(dest);
    const QFileInfo manifestInfo(QDir(dest).filePath(manifestName));
    QFile file(manifestInfo.filePath());
    if (!root.isAbsolute() || !root.isDir() || root.isSymLink() || !manifestInfo.isFile() ||
        manifestInfo.isSymLink() || !file.open(QIODevice::ReadOnly))
        return u"Cannot open backup manifest in %1"_s.arg(dest);
    const auto saved = QJsonDocument::fromJson(file.readAll()).object();
    const auto mode = saved.value(u"scope"_s).toString();
    if (saved.value(u"version"_s).toInt() != 1 || (mode != u"initial"_s && mode != u"small"_s))
        return u"Invalid backup manifest in %1"_s.arg(dest);
    scope = mode == u"initial"_s ? Scope::Initial : Scope::Small;

    Inventory all;
    if (const auto error = scanControl(dest, all, guard); !error.isEmpty())
        return error;
    if (const auto error = makeManifest(dest, all, scope, manifest, guard); !error.isEmpty())
        return error;
    const QFileInfo capture(QDir(dest).filePath(captureName));
    if (capture.exists() || capture.isSymLink()) {
        if (scope != Scope::Initial || capture.isSymLink() || !capture.isFile())
            return u"Unexpected probe capture in %1"_s.arg(dest);
        const auto digest = hashFile(capture.filePath());
        if (digest.isEmpty())
            return u"Cannot hash the probe capture in %1"_s.arg(dest);
        manifest.insert(captureName, digest);
    }
    for (auto it = all.cbegin(); it != all.cend(); ++it) {
        if (!it.value() && !manifest.contains(it.key()))
            return u"File outside the backup scope: %1"_s.arg(it.key());
    }
    return saved.value(u"entries"_s).toObject() == manifestObject(manifest)
               ? QString{}
               : u"Backup paths or SHA-256 digests do not match in %1"_s.arg(dest);
}

QString createBackup(const QString &mountPoint, const QString &dest, Scope scope,
                     const QByteArray &raw, const BackupGuard &guard) {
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
    if (const auto error = scanControl(mountPoint, all, guard); !error.isEmpty())
        return error;
    if (const auto error = makeManifest(mountPoint, all, scope, manifest, guard); !error.isEmpty())
        return error;
    if (const auto error = check(guard); !error.isEmpty())
        return error;
    if (!QDir().mkdir(partial))
        return u"Cannot create new backup workspace: %1"_s.arg(partial);
    QString error = copyManifest(mountPoint, partial, manifest, guard);
    if (error.isEmpty())
        error = check(guard);
    if (error.isEmpty() && !raw.isEmpty()) {
        error = writeBytes(QDir(partial).filePath(captureName), raw);
        const auto digest = QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex();
        manifest.insert(captureName, digest);
    }
    if (error.isEmpty())
        error = check(guard);
    if (error.isEmpty()) {
        const QJsonObject saved{{u"version"_s, 1},
                                {u"scope"_s, scope == Scope::Initial ? u"initial"_s : u"small"_s},
                                {u"entries"_s, manifestObject(manifest)}};
        error = writeBytes(QDir(partial).filePath(manifestName), QJsonDocument(saved).toJson());
    }
    if (error.isEmpty())
        error = verifyBackup(partial, guard);
    if (error.isEmpty())
        error = check(guard);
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
                     const Manifest &expected, const BackupGuard &guard) {
    // Reverse lexical order visits children before parents. Never recursively delete.
    for (auto it = present.cend(); it != present.cbegin();) {
        --it;
        if (expected.contains(it.key()) || !inScope(it.key(), it.value(), scope))
            continue;
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        const auto file = QDir(mount).filePath(it.key());
        if (!(it.value() ? QDir().rmdir(file) : QFile::remove(file)))
            return u"Cannot remove entry not in backup: %1"_s.arg(file);
    }
    return {};
}

} // namespace

QString createSmallBackup(const QString &mountPoint, const QString &dest,
                          const BackupGuard &guard) {
    return createBackup(mountPoint, dest, Scope::Small, {}, guard);
}

QString createInitialBackup(const QString &mountPoint, const QString &dest,
                            const QByteArray &rawSysInfoExtended, const BackupGuard &guard) {
    return createBackup(mountPoint, dest, Scope::Initial, rawSysInfoExtended, guard);
}

QString verifyBackup(const QString &dest, const BackupGuard &guard) {
    Scope scope;
    Manifest manifest;
    return loadVerified(dest, scope, manifest, guard);
}

QString verifyInitialBackup(const QString &dest, const BackupGuard &guard, BackupSizes *sizes) {
    Scope scope;
    Manifest manifest;
    if (const auto error = loadVerified(dest, scope, manifest, guard); !error.isEmpty())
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
                                const BackupGuard &guard) {
    const QFileInfo root(dest), manifest(QDir(dest).filePath(manifestName));
    if (sizes.isEmpty() || !root.isDir() || root.isSymLink() || !manifest.isFile() ||
        manifest.isSymLink())
        return u"Verified backup manifest is unavailable"_s;
    for (auto it = sizes.cbegin(); it != sizes.cend(); ++it) {
        if (const auto error = check(guard); !error.isEmpty())
            return error;
        const QFileInfo entry(QDir(dest).filePath(it.key()));
        if (entry.isSymLink() ||
            (it.value() < 0 ? !entry.isDir() : !entry.isFile() || entry.size() != it.value()))
            return u"Verified backup entry is missing or changed size: %1"_s.arg(it.key());
    }
    return check(guard);
}
QString restoreBackup(const QString &backup, const QString &mountPoint, const BackupGuard &guard,
                      const BackupGuard &beginCommit, const BackupGuard &preflight,
                      bool preserveIdentity) {
    if (!QDir::isAbsolutePath(mountPoint) || mountPoint.contains(u'\0'))
        return u"Restore requires an absolute mount path"_s;
    const auto mount = QFileInfo(mountPoint).canonicalFilePath();
    const auto source = QFileInfo(backup).canonicalFilePath();
    if (mount.isEmpty() || source.isEmpty() || isWithin(source, mount) || isWithin(mount, source))
        return u"Restore requires a backup separate from the mounted device"_s;
    Scope scope;
    Manifest expected;
    if (const auto error = loadVerified(backup, scope, expected, preflight); !error.isEmpty())
        return error;
    expected.remove(captureName);

    Inventory present;
    if (const auto error = scanControl(mountPoint, present, guard); !error.isEmpty())
        return error;
    if (const auto error = checkRestorePaths(present, expected); !error.isEmpty())
        return error;
    const auto preserved = preserveIdentity ? u"iPod_Control/Device/SysInfoExtended"_s : QString{};
    if (preserveIdentity &&
        (expected.value(preserved).isEmpty() || present.value(preserved, true) ||
         hashFile(QDir(mountPoint).filePath(preserved)) != expected.value(preserved)))
        return u"Cannot restore a backup with different on-device SysInfoExtended bytes"_s;
    if (const auto error = check(beginCommit); !error.isEmpty())
        return error;
    if (const auto error = copyManifest(source, mountPoint, expected, guard, preserved);
        !error.isEmpty())
        return error;
    if (const auto error = removeExtras(mountPoint, present, scope, expected, guard);
        !error.isEmpty())
        return error;

    Inventory restored;
    Manifest actual;
    if (const auto error = scanControl(mountPoint, restored, guard); !error.isEmpty())
        return error;
    if (const auto error = makeManifest(mountPoint, restored, scope, actual, guard);
        !error.isEmpty())
        return error;
    return actual == expected ? QString{} : u"Restored device does not match backup"_s;
}

} // namespace iput::core
