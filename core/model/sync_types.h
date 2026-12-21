// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/probe_result.h"
#include "model/track_tags.h"

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QString>
#include <QtGlobal>

namespace iput::core {

struct StagingItem {
    QByteArray fingerprint;
    quint64 sizeBytes = 0;
    qint64 durationMs = 0;
    bool filePresent = true;
    QString conversionReason; // Nonempty when the file is not ready to sync.
    bool uncertain = false;   // Observed but not readable; not evidence of removal.
    QString admissionReason;
    Container container = Container::Unknown;
    ProbeResult probe;
    QString generation;
    TrackTags tags;
    QString embeddedThumbnail;
    bool hasUsableCover = false;

    bool operator==(const StagingItem &) const = default;
};

struct LastSyncEntry {
    quint64 dbid = 0;
    QByteArray fingerprint;
};

struct DeviceTrack {
    QString mediaPath;
    QByteArray fingerprint; // Optional; comparable to the staging fingerprint when supplied.
    bool filePresent = true;
};

using LastSyncRecord = QMap<QString, LastSyncEntry>;
using StagingSnapshot = QMap<QString, StagingItem>;

struct UncertainStagingRegion {
    QString path;
    QString reason;
};
using UncertainStagingRegions = QList<UncertainStagingRegion>;

struct DeviceSnapshot {
    QMap<quint64, DeviceTrack> tracks;
    quint64 freeBytes = 0;
    QByteArray filesystemType;
    quint64 rewriteBytes = 0;
};

enum class SyncProblemKind {
    MissingStagingFile,
    MissingDeviceTrack,
    MissingDeviceFile,
    NeedsConversion,
    NotEnoughDeviceSpace,
    UncertainStagingPath,
    FileTooLarge,
};

struct SyncProblem {
    SyncProblemKind kind;
    QString path;
    quint64 dbid = 0;
    QString detail;
    qsizetype protectedTracks = 0;
};

struct SyncPlan {
    QList<QString> adds;
    QMap<QString, quint64> updates;
    QList<quint64> removes;
    QList<quint64> imports; // Device-only tracks to copy to staging as not in library.
    QList<SyncProblem> problems;
    QMap<QString, quint64> unchanged; // Carry these associations into the next record.
    UncertainStagingRegions uncertainRegions;
};

} // namespace iput::core
