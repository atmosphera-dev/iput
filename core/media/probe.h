// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"

#include "model/probe_result.h"

#include <QByteArray>

namespace iput::core {

ProbeResult parseProbeJson(const QByteArray &json);
// True when FFmpeg only reported ID3 GEOB frames that it skipped because of a bad BOM.
bool onlySkippedGeobDiagnostic(const QString &detail);
ProbeResult probeMedia(const QString &path, std::optional<MediaError> &error,
                       const MediaProcess &media = {}, const QString &purpose = {});
ProbeResult runProbe(const QString &path, QString *error = nullptr, const MediaProcess &media = {},
                     const QString &purpose = {});

// Legacy playback/parser requirements, separate from the M1 stream compatibility gate.
bool hasClassicMp4Layout(const QString &path);
Ratio measureFrameRate(const QByteArray &frameTimestamps, Ratio timeBase);
Ratio measurePacketFrameRate(const QByteArray &packetOutput, Ratio timeBase);

} // namespace iput::core
