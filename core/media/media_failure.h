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
    MetadataNotPreservable,
    TrashUnavailable,
    RestoreConflict,
    VerifyFailed,
    OutputInvalid,
    Io
};

struct MediaError {
    MediaFailure kind;
    QString diagnostic;   // For logging only, not a user reason.
    QString recoveryPath; // A file retained when rollback could not safely finish.
};

enum class MediaOperation {
    Inspect,
    ImportMusic,
    Prepare,
    Scan,
    StagingScan,
    Convert,
    Artwork,
    Tags
};
enum class ScanIssueKind {
    Unreadable,
    UnsupportedAudio,
    Directory,
    PlaylistEntry,
    MediaOpen,
    MediaChanged
};

QString userReason(MediaFailure failure, MediaOperation operation);
QString userReason(ScanIssueKind failure, MediaOperation operation);
QString mediaFailureKey(MediaFailure failure);
std::optional<MediaFailure> mediaFailureFromKey(QStringView key);
QString importFailureKey(MediaFailure kind, bool music);
QString importFailureReason(QStringView key);
QString stagingFullKey(); // The computer's disk has no room for the track.

} // namespace iput::core
