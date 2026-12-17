// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QString>

namespace iput::core {

// Raw 32-byte digest from sha256File; the result is an ASCII filename stem.
QString cacheKey(const QByteArray &sourceSha256, const QString &recipeId);
QByteArray sha256File(const QString &path);

enum class CopyResult { Failed, Copied, Reflinked };
CopyResult reflinkOrCopy(const QString &src, const QString &dst, bool forceCopy = false);
bool renameNewFile(const QString &src, const QString &dst, QString *error = nullptr);
bool exchangeFiles(const QString &a, const QString &b, QString *error = nullptr);

} // namespace iput::core
