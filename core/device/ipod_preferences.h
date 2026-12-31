// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArrayView>
#include <QString>
#include <optional>

namespace iput::core {

struct IpodPreferences {
    QString timeZone; // The selected city's English name, not an IANA zone.
    QString language;
};

// Unsupported layouts or unknown values leave the corresponding strings empty.
IpodPreferences parseIpodPreferences(QByteArrayView bytes);
// No value means a read failure; a present empty value means certainly absent or unknown.
std::optional<IpodPreferences> readIpodPreferences(const QString &mountPoint);

} // namespace iput::core
