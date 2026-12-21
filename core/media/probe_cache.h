// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/picture_area.h"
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

struct PictureDetection {
    bool complete = false; // False after a failure or cancel; such results are not kept.
    std::optional<PictureArea> area;
};
// Keyed by the source's content hash, so detection runs once per file content.
std::optional<PictureArea> cachedPictureArea(const QString &dbPath, const QByteArray &sourceSha256,
                                             const QString &toolVersion,
                                             const std::function<PictureDetection()> &detect);
std::optional<PictureArea> pictureAreaWithDefaultCache(const QByteArray &sourceSha256,
                                                       const ProbeResult &probe,
                                                       const MediaProcess &media);

namespace detail {
// Shared probe payload for caches which verify a file generation separately.
QJsonObject encodeProbeResult(const ProbeResult &probe);
std::optional<ProbeResult> decodeProbeResult(const QJsonObject &object, const QString &path,
                                             qint64 size);
bool reusableProbe(const ProbeResult &probe);
} // namespace detail

} // namespace iput::core
