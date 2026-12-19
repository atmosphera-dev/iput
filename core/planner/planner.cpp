// SPDX-License-Identifier: GPL-3.0-or-later
#include "planner/planner.h"

#include <QHash>
#include <QSet>

namespace iput::core {

SyncPlan planSync(const LastSyncRecord &lastSync, const StagingSnapshot &staging,
                  const DeviceSnapshot &device) {
    SyncPlan plan;
    quint64 freeBytes = device.freeBytes;
    bool enoughSpace = true;
    QSet<quint64> recordedIds;
    QSet<quint64> removedIds;
    for (auto entry = lastSync.cbegin(); entry != lastSync.cend(); ++entry) {
        recordedIds.insert(entry->dbid);
        if (!staging.contains(entry.key()))
            removedIds.insert(entry->dbid);
    }

    // Match unrecorded copies one-to-one, picking the lowest unused dbid first.
    QHash<QByteArray, QList<quint64>> availableCopies;
    for (auto track = device.tracks.cend(); track != device.tracks.cbegin();) {
        --track;
        if (!recordedIds.contains(track.key()) && track->filePresent &&
            !track->fingerprint.isEmpty())
            availableCopies[track->fingerprint].append(track.key());
    }
    QSet<quint64> matchedIds;

    for (auto item = staging.cbegin(); item != staging.cend(); ++item) {
        const QString &path = item.key();
        const auto record = lastSync.constFind(path);
        const bool recorded = record != lastSync.cend();
        const quint64 dbid = recorded ? record->dbid : 0;
        if (item->uncertain)
            continue;
        const auto track = recorded ? device.tracks.constFind(dbid) : device.tracks.cend();
        if (recorded && track == device.tracks.cend())
            plan.problems.append({SyncProblemKind::MissingDeviceTrack, path, dbid, {}});
        else if (recorded && !track->filePresent)
            plan.problems.append({SyncProblemKind::MissingDeviceFile, track->mediaPath, dbid, {}});

        if (!item->filePresent) {
            plan.problems.append({SyncProblemKind::MissingStagingFile, path, dbid, {}});
            continue;
        }
        if (!item->conversionReason.isEmpty() || item->sizeBytes == 0 || item->durationMs <= 0) {
            const QString reason = item->conversionReason.isEmpty()
                                       ? QStringLiteral("Missing positive duration or file size")
                                       : item->conversionReason;
            plan.problems.append({SyncProblemKind::NeedsConversion, path, dbid, reason});
            continue;
        }

        if (!recorded && !item->fingerprint.isEmpty()) {
            auto copies = availableCopies.find(item->fingerprint);
            if (copies != availableCopies.end() && !copies->isEmpty()) {
                const quint64 matched = copies->takeLast();
                matchedIds.insert(matched);
                plan.unchanged.insert(path, matched);
                continue;
            }
        }

        if (track == device.tracks.cend())
            plan.adds.append(path);
        else if (!track->filePresent ||
                 (item->fingerprint != record->fingerprint &&
                  (item->fingerprint.isEmpty() || item->fingerprint != track->fingerprint)))
            plan.updates.insert(path, dbid);
        else {
            plan.unchanged.insert(path, dbid);
            continue;
        }

        // Copies precede deletion, so no credit for old files. Subtract to avoid overflow.
        if (item->sizeBytes > freeBytes)
            enoughSpace = false;
        else
            freeBytes -= item->sizeBytes;
    }

    for (auto track = device.tracks.cbegin(); track != device.tracks.cend(); ++track) {
        const quint64 dbid = track.key();
        if (removedIds.contains(dbid))
            plan.removes.append(dbid);
        else if (!recordedIds.contains(dbid) && !matchedIds.contains(dbid)) {
            if (track->filePresent)
                plan.imports.append(dbid);
            else
                plan.problems.append(
                    {SyncProblemKind::MissingDeviceFile, track->mediaPath, dbid, {}});
        }
    }
    if (!enoughSpace)
        plan.problems.append({SyncProblemKind::NotEnoughDeviceSpace, {}, 0, {}});
    return plan;
}

} // namespace iput::core
