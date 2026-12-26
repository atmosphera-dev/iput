// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/conversion_cache.h"
#include "device/device_failure.h"
#include "io/bounded-read.h"
#include "io/one-pass-io.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QTemporaryDir>

#include <cerrno>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace iput::core {
namespace {

using namespace Qt::StringLiterals;

bool unchanged(const struct stat &a, const struct stat &b) {
    return a.st_size == b.st_size && a.st_mtim.tv_sec == b.st_mtim.tv_sec &&
           a.st_mtim.tv_nsec == b.st_mtim.tv_nsec && a.st_ctim.tv_sec == b.st_ctim.tv_sec &&
           a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}

CopyResult copyData(QFile &in, QFile &out, bool forceCopy, const ReportReadBytes &report) {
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
    return copyFile(in, out,
                    [&](QByteArrayView chunk) {
                        if (report)
                            report(quint64(chunk.size()));
                        return true;
                    })
               ? CopyResult::Copied
               : CopyResult::Failed;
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
    return sha256FileProgress(path, {});
}

QByteArray sha256FileProgress(const QString &path, const ReportReadBytes &report) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!streamFile(path, [&](QByteArrayView chunk) {
            hash.addData(chunk);
            if (report)
                report(quint64(chunk.size()));
            return true;
        }))
        return {};
    return hash.result();
}

static QJsonObject derivativeRecord(const QString &output, const QByteArray &source,
                                    const QString &recipe,
                                    const DerivativeFingerprint &fingerprint) {
    const auto hash = fingerprint(output);
    if (hash.isEmpty())
        return {};
    return {{u"source"_s, QString::fromLatin1(source.toHex())},
            {u"recipe"_s, recipe},
            {u"sha256"_s, QString::fromLatin1(hash.toHex())},
            {u"size"_s, QString::number(QFileInfo(output).size())}};
}

static bool validDerivative(const QString &media, const QString &record, const QByteArray &source,
                            const QString &recipe, const DerivativeFingerprint &fingerprint) {
    if (QFileInfo(media).isSymLink() || QFileInfo(record).isSymLink() ||
        !QFileInfo(record).isFile())
        return false;
    const auto input = readBounded(record, InputBudget::derivativeRecord);
    if (!input)
        return false;
    const auto saved = QJsonDocument::fromJson(input.bytes).object();
    return !saved.isEmpty() && saved == derivativeRecord(media, source, recipe, fingerprint);
}

static bool quarantineDerivative(const QDir &cache, const QString &media, const QString &record) {
    const QFileInfo output(media), sidecar(record);
    if (!output.exists() && !output.isSymLink() && !sidecar.exists() && !sidecar.isSymLink())
        return true;
    if (!cache.mkpath(u"quarantine"_s))
        return false;
    QTemporaryDir entry(cache.filePath(u"quarantine/entry-XXXXXX"_s));
    if (!entry.isValid())
        return false;
    entry.setAutoRemove(false);
    return (!output.exists() && !output.isSymLink() ||
            renameNewFile(media, entry.filePath(output.fileName()))) &&
           (!sidecar.exists() && !sidecar.isSymLink() ||
            renameNewFile(record, entry.filePath(sidecar.fileName())));
}

bool copyCachedDerivative(const QString &directory, const QByteArray &sourceSha256,
                          const QString &recipe, const QString &destination,
                          const BuildDerivative &build, const std::atomic_bool *cancel,
                          QString *error, const DerivativeFingerprint &fingerprint) {
    const auto fail = [&](const QString &reason) {
        if (error)
            *error = reason;
        return false;
    };
    const QDir cache(directory);
    const auto key = cacheKey(sourceSha256, recipe);
    if (key.isEmpty() || !cache.mkpath(u"."_s))
        return fail(u"Cannot open conversion cache"_s);
    QLockFile lock(cache.filePath(key + u".lock"_s));
    lock.setStaleLockTime(0);
    const auto cancelled = [&] { return cancel && cancel->load(); };
    while (!lock.tryLock(100)) {
        if (cancelled())
            return fail(u"Conversion cancelled"_s);
        if (lock.error() != QLockFile::LockFailedError)
            return fail(u"Cannot lock conversion cache"_s);
    }
    if (cancelled())
        return fail(u"Conversion cancelled"_s);
    const auto media = cache.filePath(key + u".m4v"_s);
    const auto record = cache.filePath(key + u".json"_s);
    const bool hit = validDerivative(media, record, sourceSha256, recipe, fingerprint);
    if (cancelled())
        return fail(u"Conversion cancelled"_s);
    if (!hit) {
        if (!quarantineDerivative(cache, media, record))
            return fail(u"Cannot quarantine invalid conversion cache entry"_s);
        QTemporaryDir pending(cache.filePath(u".iput-cache-XXXXXX"_s));
        if (!pending.isValid())
            return fail(
                deviceFailure(DeviceFailure::FileUnavailable, pending.errorString(), directory));
        const auto output = pending.filePath(u"media.m4v"_s);
        if (!build(output, error))
            return false;
        if (cancelled())
            return fail(u"Conversion cancelled"_s);
        const auto sidecar = derivativeRecord(output, sourceSha256, recipe, fingerprint);
        if (sidecar.isEmpty())
            return fail(u"Cannot fingerprint the converted media"_s);
        const auto bytes = QJsonDocument(sidecar).toJson(QJsonDocument::Compact);
        if (bytes.size() > InputBudget::derivativeRecord)
            return fail(u"Conversion cache record is too large"_s);
        if (cancelled())
            return fail(u"Conversion cancelled"_s);
        if (!renameNewFile(output, media, error))
            return false;
        QSaveFile file(record);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
            !file.commit()) {
            const auto problem =
                deviceFailure(DeviceFailure::FileUnavailable, file.errorString(), record);
            if (!QFile::remove(media))
                deviceFailure(DeviceFailure::FileUnavailable,
                              u"Cannot remove unpublished cache media"_s, media);
            return fail(problem);
        }
    }
    if (cancelled())
        return fail(u"Conversion cancelled"_s);
    return reflinkOrCopy(media, destination) != CopyResult::Failed ||
           fail(u"Cannot copy conversion from cache"_s);
}

CopyResult reflinkOrCopy(const QString &src, const QString &dst, bool forceCopy, int *publishError,
                         const ReportReadBytes &report) {
    if (publishError)
        *publishError = 0;
    const QFileInfo target(dst);
    if (src.contains(u'\0') || dst.contains(u'\0') || !QFileInfo(src).isFile())
        return CopyResult::Failed;
    if (target.exists() || target.isSymLink()) {
        if (publishError)
            *publishError = EEXIST;
        return CopyResult::Failed;
    }
    QTemporaryDir stage(target.absoluteDir().filePath(QStringLiteral(".iput-copy-XXXXXX")));
    if (!stage.isValid())
        return CopyResult::Failed;
    QFile in(src);
    QFile out(stage.filePath(QStringLiteral("media")));
    struct stat before{}, after{}, written{};
    if (!in.open(QIODevice::ReadOnly | QIODevice::Unbuffered) || ::fstat(in.handle(), &before) ||
        !S_ISREG(before.st_mode) || !out.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return CopyResult::Failed;

    const auto result = copyData(in, out, forceCopy, report);
    if (result == CopyResult::Failed || !out.flush() || ::fstat(out.handle(), &written) ||
        written.st_size != before.st_size || ::fstat(in.handle(), &after) ||
        !unchanged(before, after))
        return CopyResult::Failed;
    out.close();
    return renameNewFile(out.fileName(), dst, nullptr, publishError) ? result : CopyResult::Failed;
}

bool isDiskFullError(const QString &error) {
    return error == qt_error_string(ENOSPC) || error == qt_error_string(EDQUOT);
}

CopyFailure workDirectoryFailure(const QString &error) {
    return isDiskFullError(error) ? CopyFailure::NoSpace : CopyFailure::Write;
}

static bool diskFull(const QFileDevice &file) {
    return file.error() != QFileDevice::NoError && isDiskFullError(file.errorString());
}

HashedCopy copyAndHash(const OpenMediaGeneration &source, const QString &target,
                       const ConsumeChunk &consumed) {
    if (!source.identity)
        return {CopyFailure::Read, {}};
    QFile out(target);
    if (target.contains(u'\0') || !out.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return {diskFull(out) ? CopyFailure::NoSpace : CopyFailure::Write, {}};
    return copyAndHashInto(source, out, consumed);
}

HashedCopy copyAndHashInto(const OpenMediaGeneration &source, QFileDevice &out,
                           const ConsumeChunk &consumed) {
    if (!source.identity)
        return {CopyFailure::Read, {}};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 copied = 0;
    bool stopped = false;
    const bool complete = copyFile(source.descriptorPath(), out, [&](QByteArrayView chunk) {
        hash.addData(chunk);
        copied += chunk.size();
        stopped = consumed && !consumed(chunk);
        return !stopped;
    });
    if (stopped)
        return {CopyFailure::Cancelled, {}};
    // A chunk is consumed only after it was written, so anything past `copied` failed locally.
    if (diskFull(out))
        return {CopyFailure::NoSpace, {}};
    if (out.error() != QFileDevice::NoError || out.pos() != copied)
        return {CopyFailure::Write, {}};
    if (!source.unchanged())
        return {source.gone() ? CopyFailure::Read : CopyFailure::Changed, {}};
    if (!complete || copied != source.identity->size)
        return {CopyFailure::Read, {}};
    const auto written = FileGeneration::read({}, out.handle());
    out.close();
    if (!written || written->size != copied || out.error() != QFileDevice::NoError)
        return {CopyFailure::Write, {}};
    return {CopyFailure::None, hash.result()};
}

std::optional<FileGeneration> publishWorkCopy(const QString &copy, const QByteArray &sha256,
                                              const QString &destination, int *publishError) {
    const auto finished = FileGeneration::read(copy);
    if (finished && renameNewFile(copy, destination, nullptr, publishError))
        return finished;
    if (!finished || *publishError != EXDEV)
        return std::nullopt;
    QTemporaryDir stage(QFileInfo(destination).absoluteDir().filePath(u".iput-copy-XXXXXX"_s));
    if (!stage.isValid()) {
        if (isDiskFullError(stage.errorString()))
            *publishError = ENOSPC;
        return std::nullopt;
    }
    const auto staged = stage.filePath(u"media"_s);
    const auto copied = copyAndHash(OpenMediaGeneration(copy, true), staged);
    if (copied.failure == CopyFailure::NoSpace)
        *publishError = ENOSPC;
    const auto checked = FileGeneration::read(staged);
    return checked && !sha256.isEmpty() && copied.sha256 == sha256 &&
                   renameNewFile(staged, destination, nullptr, publishError)
               ? checked
               : std::nullopt;
}

} // namespace iput::core
