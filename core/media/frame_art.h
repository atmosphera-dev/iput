// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/process_runner.h"

#include "model/probe_result.h"

#include <QByteArray>
#include <QStringList>

namespace iput::core {

struct SignalStats {
    double average = 0;
    double low = 0;
    double high = 0;
};

struct FrameSample {
    SignalStats stats;
    QByteArray jpeg;
};

QStringList buildFrameExtractArgs(const QString &input, int videoIndex, double seekSeconds,
                                  const QString &output, bool knownSar = true, int batch = 24);
QStringList buildSignalStatsArgs(const QString &imagePath);
std::optional<SignalStats> parseSignalStats(const QByteArray &text);
bool passesFrameThresholds(const SignalStats &stats);
// Keeps the better usable frame: one that passes the thresholds, then the wider brightness span,
// then the brighter average. An exact tie keeps the earlier frame.
void retainFrame(std::optional<FrameSample> &best, FrameSample candidate);
std::optional<FrameSample> readFrameArt(const ProbeResult &source, const QString &workDir,
                                        const MediaProcess &media,
                                        std::optional<MediaError> &error);
std::optional<FrameSample> extractFrameArt(const ProbeResult &source, const QString &workDir,
                                           const MediaProcess &media = {}, QString *error = nullptr,
                                           std::optional<MediaError> *failure = nullptr);

} // namespace iput::core
