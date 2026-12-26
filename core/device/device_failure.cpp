// SPDX-License-Identifier: GPL-3.0-or-later
#include "device_failure.h"

#include <QDebug>
#include <array>
#include <cerrno>

namespace iput::core {
namespace {
constexpr std::array keys{
    u"DeviceDatabaseMissing",     u"DeviceDatabaseUnreadable", u"DeviceUnsupportedLayout",
    u"DeviceWriteFailed",         u"DeviceMountNotReady",      u"DevicePermissionDenied",
    u"DeviceIdentityUnavailable", u"DeviceUnsafePath",         u"DeviceInvalidMedia",
    u"DeviceInvalidRequest",      u"DeviceVerificationFailed", u"DeviceBackupFailed",
    u"DeviceRestoreFailed",       u"DeviceRecordsUnreadable",  u"DeviceRecordsWriteFailed",
    u"DeviceFileUnavailable",     u"DeviceBackupMediaMissing", u"DevicePowerOffFailed",
    u"DeviceEjectFailed",         u"DeviceVolumeCorrupt",      u"DeviceVolumeWrongFormat"};
}

QString deviceFailureKey(DeviceFailure failure) {
    return QString::fromUtf16(keys.at(size_t(failure)));
}

std::optional<DeviceFailure> deviceFailureFromKey(QStringView key) {
    for (size_t i = 0; i < keys.size(); ++i) {
        if (key == QStringView(keys[i]))
            return DeviceFailure(i);
    }
    return std::nullopt;
}

DeviceFailure deviceErrnoFailure(int error, DeviceFailure fallback) {
    return error == EACCES || error == EPERM || error == EROFS ? DeviceFailure::PermissionDenied
           : error == ENODEV || error == ENXIO || error == ENOTCONN ? DeviceFailure::MountNotReady
                                                                    : fallback;
}

QString deviceFailure(DeviceFailure failure, const QString &diagnostic, const QString &path) {
    qWarning().noquote() << deviceFailureKey(failure) << path << diagnostic;
    return deviceFailureKey(failure);
}
} // namespace iput::core
