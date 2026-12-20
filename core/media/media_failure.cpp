// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/media_failure.h"

#include <array>

namespace iput::core {
using namespace Qt::StringLiterals;

namespace {
struct Entry {
    MediaFailure kind;
    QStringView key, reason;
};

constexpr std::array entries{
    Entry{MediaFailure::MissingTool, u"missing-tool", u"A required media tool is not installed"},
    Entry{MediaFailure::TimedOut, u"timed-out", u"The media tool stopped responding"},
    Entry{MediaFailure::Cancelled, u"cancelled", u"Media processing was cancelled"},
    Entry{MediaFailure::Unreadable, u"unreadable", u"Could not read this file"},
    Entry{MediaFailure::UnsupportedContainer, u"unsupported-container",
          u"Unsupported media format"},
    Entry{MediaFailure::UnsupportedCodec, u"unsupported-codec", u"Unsupported media codec"},
    Entry{MediaFailure::NoAudioStream, u"no-audio-stream", u"No primary audio stream"},
    Entry{MediaFailure::NoVideoStream, u"no-video-stream", u"No primary video stream"},
    Entry{MediaFailure::EncodeFailed, u"encode-failed", u"Could not convert this video"},
    Entry{MediaFailure::ArtworkFailed, u"artwork-failed", u"Could not read or create cover art"},
    Entry{MediaFailure::TagWriteFailed, u"tag-write-failed",
          u"Cannot write staging tags and artwork"},
    Entry{MediaFailure::VerifyFailed, u"verify-failed", u"Could not verify the media file"},
    Entry{MediaFailure::OutputInvalid, u"output-invalid", u"The resulting media file is invalid"},
    Entry{MediaFailure::Io, u"io", u"Could not access the media file"},
};
} // namespace

QString userReason(MediaFailure failure, MediaOperation operation) {
    if (operation == MediaOperation::ImportMusic &&
        (failure == MediaFailure::Unreadable || failure == MediaFailure::UnsupportedContainer))
        return u"Cannot identify a readable MP3 or AAC/M4A container"_s;
    if (operation == MediaOperation::Prepare && failure == MediaFailure::Unreadable)
        return u"Could not read this track during preparation"_s;
    for (const auto &entry : entries)
        if (entry.kind == failure)
            return entry.reason.toString();
    return u"Could not process this media file"_s;
}

QString mediaFailureKey(MediaFailure failure) {
    for (const auto &entry : entries)
        if (entry.kind == failure)
            return entry.key.toString();
    return {};
}

std::optional<MediaFailure> mediaFailureFromKey(QStringView key) {
    for (const auto &entry : entries)
        if (entry.key == key)
            return entry.kind;
    return std::nullopt;
}

} // namespace iput::core
