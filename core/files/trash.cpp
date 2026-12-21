// SPDX-License-Identifier: GPL-3.0-or-later
#include "files/trash.h"
#include "files/media_generation.h"
#include "files/rename.h"
#include "media/conversion_cache.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <cerrno>
#include <sys/stat.h>

namespace iput::core {
using namespace Qt::StringLiterals;
namespace {

bool cleanTrashInfo(const QString &trashPath) {
    const QFileInfo info(trashPath);
    auto dir = info.absoluteDir();
    if (dir.dirName() != u"files"_s || !dir.cdUp())
        return false;
    const auto infoPath = dir.filePath(u"info/"_s + info.fileName() + u".trashinfo"_s);
    return !QFileInfo::exists(infoPath) || QFile::remove(infoPath);
}

} // namespace

std::optional<MediaError> moveFileToTrash(const QString &path, QString &trashPath) {
    const QFileInfo source(path);
    if (!source.isAbsolute() || !source.isFile() || source.isSymLink() || path.contains(u'\0'))
        return MediaError{MediaFailure::Io, {}};
    // Qt creates Trash itself but not the XDG data directory parent.
    const auto data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (!QDir().mkpath(data))
        return MediaError{MediaFailure::TrashUnavailable,
                          u"Cannot create desktop Trash data directory: %1"_s.arg(data)};
    if (!QFile::moveToTrash(path, &trashPath))
        return MediaError{MediaFailure::TrashUnavailable, {}};
    return std::nullopt;
}

std::optional<MediaError> restoreTrashedFile(const QString &trashPath, const QString &target,
                                             QString *notice) {
    const QFileInfo source(trashPath), destination(target);
    if (!source.isAbsolute() || !source.isFile() || source.isSymLink() || !destination.isAbsolute())
        return MediaError{MediaFailure::Io, {}};
    int error = 0;
    QString diagnostic;
    if (!renameNewFile(trashPath, target, &diagnostic, &error))
        return MediaError{error == EEXIST ? MediaFailure::RestoreConflict : MediaFailure::Io,
                          diagnostic};
    if (!cleanTrashInfo(trashPath) && notice)
        *notice = u"Restored file; could not remove the desktop Trash info entry"_s;
    return std::nullopt;
}

namespace {
bool verifiedSource(const OpenMediaGeneration &source, const QByteArray &hash) {
    return source.identity && !hash.isEmpty() && sha256File(source.descriptorPath()) == hash &&
           source.unchanged();
}

bool verifiedMove(const OpenMediaGeneration &source, const QString &destination,
                  const QByteArray &hash, QByteArray &actual) {
    actual = sha256File(source.descriptorPath());
    return actual == hash && source.matchesMovedPath(destination);
}

MediaError rollbackUnexpectedMove(const QString &from, const QString &to, bool trashInfo) {
    QString error;
    if (!renameNewFile(from, to, &error))
        return {MediaFailure::VerifyFailed, error, from};
    if (trashInfo)
        cleanTrashInfo(from);
    return {MediaFailure::VerifyFailed, {}};
}
} // namespace

std::optional<MediaError> trashVerifiedFile(const QString &path, const QByteArray &hash,
                                            QString &trashPath, QByteArray &movedHash,
                                            const std::function<void()> &beforeMove) {
    const OpenMediaGeneration source(path, true);
    if (!verifiedSource(source, hash))
        return MediaError{MediaFailure::VerifyFailed, {}};
    if (beforeMove)
        beforeMove();
    if (const auto failure = moveFileToTrash(path, trashPath))
        return failure;
    if (!verifiedMove(source, trashPath, hash, movedHash))
        return rollbackUnexpectedMove(trashPath, path, true);
    return std::nullopt;
}

QByteArray directoryIdentity(const QString &path) {
    struct stat info{};
    if (path.contains(u'\0') || ::lstat(QFile::encodeName(path).constData(), &info) != 0 ||
        !S_ISDIR(info.st_mode))
        return {};
    return QByteArray::number(quint64(info.st_dev)) + ':' +
           QByteArray::number(quint64(info.st_ino));
}

std::optional<MediaError> trashVerifiedDirectory(const QString &path, const QByteArray &identity,
                                                 QString &trashPath) {
    if (!QFileInfo(path).isAbsolute() || identity.isEmpty() || directoryIdentity(path) != identity)
        return MediaError{MediaFailure::VerifyFailed, {}};
    const auto data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (!QDir().mkpath(data))
        return MediaError{MediaFailure::TrashUnavailable,
                          u"Cannot create desktop Trash data directory: %1"_s.arg(data)};
    if (!QFile::moveToTrash(path, &trashPath))
        return MediaError{MediaFailure::TrashUnavailable, {}};
    if (directoryIdentity(trashPath) != identity)
        return rollbackUnexpectedMove(trashPath, path, true);
    return std::nullopt;
}

std::optional<MediaError> restoreVerifiedTrashDirectory(const QString &trashPath,
                                                        const QString &target,
                                                        const QByteArray &identity) {
    if (!QFileInfo(target).isAbsolute() || identity.isEmpty() ||
        directoryIdentity(trashPath) != identity)
        return MediaError{MediaFailure::VerifyFailed, {}};
    int error = 0;
    QString diagnostic;
    if (!renameNewFile(trashPath, target, &diagnostic, &error))
        return MediaError{error == EEXIST || error == ENOTEMPTY ? MediaFailure::RestoreConflict
                                                                : MediaFailure::Io,
                          diagnostic};
    if (directoryIdentity(target) != identity)
        return rollbackUnexpectedMove(target, trashPath, false);
    cleanTrashInfo(trashPath);
    return std::nullopt;
}

std::optional<MediaError> restoreVerifiedTrashFile(const QString &trashPath, const QString &target,
                                                   const QByteArray &hash,
                                                   const std::function<void()> &beforeMove) {
    const OpenMediaGeneration source(trashPath, true);
    if (!verifiedSource(source, hash))
        return MediaError{MediaFailure::VerifyFailed, {}};
    if (beforeMove)
        beforeMove();
    int error = 0;
    QString diagnostic;
    if (!renameNewFile(trashPath, target, &diagnostic, &error))
        return MediaError{error == EEXIST ? MediaFailure::RestoreConflict : MediaFailure::Io,
                          diagnostic};
    QByteArray actual;
    if (!verifiedMove(source, target, hash, actual))
        return rollbackUnexpectedMove(target, trashPath, false);
    cleanTrashInfo(trashPath);
    return std::nullopt;
}

} // namespace iput::core
