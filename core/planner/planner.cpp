// SPDX-License-Identifier: GPL-3.0-or-later
#include "planner/planner.h"
#include "library/local_scan.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <algorithm>
#include <limits>

namespace iput::core {

using namespace Qt::StringLiterals;

bool exceedsDeviceFileLimit(quint64 size, const QByteArray &filesystemType) {
    return filesystemType == "vfat" && size > 4294967295ULL;
}

namespace {
struct RewriteBudget {
    quint64 bytes;
    bool overflow = false;

    void reserve(quint64 extra) {
        const auto maximum = std::numeric_limits<quint64>::max();
        if (extra > maximum - bytes) {
            bytes = maximum;
            overflow = true;
        } else {
            bytes += extra;
        }
    }

    QString problem(quint64 free) const {
        if (!overflow && bytes <= free)
            return {};
        const auto needed = overflow ? u"more than %1"_s.arg(bytes) : QString::number(bytes);
        return u"Need %1 bytes including database and artwork; %2 bytes available"_s.arg(needed)
            .arg(free);
    }
};
} // namespace

quint64 databaseRewriteBytes(const QString &mount) {
    const QDir device(mount);
    const QDir artwork(device.filePath(u"iPod_Control/Artwork"_s));
    RewriteBudget budget{0};
    const auto countFile = [&](const QFileInfo &info) {
        if (info.isFile() && !info.isSymLink())
            budget.reserve(quint64(info.size()));
    };
    countFile(QFileInfo(device.filePath(u"iPod_Control/iTunes/iTunesDB"_s)));
    countFile(QFileInfo(artwork.filePath(u"ArtworkDB"_s)));
    for (const auto &cache : artwork.entryInfoList({u"*.ithmb"_s}, QDir::Files | QDir::NoSymLinks))
        countFile(cache);
    return budget.bytes;
}

bool isUncertainStagingPath(const QString &path, const UncertainStagingRegions &regions) {
    return std::ranges::any_of(
        regions, [&](const auto &region) { return detail::pathAtOrBelow(path, region.path); });
}

QSet<quint64> confirmedStagingRemovals(const LastSyncRecord &lastSync,
                                       const StagingSnapshot &staging,
                                       const UncertainStagingRegions &regions) {
    QSet<quint64> removals;
    for (auto entry = lastSync.cbegin(); entry != lastSync.cend(); ++entry) {
        if (!staging.contains(entry.key()) && !isUncertainStagingPath(entry.key(), regions))
            removals.insert(entry->dbid);
    }
    return removals;
}

QList<SyncProblem> uncertainStagingProblems(const LastSyncRecord &lastSync,
                                            const UncertainStagingRegions &regions) {
    QList<SyncProblem> problems;
    const auto keys = lastSync.keys();
    for (const auto &region : regions) {
        const auto protectedTracks = std::ranges::count_if(
            keys, [&](const auto &path) { return detail::pathAtOrBelow(path, region.path); });
        problems.append({SyncProblemKind::UncertainStagingPath, region.path, 0, region.reason,
                         protectedTracks});
    }
    return problems;
}

QSet<qint64> unrecordedStagingSizes(const StagingSnapshot &staging,
                                    const LastSyncRecord &lastSync) {
    QSet<qint64> sizes;
    for (auto item = staging.cbegin(); item != staging.cend(); ++item) {
        if (!item->uncertain && !lastSync.contains(item.key()))
            sizes.insert(qint64(item->sizeBytes));
    }
    return sizes;
}

SyncPlan planSync(const LastSyncRecord &lastSync, const StagingSnapshot &staging,
                  const DeviceSnapshot &device, const UncertainStagingRegions &regions) {
    SyncPlan plan;
    plan.uncertainRegions = regions;
    plan.problems = uncertainStagingProblems(lastSync, regions);
    RewriteBudget budget{device.rewriteBytes};
    QSet<quint64> recordedIds;
    const auto removedIds = confirmedStagingRemovals(lastSync, staging, regions);
    for (auto entry = lastSync.cbegin(); entry != lastSync.cend(); ++entry)
        recordedIds.insert(entry->dbid);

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
        if (item->uncertain || (recorded && isUncertainStagingPath(path, regions)))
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

        const bool add = track == device.tracks.cend();
        const bool update =
            !add && (!track->filePresent ||
                     (item->fingerprint != record->fingerprint &&
                      (item->fingerprint.isEmpty() || item->fingerprint != track->fingerprint)));
        if ((add || update) && exceedsDeviceFileLimit(item->sizeBytes, device.filesystemType)) {
            plan.problems.append(
                {SyncProblemKind::FileTooLarge, path, dbid,
                 u"%1 bytes exceeds the FAT32 limit of 4294967295 bytes"_s.arg(item->sizeBytes)});
            continue;
        }
        if (add)
            plan.adds.append(path);
        else if (update)
            plan.updates.insert(path, dbid);
        else {
            plan.unchanged.insert(path, dbid);
            continue;
        }

        // Copies precede deletion, so there is no credit for old files.
        budget.reserve(item->sizeBytes);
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
    if (const auto problem = budget.problem(device.freeBytes); !problem.isEmpty())
        plan.problems.append({SyncProblemKind::NotEnoughDeviceSpace, {}, 0, problem});
    return plan;
}

} // namespace iput::core
