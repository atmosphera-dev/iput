// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"

#include "model/probe_result.h"

#include <functional>

namespace iput::core {

ProbeResult cachedProbe(const QString &dbPath, const QString &filePath,
                        const std::function<ProbeResult(const QString &)> &probeFn);
ProbeResult probeWithDefaultCache(const QString &filePath,
                                  std::optional<MediaError> *error = nullptr,
                                  const MediaProcess &media = {});
ProbeResult probeWithDefaultCache(const QString &filePath, const QString &descriptorPath,
                                  std::optional<MediaError> *error, const MediaProcess &media);

} // namespace iput::core
