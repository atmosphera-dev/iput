// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/probe_result.h"

#include <QByteArray>

namespace iput::core {

ProbeResult parseProbeJson(const QByteArray &json);
ProbeResult runProbe(const QString &path, QString *error = nullptr);

// Legacy playback/parser requirements, separate from the M1 stream compatibility gate.
bool hasClassicMp4Layout(const QString &path);
Ratio measureFrameRate(const QByteArray &frameTimestamps, Ratio timeBase);
Ratio measurePacketFrameRate(const QByteArray &packetOutput, Ratio timeBase);

} // namespace iput::core
