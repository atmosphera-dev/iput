// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device/ipod_clock.h"
#include "logic.h"
#include <QJsonObject>

namespace iput::daemon {

core::IpodClockMemory clockMemory(const QJsonObject &object);
QJsonObject clockMemoryJson(const core::IpodClockMemory &memory);
QVariantMap clockProperties(const core::IpodClockReading &reading, const QDateTime &now);
// program is pkexec in production; constructor injection supplies a fake in tests.
Result runClockHelper(const QString &program, const QString &node, const QString &guid);

} // namespace iput::daemon
