// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/battery.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <algorithm>

namespace iput::core {
using namespace Qt::StringLiterals;

namespace {
QByteArray readAttribute(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.read(4096).trimmed() : QByteArray{};
}
} // namespace

namespace {
int parseCapacity(QByteArrayView capacityText) {
    const auto capacity = capacityText.trimmed();
    if (capacity.empty() ||
        !std::all_of(capacity.begin(), capacity.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return -1;
    bool ok = false;
    const int percent = capacity.toInt(&ok);
    return ok && percent <= 100 ? percent : -1;
}
} // namespace

// The status stands on its own: a supply may report charging without a capacity.
BatteryReading parsePowerSupplyValues(QByteArrayView capacityText, QByteArrayView statusText) {
    const int percent = parseCapacity(capacityText);
    const auto status = statusText.trimmed();
    if (status == "Charging")
        return {percent, BatteryState::Charging};
    if (status == "Full")
        return {percent, BatteryState::Charged};
    if (status == "Discharging")
        return {percent, BatteryState::Discharging};
    return {percent, BatteryState::Unknown};
}

BatteryReading readSysfsBattery(const QString &powerSupplyDir) {
    if (powerSupplyDir.isEmpty())
        return {};
    const QDir dir(powerSupplyDir);
    if (readAttribute(dir.filePath(u"present"_s)) == "0")
        return {};
    return parsePowerSupplyValues(readAttribute(dir.filePath(u"capacity"_s)),
                                  readAttribute(dir.filePath(u"status"_s)));
}

QString findDevicePowerSupply(const QString &usbDeviceSysPath, const QString &powerSupplyRoot) {
    if (usbDeviceSysPath.isEmpty() || powerSupplyRoot.isEmpty())
        return {};
    const auto device = QFileInfo(usbDeviceSysPath).canonicalFilePath();
    if (device.isEmpty())
        return {};
    QString supply;
    const auto entries = QDir(powerSupplyRoot).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto &entry : entries) {
        // The class link resolves below its physical parent (often a HID interface).
        const auto path = entry.canonicalFilePath();
        if (!path.startsWith(device + u'/') || readAttribute(path + u"/type"_s) != "Battery")
            continue;
        if (!supply.isEmpty() && supply != path)
            return {}; // Do not guess if a device exposes multiple batteries.
        supply = path;
    }
    return supply;
}

} // namespace iput::core
