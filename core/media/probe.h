// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"

#include "model/probe_result.h"

#include <QByteArray>

namespace iput::core {

ProbeResult parseProbeJson(const QByteArray &json);
// Whether ffprobe named a codec or profile, instead of leaving it out or saying that it doesn't
// know.
bool isKnownName(const QString &name);
// True when FFmpeg only reported ID3 GEOB frames that it skipped because of a bad BOM.
bool onlySkippedGeobDiagnostic(const QString &detail);
ProbeResult probeMedia(const QString &path, std::optional<MediaError> &error,
                       const MediaProcess &media = {}, const QString &purpose = {});
ProbeResult runProbe(const QString &path, QString *error = nullptr, const MediaProcess &media = {},
                     const QString &purpose = {});

// Legacy playback/parser requirements, separate from the M1 stream compatibility gate.
bool hasClassicMp4Layout(const QString &path);

} // namespace iput::core
