// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device/device_database.h"
#include "logic.h"

#include <QJsonObject>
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

enum class CopyJournalUpdate { Intent, Published, RejectedPartial };
QJsonObject beginPublicationJournal(QJsonObject state, const QString &snapshot);
std::optional<QJsonObject> updatePublicationCopy(QJsonObject state, CopyJournalUpdate update,
                                                 const QString &path, const QString &partial = {},
                                                 const QByteArray &hash = {});
bool rollbackDeletesFinal(bool published, bool referenced, const QByteArray &actual,
                          const QByteArray &expected);

struct SyncOperations {
    std::function<Result()> backup, identity, guard;
    std::function<Result()> mountGuard;
    std::function<void()> publishing;
    std::function<Result(const QSet<QString> &, qsizetype)> removeFiles;
    std::function<Result(qsizetype)> verify;
    std::function<Result()> commitPublication;
    std::function<Result(const core::LastSyncRecord &)> record;
    std::function<Result(const QString &)> journalRetired;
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
