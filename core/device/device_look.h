// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QStringView>

namespace iput::core {

enum class AccentChoice { Body, Wheel };

struct DeviceLook {
    QString bodyColor;
    QString wheelColor;
    AccentChoice accent = AccentChoice::Body;
};

DeviceLook defaultLook(QStringView modelNum, QStringView serial);
QString centerButtonColor(const DeviceLook &look);
QString accentColor(const DeviceLook &look);

} // namespace iput::core
