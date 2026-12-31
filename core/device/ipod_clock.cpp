// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/ipod_clock.h"
#include "io/bounded-read.h"

#include <QDir>
#include <QFile>
#include <QtEndian>
#include <algorithm>
#include <fcntl.h>
#include <limits>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>

namespace iput::core {
namespace {
using namespace Qt::StringLiterals;
constexpr qint64 ipodEpochOffset = 2082844800;
constexpr qint64 clockTolerance = 24 * 60 * 60;

QDateTime wallClockTime(qint64 seconds, const QTimeZone &zone) {
    if (!zone.isValid() || seconds < std::numeric_limits<qint64>::min() / 1000 ||
        seconds > std::numeric_limits<qint64>::max() / 1000)
        return {};
    const auto naive = QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::UTC);
    return QDateTime(naive.date(), naive.time(), zone);
}

std::optional<QString> mountInfoPath(QByteArrayView value) {
    QByteArray path;
    for (qsizetype i = 0; i < value.size(); ++i) {
        if (value[i] != '\\') {
            path.append(value[i]);
            continue;
        }
        if (i + 3 >= value.size())
            return std::nullopt;
        const auto code = value.sliced(i + 1, 3);
        if (code == "040")
            path.append(' ');
        else if (code == "011")
            path.append('\t');
        else if (code == "012")
            path.append('\n');
        else if (code == "134")
            path.append('\\');
        else
            return std::nullopt;
        i += 3;
    }
    if (path.contains('\0'))
        return std::nullopt;
    const auto decoded = QFile::decodeName(path);
    return QDir::isAbsolutePath(decoded) ? std::optional{decoded} : std::nullopt;
}

QDateTime newestClockEvidence(const IpodClockEvidence &evidence) {
    QDateTime newest;
    for (const auto *dates : {&evidence.plays, &evidence.other}) {
        for (const auto &observation : *dates) {
            const auto &date = observation.wallTime;
            if (date.isValid() && (!newest.isValid() || date > newest))
                newest = date;
        }
    }
    return newest;
}

qint64 wallClockSeconds(const QDateTime &date) {
    return QDateTime(date.date(), date.time(), QTimeZone::UTC).toSecsSinceEpoch();
}

QList<qint64> clockEvidenceDates(const IpodClockEvidence &evidence) {
    QList<qint64> dates;
    for (const auto *source : {&evidence.plays, &evidence.other}) {
        for (const auto &observation : *source) {
            const auto &date = observation.wallTime;
            if (date.isValid())
                dates.append(wallClockSeconds(date));
        }
    }
    std::sort(dates.begin(), dates.end());
    dates.erase(std::unique(dates.begin(), dates.end()), dates.end());
    return dates;
}

QList<qint64> clockEvidenceFileDates(const IpodClockEvidence &evidence) {
    QList<qint64> dates;
    for (const auto *source : {&evidence.plays, &evidence.other}) {
        for (const auto &observation : *source) {
            if (observation.wallTime.isValid() && observation.fileSeconds)
                dates.append(*observation.fileSeconds);
        }
    }
    std::sort(dates.begin(), dates.end());
    dates.erase(std::unique(dates.begin(), dates.end()), dates.end());
    return dates;
}

bool rememberedClockDate(const IpodClockDate &date, const IpodClockMemory &memory) {
    if (!date.wallTime.isValid())
        return false;
    return std::binary_search(memory.dates.cbegin(), memory.dates.cend(),
                              wallClockSeconds(date.wallTime)) ||
           (date.fileSeconds && std::binary_search(memory.fileDates.cbegin(),
                                                   memory.fileDates.cend(), *date.fileSeconds));
}

IpodClockEvidence newClockEvidence(const IpodClockEvidence &evidence,
                                   const IpodClockMemory &memory) {
    auto fresh = evidence;
    for (auto *dates : {&fresh.plays, &fresh.other}) {
        dates->removeIf(
            [&memory](const IpodClockDate &date) { return rememberedClockDate(date, memory); });
    }
    return fresh;
}

IpodClockState clockEvidenceState(const IpodClockEvidence &evidence, const QDateTime &now,
                                  const QDateTime &newest) {
    if (!now.isValid() || !evidence.database.isValid() ||
        evidence.database > now.addSecs(clockTolerance) || !newest.isValid())
        return IpodClockState::Unknown;
    if (newest > now.addSecs(clockTolerance))
        return IpodClockState::Different;
    if (newest >= evidence.database.addSecs(-clockTolerance))
        return IpodClockState::Matches;
    for (const auto &date : evidence.plays) {
        if (date.wallTime.isValid())
            return IpodClockState::Different;
    }
    return IpodClockState::Unknown;
}

class ClockFd {
public:
    explicit ClockFd(int fd) : value(fd) {}
    ~ClockFd() {
        if (value >= 0)
            ::close(value);
    }
    ClockFd(const ClockFd &) = delete;
    ClockFd &operator=(const ClockFd &) = delete;
    const int value;
};

struct ClockFile {
    IpodClockDate modified;
    QByteArray bytes;
};

enum class ClockTimeSource { Computer, Ipod };

ClockFile clockFileAt(int directory, const char *name, const IpodClockFileTimes &times,
                      ClockTimeSource source, bool contents = false) {
    if (directory < 0)
        return {};
    const ClockFd fd(::openat(directory, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    struct stat info{};
    if (fd.value < 0 || ::fstat(fd.value, &info) != 0 || !S_ISREG(info.st_mode))
        return {};
    const auto modified = source == ClockTimeSource::Computer
                              ? QDateTime::fromSecsSinceEpoch(info.st_mtim.tv_sec, times.zone)
                              : fatClockTime(info.st_mtim.tv_sec, times);
    ClockFile result{{modified, info.st_mtim.tv_sec}, {}};
    if (!contents || info.st_size < 0 || info.st_size > InputBudget::deviceState)
        return result;
    QFile file;
    if (!file.open(fd.value, QIODevice::ReadOnly | QIODevice::Unbuffered,
                   QFileDevice::DontCloseHandle))
        return result;
    const auto input = readBounded(file, InputBudget::deviceState);
    if (input)
        result.bytes = input.bytes;
    return result;
}

std::optional<IpodClockFileTimes> mountedClockFileTimes(const QString &mountPoint) {
    struct timezone kernelZone{};
    // glibc's gettimeofday wrapper returns zeroes for the obsolete timezone argument.
    // After a zone change, cached FAT mtimes can leave Last seen off by that change until reconnect.
    if (::syscall(SYS_gettimeofday, nullptr, &kernelZone) != 0)
        return std::nullopt;
    const auto info = readBounded(u"/proc/self/mountinfo"_s, InputBudget::deviceState);
    if (!info)
        return std::nullopt;
    const auto correction =
        fatClockCorrectionForMount(info.bytes, mountPoint, kernelZone.tz_minuteswest);
    return correction ? std::optional{IpodClockFileTimes{*correction, QTimeZone::systemTimeZone()}}
                      : std::nullopt;
}
} // namespace

std::optional<int> fatClockCorrection(QByteArrayView mountOptions, int kernelMinutesWest) {
    qint64 correction = -qint64(kernelMinutesWest) * 60;
    for (const auto &option : mountOptions.toByteArray().split(',')) {
        if (option.startsWith("tz=")) {
            if (option != "tz=UTC")
                return std::nullopt;
            correction = 0;
        } else if (option.startsWith("time_offset=")) {
            bool ok = false;
            const int minutes = QByteArrayView(option).sliced(12).toInt(&ok);
            if (!ok || minutes < -24 * 60 || minutes > 24 * 60)
                return std::nullopt;
            correction = minutes * 60;
        } else if (option == "tz" || option == "time_offset") {
            return std::nullopt;
        }
    }
    if (correction < std::numeric_limits<int>::min() ||
        correction > std::numeric_limits<int>::max())
        return std::nullopt;
    return int(correction);
}

std::optional<int> fatClockCorrectionForMount(QByteArrayView mountInfo, const QString &mountPoint,
                                              int kernelMinutesWest) {
    if (!QDir::isAbsolutePath(mountPoint) || mountPoint.contains(u'\0'))
        return std::nullopt;
    const auto target = QDir::cleanPath(mountPoint);
    qsizetype longest = -1;
    std::optional<int> selected;
    for (const auto &line : mountInfo.toByteArray().split('\n')) {
        const auto separator = line.indexOf(" - ");
        if (separator < 0)
            continue;
        const auto fields = line.left(separator).split(' ');
        const auto filesystem = line.mid(separator + 3).split(' ');
        if (fields.size() < 6 || filesystem.size() < 3)
            continue;
        const auto path = mountInfoPath(fields.at(4));
        if (!path ||
            (target != *path && !target.startsWith(*path == u"/"_s ? *path : *path + u'/')) ||
            path->size() < longest)
            continue;
        const auto correction =
            filesystem[0] == "vfat" || filesystem[0] == "msdos"
                ? fatClockCorrection(fields[5] + ',' + filesystem[2], kernelMinutesWest)
                : std::nullopt;
        if (path->size() == longest && selected != correction)
            selected = std::nullopt; // Do not guess between stacked, conflicting mounts.
        else
            selected = correction;
        longest = path->size();
    }
    return selected;
}

QDateTime fatClockTime(qint64 fileSeconds, const IpodClockFileTimes &times) {
    const auto correction = times.correctionSeconds;
    if ((correction > 0 && fileSeconds > std::numeric_limits<qint64>::max() - correction) ||
        (correction < 0 && fileSeconds < std::numeric_limits<qint64>::min() - correction))
        return {};
    return wallClockTime(fileSeconds + correction, times.zone);
}

std::optional<QList<QDateTime>> parseClockPlayCounts(QByteArrayView bytes, const QTimeZone &zone) {
    if (!zone.isValid() || bytes.size() < 16 || bytes.first(4) != "mhdp")
        return std::nullopt;
    const auto header = qFromLittleEndian<quint32>(bytes.data() + 4);
    const auto entry = qFromLittleEndian<quint32>(bytes.data() + 8);
    const auto count = qFromLittleEndian<quint32>(bytes.data() + 12);
    if (header < 16 || header > bytes.size() || entry < 28 ||
        count > (bytes.size() - header) / entry)
        return std::nullopt;
    QList<QDateTime> dates;
    for (quint32 i = 0; i < count; ++i) {
        const auto *row = bytes.data() + header + qsizetype(i) * entry;
        for (const auto offset : {0, 20}) {
            if (qFromLittleEndian<quint32>(row + offset) == 0)
                continue;
            const auto raw = qFromLittleEndian<quint32>(row + offset + 4);
            if (raw != 0) {
                const auto date = wallClockTime(qint64(raw) - ipodEpochOffset, zone);
                if (date.isValid())
                    dates.append(date);
            }
        }
    }
    return dates;
}

IpodClockEvidence readIpodClockEvidence(const QString &mountPoint,
                                        const std::optional<IpodClockFileTimes> &times) {
    if (!QDir::isAbsolutePath(mountPoint) || mountPoint.contains(u'\0'))
        return {};
    const auto context = times ? times : mountedClockFileTimes(mountPoint);
    if (!context || !context->zone.isValid())
        return {};
    const ClockFd mount(::open(QFile::encodeName(mountPoint).constData(),
                               O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (mount.value < 0)
        return {};
    const ClockFd control(
        ::openat(mount.value, "iPod_Control", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    if (control.value < 0)
        return {};
    const ClockFd tunes(
        ::openat(control.value, "iTunes", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    const ClockFd device(
        ::openat(control.value, "Device", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
    IpodClockEvidence evidence;
    evidence.database =
        clockFileAt(tunes.value, "iTunesDB", *context, ClockTimeSource::Computer).modified.wallTime;
    const auto counts =
        clockFileAt(tunes.value, "Play Counts", *context, ClockTimeSource::Ipod, true);
    if (counts.modified.wallTime.isValid())
        evidence.plays.append(counts.modified);
    if (const auto dates = parseClockPlayCounts(counts.bytes, context->zone)) {
        for (const auto &date : *dates)
            evidence.plays.append(date);
    }
    for (const auto *name : {"Preferences", "clock", "alarms"}) {
        const auto time = clockFileAt(device.value, name, *context, ClockTimeSource::Ipod).modified;
        if (time.wallTime.isValid())
            evidence.other.append(time);
    }
    return evidence;
}

IpodClockReading judgeIpodClock(const IpodClockEvidence &evidence, const QDateTime &now,
                                const IpodClockMemory &memory) {
    const auto fresh = newClockEvidence(evidence, memory);
    const auto newest = newestClockEvidence(fresh);
    IpodClockReading reading{clockEvidenceState(fresh, now, newest), newest, {}};
    if (reading.state != IpodClockState::Unknown)
        return reading;
    if (memory.reading.state != IpodClockState::Unknown)
        return memory.reading;
    return reading;
}

IpodClockMemory observeIpodClock(const IpodClockEvidence &evidence, const QDateTime &now,
                                 const IpodClockMemory &memory) {
    auto updated = memory;
    updated.reading = judgeIpodClock(evidence, now, memory);
    const auto fresh = newClockEvidence(evidence, memory);
    const auto state = clockEvidenceState(fresh, now, newestClockEvidence(fresh));
    // The last reading no longer comes from the click/restore, but its dates stay excluded.
    if (state != IpodClockState::Unknown)
        updated.origin = IpodClockMemory::Origin::None;
    return updated;
}

IpodClockMemory rememberIpodClockSet(const IpodClockEvidence &evidence,
                                     const QDateTime &clickedAt) {
    const auto newest = newestClockEvidence(evidence);
    if (!clickedAt.isValid())
        return {};
    return {IpodClockMemory::Origin::Set,
            clockEvidenceDates(evidence),
            {IpodClockState::Set, newest, clickedAt},
            clockEvidenceFileDates(evidence)};
}

IpodClockMemory rememberIpodClockRestore(const IpodClockEvidence &evidence) {
    return {IpodClockMemory::Origin::Restore,
            clockEvidenceDates(evidence),
            {},
            clockEvidenceFileDates(evidence)};
}

} // namespace iput::core
