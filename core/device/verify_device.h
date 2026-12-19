// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device/device_database.h"

#include <QList>
#include <QString>

namespace iput::core {

enum class DeviceIssueKind {
    OpenFailed,
    TrackCount,
    TrackId,
    Duration,
    Size,
    MissingMedia,
    MediaSize,
    PlaylistReference,
    Hash58,
    ArtworkDatabase,
    ArtworkCache,
    ArtworkLink,
};

struct DeviceIssue {
    DeviceIssueKind kind;
    quint64 dbid = 0;
    QString path;
    qint64 expected = 0;
    qint64 actual = 0;
    QString detail;
};

struct DeviceVerification {
    qsizetype expectedTrackCount = 0;
    qsizetype actualTrackCount = 0;
    QList<DeviceIssue> issues;

    bool ok() const { return issues.isEmpty(); }
};

DeviceVerification verifyDevice(const QString &mountPoint, qsizetype expectedTrackCount);
bool artworkExpected(const QList<DatabaseTrack> &tracks);

} // namespace iput::core
