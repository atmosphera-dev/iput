// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media/framing.h"
#include "media/compatibility.h"
#include "media/picture_area.h"
#include "model/probe_result.h"

#include <QStringList>

namespace iput::core {

enum class VideoEncoder { Vaapi, Libx264 };

struct EncodeOptions {
    VideoEncoder backend = VideoEncoder::Libx264;
    QString outputPath;
    QString renderNode = QStringLiteral("/dev/dri/renderD128");
    std::optional<PictureArea> picture; // Cropped out of baked-in bars before framing.
};

// Args only (no executable), or an empty list if the input cannot be mapped safely.
QStringList buildEncodeArgs(const ProbeResult &probe, Framing framing,
                            const EncodeOptions &encoder);
int audioEncodeSampleRate(int sourceRate);
QStringList buildAudioEncodeArgs(const ProbeResult &probe, MusicAudioFormat format,
                                 const QString &output);

} // namespace iput::core
