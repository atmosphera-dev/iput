// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <optional>

namespace iput::core {

enum class DeviceFailure {
    DatabaseMissing,
    DatabaseUnreadable,
    UnsupportedLayout,
    WriteFailed,
    MountNotReady,
    PermissionDenied,
    IdentityUnavailable,
    UnsafePath,
    InvalidMedia,
    InvalidRequest,
    VerificationFailed,
    BackupFailed,
    RestoreFailed,
    RecordsUnreadable,
    RecordsWriteFailed,
    FileUnavailable,
    BackupMediaMissing,
    PowerOffFailed,
    EjectFailed,
    VolumeCorrupt,
    VolumeWrongFormat
};

QString deviceFailureKey(DeviceFailure failure);
std::optional<DeviceFailure> deviceFailureFromKey(QStringView key);
DeviceFailure deviceErrnoFailure(int error, DeviceFailure fallback);
// Legacy QString error channels carry reason keys, never library diagnostics.
// Diagnostics are emitted at the failing boundary, before returning to the daemon.
QString deviceFailure(DeviceFailure failure, const QString &diagnostic, const QString &path = {});

} // namespace iput::core
