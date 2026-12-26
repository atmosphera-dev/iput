// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "files/media_generation.h"
#include "files/rename.h"
#include "io/one-pass-io.h"

#include <QByteArray>
#include <QString>
#include <functional>
#include <atomic>
#include <optional>

namespace iput::core {

// Raw 32-byte digest from sha256File; the result is an ASCII filename stem.
QString cacheKey(const QByteArray &sourceSha256, const QString &recipeId);
QByteArray sha256File(const QString &path);
using ReportReadBytes = std::function<void(quint64)>;
QByteArray sha256FileProgress(const QString &path, const ReportReadBytes &report);

using BuildDerivative = std::function<bool(const QString &, QString *)>;
using DerivativeFingerprint = std::function<QByteArray(const QString &)>;
bool copyCachedDerivative(const QString &directory, const QByteArray &sourceSha256,
                          const QString &recipe, const QString &destination,
                          const BuildDerivative &build, const std::atomic_bool *cancel,
                          QString *error, const DerivativeFingerprint &fingerprint = sha256File);

enum class CopyResult { Failed, Copied, Reflinked };
CopyResult reflinkOrCopy(const QString &src, const QString &dst, bool forceCopy = false,
                         int *publishError = nullptr, const ReportReadBytes &report = {});

// Whether an error text from Qt means a full disk or quota. Qt keeps no error number.
bool isDiskFullError(const QString &error);
enum class CopyFailure { None, Read, Changed, Write, NoSpace, Cancelled };
// Why a directory to work in couldn't be created, from the error text of QTemporaryDir. Without
// space only this file has no place; any other reason will meet every file.
CopyFailure workDirectoryFailure(const QString &error);
struct HashedCopy {
    CopyFailure failure = CopyFailure::None;
    QByteArray sha256; // Of the bytes read, which are the bytes written.
};
// Reads the source once, into a new file. `consumed` sees each chunk; false cancels. On failure an
// unfinished target may remain, so the target belongs in a work directory.
HashedCopy copyAndHash(const OpenMediaGeneration &source, const QString &target,
                       const ConsumeChunk &consumed = {});
// The same, into a new file that the caller has opened.
HashedCopy copyAndHashInto(const OpenMediaGeneration &source, QFileDevice &target,
                           const ConsumeChunk &consumed = {});
// Moves a finished work copy to a new path without replacing anything. On another filesystem it is
// copied beside the destination and checked against its hash before it appears. Returns the file
// it moved, as it was just before the move.
std::optional<FileGeneration> publishWorkCopy(const QString &copy, const QByteArray &sha256,
                                              const QString &destination, int *publishError);

} // namespace iput::core
