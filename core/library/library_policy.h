// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QMap>
#include <QPair>
#include <QSet>
#include <QStringList>
#include <optional>

namespace iput::core {

enum class LibraryKind { Music = 1, Movie = 2, MusicVideo = 32 };
// Values 2 and 32 preserve the meaning of the existing SQLite video_kind column.
enum class FolderKind { Music = 1, Movies = 2, All = 32, MusicVideos = 33 };
using LibraryFolderKinds = QMap<QString, FolderKind>;
using LibraryExclusions = QSet<QPair<QString, QByteArray>>;
QString libraryCanonicalPath(const QString &path);
// Recursive identity shared by directory browsing and folder actions. Empty means not below.
QString libraryDirectoryRelativePath(const QString &directory, const QString &path);
QString libraryDirectorySpelling(const QString &root, const QString &directory);
QPair<QString, QString> libraryDirectorySelection(const QStringList &roots,
                                                  const QString &directory);

inline constexpr int kLibraryScanPolicy = 3;

struct LibraryPolicy {
    explicit LibraryPolicy(const QStringList &exclusions = {});
    QString scanPolicyKey(FolderKind kind) const;
    bool admits(const QString &path, const QString &folder, FolderKind kind,
                std::optional<LibraryKind> media = {}, const QByteArray &hash = {},
                const LibraryExclusions &hidden = {}) const;
    bool excludes(const QString &path, const QString &folder) const;

private:
    QStringList m_exclusions;
};

bool folderCovered(const QString &storedKey, const LibraryPolicy &policy, FolderKind kind);

} // namespace iput::core
