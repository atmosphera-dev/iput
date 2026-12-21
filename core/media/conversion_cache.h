// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "files/rename.h"

#include <QByteArray>
#include <QString>
#include <functional>
#include <atomic>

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

} // namespace iput::core
