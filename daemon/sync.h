// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device/device_database.h"
#include "logic.h"

#include <functional>
#include <QSet>

namespace iput::daemon {

struct StagedPlaylist {
    QString name;
    QStringList members;
};
using StagedPlaylists = QMap<QString, StagedPlaylist>;
using PlaylistIds = QMap<QString, quint64>;
enum class PlaylistStageDecision { Write, WritePartial, Preserve };
PlaylistStageDecision playlistStageDecision(bool existing, bool failedMembers);
QStringList uncertainPlaylistMembers(const StagedPlaylist &playlist,
                                     const core::StagingSnapshot &staging,
                                     const core::UncertainStagingRegions &regions = {});
enum class CopyEvent { Copying, Added };

struct SyncOperations {
    std::function<Result()> backup, identity, guard;
    std::function<Result()> mountGuard;
    std::function<void()> publishing;
    std::function<Result(const QSet<QString> &, qsizetype)> removeFiles;
    std::function<Result(qsizetype)> verify;
    std::function<Result(const core::LastSyncRecord &)> record;
    std::function<Result(const QString &, const QString &)> journal;
    std::function<void(uint)> progress;
    std::function<void(const QString &, CopyEvent)> copyProgress;
    StagedPlaylists playlists;
    PlaylistIds previousPlaylists;
    QSet<QString> uncertainPlaylists;
    // Before publication retain old and new IDs; after verification retain only current ones.
    std::function<Result(const PlaylistIds &)> journalPlaylists;
    std::function<Result(const PlaylistIds &)> recordPlaylists;
};

using Inputs = QMap<QString, core::TrackInput>;
core::LastSyncRecord nextRecord(const core::SyncPlan &plan, const core::StagingSnapshot &staging,
                                const core::LastSyncRecord &previous);
QList<quint64> playlistTrackIds(const QStringList &members, const core::LastSyncRecord &record,
                                const core::StagingSnapshot &staging);
Result executeSync(core::DeviceDatabase &db, const QString &mount, const QString &guid,
                   const core::SyncPlan &plan, const core::StagingSnapshot &staging,
                   const core::LastSyncRecord &previous, const Inputs &inputs,
                   const SyncOperations &ops);

} // namespace iput::daemon
