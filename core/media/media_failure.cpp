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
    Entry{MediaFailure::MetadataNotPreservable, u"metadata-not-preservable",
          u"iPut can't edit this file without losing other metadata"},
    Entry{MediaFailure::TrashUnavailable, u"trash-unavailable",
          u"Desktop Trash is unavailable on this volume"},
    Entry{MediaFailure::RestoreConflict, u"restore-conflict",
          u"A file already exists at the original path"},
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
    if (operation == MediaOperation::StagingScan && failure == MediaFailure::Cancelled)
        return u"Staging scan cancelled"_s;
    if (operation == MediaOperation::Artwork && failure == MediaFailure::ArtworkFailed)
        return u"Cannot normalize cover art"_s;
    for (const auto &entry : entries)
        if (entry.kind == failure)
            return entry.reason.toString();
    return u"Could not process this media file"_s;
}

QString userReason(ScanIssueKind failure, MediaOperation operation) {
    switch (failure) {
    case ScanIssueKind::UnsupportedAudio:
        return u"Unsupported audio format"_s;
    case ScanIssueKind::Directory:
        return u"Could not read this folder"_s;
    case ScanIssueKind::PlaylistEntry:
        return u"Unsupported playlist entry"_s;
    case ScanIssueKind::MediaOpen:
        return u"Cannot open media file"_s;
    case ScanIssueKind::MediaChanged:
        return u"File changed during scan"_s;
    case ScanIssueKind::Unreadable:
        return userReason(MediaFailure::Unreadable, operation);
    }
    return userReason(MediaFailure::Unreadable, operation);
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

QString importFailureKey(MediaFailure kind, bool music) {
    if (music && kind == MediaFailure::Unreadable)
        return u"music-unreadable"_s;
    if (music && kind == MediaFailure::UnsupportedContainer)
        return u"music-unknown-container"_s;
    return mediaFailureKey(kind);
}

QString stagingFullKey() {
    return u"staging-full"_s;
}

QString importFailureReason(QStringView key) {
    if (key == stagingFullKey())
        return u"The disk with this iPod's folder is full"_s;
    if (key == u"music-unreadable")
        return userReason(MediaFailure::Unreadable, MediaOperation::ImportMusic);
    if (key == u"music-unknown-container")
        return userReason(MediaFailure::UnsupportedContainer, MediaOperation::ImportMusic);
    if (key == u"fingerprint-unreadable")
        return u"Cannot read device media for fingerprinting"_s;
    if (key == u"fingerprint-changed")
        return u"Device media fingerprint changed"_s;
    const auto kind = mediaFailureFromKey(key);
    return userReason(kind.value_or(MediaFailure::Unreadable),
                      kind ? MediaOperation::Inspect : MediaOperation::Prepare);
}

} // namespace iput::core
