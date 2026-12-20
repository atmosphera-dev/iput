// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <optional>

namespace iput::core {

enum class MediaFailure {
    MissingTool,
    TimedOut,
    Cancelled,
    Unreadable,
    UnsupportedContainer,
    UnsupportedCodec,
    NoAudioStream,
    NoVideoStream,
    EncodeFailed,
    ArtworkFailed,
    TagWriteFailed,
    VerifyFailed,
    OutputInvalid,
    Io
};

struct MediaError {
    MediaFailure kind;
    QString diagnostic; // For logging only, not a user reason.
};

enum class MediaOperation { Inspect, ImportMusic, Prepare, Scan, Convert, Artwork, Tags };

QString userReason(MediaFailure failure, MediaOperation operation);
QString mediaFailureKey(MediaFailure failure);
std::optional<MediaFailure> mediaFailureFromKey(QStringView key);

} // namespace iput::core
