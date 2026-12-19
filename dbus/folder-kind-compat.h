// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QStringView>

namespace iput::dbus {

inline QStringView folderKindForLegacyVideoKind(QStringView key) {
    // Legacy values classified video without filtering audio.
    if (key == u"music-videos")
        return u"all";
    if (key == u"movies")
        return u"movies";
    return {};
}

} // namespace iput::dbus
