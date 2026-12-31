// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArrayView>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QTimeZone>
#include <optional>

namespace iput::core {

enum class IpodClockState { Unknown, Matches, Different, Set };

struct IpodClockDate {
    QDateTime wallTime;
    std::optional<qint64> fileSeconds; // stat's raw seconds, absent for Play Counts entry dates.

    IpodClockDate() = default;
    IpodClockDate(const QDateTime &wallTime, std::optional<qint64> fileSeconds = std::nullopt)
        : wallTime(wallTime), fileSeconds(fileSeconds) {}
};

struct IpodClockEvidence {
    QDateTime database;         // Computer-written st_mtime, not an iPod-clock observation.
    QList<IpodClockDate> plays; // Play Counts mtime plus dates from entries with new counts.
    QList<IpodClockDate> other; // Preferences, clock and alarms mtimes.
};

struct IpodClockReading {
    IpodClockState state = IpodClockState::Unknown;
    QDateTime newest; // The iPod's written wall time; never convert it to another zone.
    QDateTime setAt;  // Computer instant, displayed in the computer's current zone.
};

struct IpodClockMemory {
    enum class Origin { None, Set, Restore };
    Origin origin = Origin::None;
    // Evidence remembered by a click or restore, not the last reading.
    QList<qint64> dates; // Unique sorted wall-time seconds (as UTC), until the next click/restore.
    // Retained when a subsequent observation is unknown.
    IpodClockReading reading;
    QList<qint64> fileDates; // Unique sorted raw stat seconds, retained alongside wall-time dates.
};

struct IpodClockFileTimes {
    int correctionSeconds = 0; // Add to stat's seconds to recover FAT's naive wall time.
    QTimeZone zone = QTimeZone::systemTimeZone();
};

std::optional<int> fatClockCorrection(QByteArrayView mountOptions, int kernelMinutesWest);
std::optional<int> fatClockCorrectionForMount(QByteArrayView mountInfo, const QString &mountPoint,
                                              int kernelMinutesWest);
QDateTime fatClockTime(qint64 fileSeconds, const IpodClockFileTimes &times);
std::optional<QList<QDateTime>> parseClockPlayCounts(QByteArrayView bytes, const QTimeZone &zone);

// A missing override discovers the real mount options and kernel sys_tz.
// Supply the actual mount path, not an alias under /proc/self/fd.
// An explicit context lets tests use regular invented files without mounting FAT.
IpodClockEvidence
readIpodClockEvidence(const QString &mountPoint,
                      const std::optional<IpodClockFileTimes> &times = std::nullopt);
IpodClockReading judgeIpodClock(const IpodClockEvidence &evidence, const QDateTime &now,
                                const IpodClockMemory &memory = {});
IpodClockMemory observeIpodClock(const IpodClockEvidence &evidence, const QDateTime &now,
                                 const IpodClockMemory &memory = {});
IpodClockMemory rememberIpodClockSet(const IpodClockEvidence &evidence, const QDateTime &clickedAt);
IpodClockMemory rememberIpodClockRestore(const IpodClockEvidence &evidence);

} // namespace iput::core
