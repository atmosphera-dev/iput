// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QByteArray>
#include <functional>

namespace iput::core {

enum class DeviceDatabaseState { New, DatabaseMissing, DatabaseUnreadable, Ok };
// Mounted, recognized Classics only. Ambiguous or unsafe paths fail closed.
DeviceDatabaseState classifyDeviceDatabase(const QString &mount);

enum class InitializeIpodFailure { None, NotNew, Identity, Layout, Write, Verify };
struct InitializeIpodResult {
    InitializeIpodFailure failure = InitializeIpodFailure::None;
    DeviceDatabaseState state = DeviceDatabaseState::New;
    bool ok() const { return failure == InitializeIpodFailure::None; }
};
// beforeWrite is an optional mount/cancellation guard, also used to test races.
InitializeIpodResult initializeNewIpod(const QString &mount, const QString &expectedGuid,
                                       const QString &name,
                                       const std::function<bool()> &beforeWrite = {},
                                       const QByteArray &probedIdentity = {});

} // namespace iput::core
