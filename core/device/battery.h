// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArrayView>
#include <QString>

namespace iput::core {

enum class BatteryState { Unknown, Charging, Charged, Discharging };

struct BatteryReading {
    int percent = -1;
    BatteryState state = BatteryState::Unknown;
    bool operator==(const BatteryReading &) const = default;
};

BatteryReading parsePowerSupplyValues(QByteArrayView capacityText, QByteArrayView statusText);
BatteryReading readSysfsBattery(const QString &powerSupplyDir);
QString
findDevicePowerSupply(const QString &usbDeviceSysPath,
                      const QString &powerSupplyRoot = QStringLiteral("/sys/class/power_supply"));

} // namespace iput::core
