// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDir>
#include <QFile>
#include <QtEndian>

namespace iput::test {
// Classic Play Counts fixture, in database track order. Values here are deltas, not totals.
struct RecentPlays {
    quint32 plays = 0, skips = 0;
    quint32 lastPlayed = 0, lastSkipped = 0, rating = 0;
};

inline bool writePlayCounts(const QString &mount, const QList<RecentPlays> &tracks) {
    QByteArray bytes(0x60 + tracks.size() * 0x1c, '\0');
    bytes.replace(0, 4, "mhdp");
    qToLittleEndian<quint32>(0x60, bytes.data() + 4);
    qToLittleEndian<quint32>(0x1c, bytes.data() + 8);
    qToLittleEndian<quint32>(tracks.size(), bytes.data() + 12);
    for (qsizetype i = 0; i < tracks.size(); ++i) {
        auto *entry = bytes.data() + 0x60 + i * 0x1c;
        const auto &track = tracks[i];
        qToLittleEndian(track.plays, entry);
        qToLittleEndian(track.lastPlayed ? track.lastPlayed + 2082844800U : 0, entry + 4);
        qToLittleEndian(track.rating, entry + 12);
        qToLittleEndian(track.skips, entry + 20);
        qToLittleEndian(track.lastSkipped ? track.lastSkipped + 2082844800U : 0, entry + 24);
    }
    QFile out(QDir(mount).filePath(QStringLiteral("iPod_Control/iTunes/Play Counts")));
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size();
}
} // namespace iput::test
