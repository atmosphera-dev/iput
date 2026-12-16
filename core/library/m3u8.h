// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QtGlobal>
#include <optional>

namespace iput::core {

struct PlaylistHint {
    std::optional<qint64> seconds;
    QString title;
};

struct PlaylistEntry {
    QString spelling;  // As written; choose a relative spelling when saving a staging playlist.
    QString localPath; // Resolved against the input playlist's directory, without a stat or clean.
    std::optional<PlaylistHint> hint;
};

enum class PlaylistIssueKind { InvalidBase, InvalidText, UnsupportedPath, Hls };

struct PlaylistIssue {
    PlaylistIssueKind kind;
    qsizetype line; // One-based, or zero for an invalid playlist directory.
    QString spelling;
};

struct PlaylistReadResult {
    QList<PlaylistEntry> entries;
    QList<PlaylistIssue> issues;
};

PlaylistReadResult parseM3u8(const QByteArray &utf8, const QString &playlistDirectory);
bool isLocalPlaylist(const PlaylistReadResult &result);
std::optional<QByteArray> writeM3u8(const QList<PlaylistEntry> &entries);

} // namespace iput::core
