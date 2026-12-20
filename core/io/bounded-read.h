// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QString>

class QIODevice;

namespace iput::core {

namespace InputBudget {
inline constexpr qsizetype playlist = 4 * 1024 * 1024;
inline constexpr qsizetype appSettings = 1024 * 1024;
inline constexpr qsizetype devicePreferences = 256 * 1024;
inline constexpr qsizetype deviceState = 32 * 1024 * 1024;
inline constexpr qsizetype stagingIdentity = 64 * 1024;
inline constexpr qsizetype sysInfo = 64 * 1024;
inline constexpr qsizetype sysInfoExtended = 1024 * 1024;
inline constexpr qsizetype coverArt = 16 * 1024 * 1024;
inline constexpr qsizetype backupManifest = 32 * 1024 * 1024;
inline constexpr qsizetype backupState = 64 * 1024 * 1024;
inline constexpr qsizetype derivativeRecord = 64 * 1024;
inline constexpr qsizetype deviceRule = 64 * 1024;
} // namespace InputBudget

enum class BoundedReadError { None, Io, TooLarge };

struct BoundedRead {
    QByteArray bytes;
    BoundedReadError error = BoundedReadError::None;
    QString message;
    explicit operator bool() const { return error == BoundedReadError::None; }
};

BoundedRead readBounded(const QString &path, qsizetype maxBytes);
BoundedRead readBounded(QIODevice &source, qsizetype maxBytes);

} // namespace iput::core
