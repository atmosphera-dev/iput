// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/media_failure.h"

namespace iput::core {

// Callers validate that the original is part of their authorized collection.
std::optional<MediaError> moveFileToTrash(const QString &path, QString &trashPath);
std::optional<MediaError> restoreTrashedFile(const QString &trashPath, const QString &target,
                                             QString *notice = nullptr);

} // namespace iput::core
