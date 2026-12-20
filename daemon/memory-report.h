// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QVariantMap>

namespace iput::daemon {

QVariantMap parseMemoryStat(const QByteArray &contents);
QVariantMap parseProcessStatus(const QByteArray &contents);
QVariantMap readMemoryReport();

} // namespace iput::daemon
