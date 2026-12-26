// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "files/media_generation.h"

#include <QByteArray>
#include <functional>

namespace iput::core {

// A local file that had the same bytes as an iPod file when both were last hashed. Whoever uses it
// must check the bytes again: the user may have edited, damaged or removed it since.
struct StoredCopy {
    QByteArray sha256;
    QString path;
};
using FindStoredCopy = std::function<std::optional<StoredCopy>(const MountedFileGeneration &)>;

} // namespace iput::core
