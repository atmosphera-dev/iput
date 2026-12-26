// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/media_failure.h"
#include <QByteArray>
#include <functional>

namespace iput::core {

// Callers validate that the original is part of their authorized collection.
std::optional<MediaError> moveFileToTrash(const QString &path, QString &trashPath);
std::optional<MediaError> trashVerifiedFile(const QString &path, const QByteArray &hash,
                                            QString &trashPath, QByteArray &movedHash,
                                            const std::function<void()> &beforeMove = {});
// A real directory's device and inode, which a rename keeps; empty for anything else.
QByteArray directoryIdentity(const QString &path);
// Moves a real directory (never a symlink) to the desktop Trash, confirming that the directory
// with `identity` is what arrived there.
std::optional<MediaError> trashVerifiedDirectory(const QString &path, const QByteArray &identity,
                                                 QString &trashPath);
// Renames the trashed directory back without replacing anything at `target`.
std::optional<MediaError> restoreVerifiedTrashDirectory(const QString &trashPath,
                                                        const QString &target,
                                                        const QByteArray &identity);
// Renames the trashed file with `hash` back without replacing anything at `target`. Like the
// directory version, it takes absolute paths and only warns when the Trash info entry stays.
std::optional<MediaError> restoreVerifiedTrashFile(const QString &trashPath, const QString &target,
                                                   const QByteArray &hash,
                                                   const std::function<void()> &beforeMove = {});

} // namespace iput::core
