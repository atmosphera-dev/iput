// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArrayView>
#include <QString>

namespace iput::core {

struct IpodPreferences {
    QString timeZone; // The selected city's English name, not an IANA zone.
    QString language;
};

// Unsupported layouts or unknown values leave the corresponding strings empty.
IpodPreferences parseIpodPreferences(QByteArrayView bytes);
IpodPreferences readIpodPreferences(const QString &mountPoint);

} // namespace iput::core
