// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/media_failure.h"
#include <QByteArray>
#include <functional>

namespace iput::core {

// Callers validate that the original is part of their authorized collection.
std::optional<MediaError> moveFileToTrash(const QString &path, QString &trashPath);
std::optional<MediaError> restoreTrashedFile(const QString &trashPath, const QString &target,
                                             QString *notice = nullptr);
std::optional<MediaError> trashVerifiedFile(const QString &path, const QByteArray &hash,
                                            QString &trashPath, QByteArray &movedHash,
                                            const std::function<void()> &beforeMove = {});
std::optional<MediaError> restoreVerifiedTrashFile(const QString &trashPath, const QString &target,
                                                   const QByteArray &hash,
                                                   const std::function<void()> &beforeMove = {});

} // namespace iput::core
