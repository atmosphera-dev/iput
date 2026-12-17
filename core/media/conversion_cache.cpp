// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/conversion_cache.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace iput::core {
namespace {

bool bufferedCopy(QFile &in, QFile &out, qint64 size) {
    while (size > 0) {
        const auto bytes = in.read(qMin<qint64>(size, 1024 * 1024));
        if (bytes.isEmpty())
            return false;
        for (qint64 offset = 0; offset < bytes.size();) {
            const auto n = out.write(bytes.constData() + offset, bytes.size() - offset);
            if (n <= 0)
                return false;
            offset += n;
        }
        size -= bytes.size();
    }
    return true;
}

bool unchanged(const struct stat &a, const struct stat &b) {
    return a.st_size == b.st_size && a.st_mtim.tv_sec == b.st_mtim.tv_sec &&
           a.st_mtim.tv_nsec == b.st_mtim.tv_nsec && a.st_ctim.tv_sec == b.st_ctim.tv_sec &&
           a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}

CopyResult copyData(QFile &in, QFile &out, qint64 size, bool forceCopy) {
    if (!forceCopy) {
        int rc;
        do {
            rc = ::ioctl(out.handle(), FICLONE, in.handle());
        } while (rc < 0 && errno == EINTR);
        if (rc == 0)
            return CopyResult::Reflinked;
        switch (errno) {
        case EXDEV:
        case EOPNOTSUPP:
        case ENOTTY:
        case ENOSYS:
        case EINVAL:
        case EBADF:
            break;
        default:
            return CopyResult::Failed;
        }
    }
    return bufferedCopy(in, out, size) ? CopyResult::Copied : CopyResult::Failed;
}

} // namespace

QString cacheKey(const QByteArray &sourceSha256, const QString &recipeId) {
    if (sourceSha256.size() != 32 || recipeId.isEmpty())
        return {};
    return QString::fromLatin1(
        QCryptographicHash::hash(sourceSha256 + recipeId.toUtf8(), QCryptographicHash::Sha256)
            .toHex());
}

QByteArray sha256File(const QString &path) {
    QFile file(path);
    struct stat before{}, after{};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (path.contains(u'\0') || !QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) ||
        ::fstat(file.handle(), &before) || !S_ISREG(before.st_mode) || !hash.addData(&file) ||
        ::fstat(file.handle(), &after) || !unchanged(before, after))
        return {};
    return hash.result();
}

static bool renameWithFlags(const QString &src, const QString &dst, unsigned flags,
                            QString *error) {
    if (!src.contains(u'\0') && !dst.contains(u'\0') &&
        ::syscall(SYS_renameat2, AT_FDCWD, QFile::encodeName(src).constData(), AT_FDCWD,
                  QFile::encodeName(dst).constData(), flags) == 0)
        return true;
    if (error)
        *error = src.contains(u'\0') || dst.contains(u'\0')
                     ? QStringLiteral("Invalid file path")
                     : QString::fromLocal8Bit(std::strerror(errno));
    return false;
}

bool renameNewFile(const QString &src, const QString &dst, QString *error) {
    return renameWithFlags(src, dst, RENAME_NOREPLACE, error);
}

bool exchangeFiles(const QString &a, const QString &b, QString *error) {
    return renameWithFlags(a, b, RENAME_EXCHANGE, error);
}

CopyResult reflinkOrCopy(const QString &src, const QString &dst, bool forceCopy) {
    const QFileInfo target(dst);
    if (src.contains(u'\0') || dst.contains(u'\0') || target.exists() || target.isSymLink() ||
        !QFileInfo(src).isFile())
        return CopyResult::Failed;
    QTemporaryDir stage(target.absoluteDir().filePath(QStringLiteral(".iput-copy-XXXXXX")));
    if (!stage.isValid())
        return CopyResult::Failed;
    QFile in(src);
    QFile out(stage.filePath(QStringLiteral("media")));
    struct stat before{}, after{}, written{};
    if (!in.open(QIODevice::ReadOnly) || ::fstat(in.handle(), &before) ||
        !S_ISREG(before.st_mode) || !out.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return CopyResult::Failed;

    const auto result = copyData(in, out, before.st_size, forceCopy);
    if (result == CopyResult::Failed || !out.flush() || ::fstat(out.handle(), &written) ||
        written.st_size != before.st_size || ::fstat(in.handle(), &after) ||
        !unchanged(before, after))
        return CopyResult::Failed;
    out.close();
    return renameNewFile(out.fileName(), dst) ? result : CopyResult::Failed;
}

} // namespace iput::core
