// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/track_tags.h"

#include <QString>
#include <optional>

namespace iput::core {

// Takes a path relative to the staging root, not an absolute path.
std::optional<MediaKind> mediaKindForStagingPath(const QString &path);

} // namespace iput::core
