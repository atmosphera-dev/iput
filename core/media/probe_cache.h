// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"

#include "model/probe_result.h"

#include <QJsonObject>
#include <functional>

namespace iput::core {

ProbeResult cachedProbe(const QString &dbPath, const QString &filePath,
                        const std::function<ProbeResult(const QString &)> &probeFn);
ProbeResult probeWithDefaultCache(const QString &filePath,
                                  std::optional<MediaError> *error = nullptr,
                                  const MediaProcess &media = {});
ProbeResult probeWithDefaultCache(const QString &filePath, const QString &descriptorPath,
                                  std::optional<MediaError> *error, const MediaProcess &media);

namespace detail {
// Shared probe payload for caches which verify a file generation separately.
QJsonObject encodeProbeResult(const ProbeResult &probe);
std::optional<ProbeResult> decodeProbeResult(const QJsonObject &object, const QString &path,
                                             qint64 size);
bool reusableProbe(const ProbeResult &probe);
} // namespace detail

} // namespace iput::core
