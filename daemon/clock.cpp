// SPDX-License-Identifier: GPL-3.0-or-later
#include "clock.h"

#include <QLocale>
#include <QProcess>
#include <QJsonArray>
#include <algorithm>

using namespace Qt::StringLiterals;
using namespace iput::core;

namespace iput::daemon {
namespace {
QDateTime clockDate(const QJsonValue &value) {
    return QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
}

QString clockDateText(const QDateTime &date, const QDateTime &now) {
    return QLocale(QLocale::English)
        .toString(date, date.date().year() == now.toLocalTime().date().year()
                            ? u"MMM d, HH:mm"_s
                            : u"MMM d, yyyy, HH:mm"_s);
}

QString clockStateName(IpodClockState state) {
    switch (state) {
    case IpodClockState::Unknown:
        return u"unknown"_s;
    case IpodClockState::Matches:
        return u"matches"_s;
    case IpodClockState::Different:
        return u"different"_s;
    case IpodClockState::Set:
        return u"set"_s;
    }
    return u"unknown"_s;
}

IpodClockState clockState(const QJsonValue &value) {
    const auto state = value.toString();
    if (state == u"matches"_s)
        return IpodClockState::Matches;
    if (state == u"different"_s)
        return IpodClockState::Different;
    if (state == u"set"_s)
        return IpodClockState::Set;
    return IpodClockState::Unknown;
}

QList<qint64> clockMemoryDates(const QJsonValue &input) {
    QList<qint64> dates;
    for (const auto &value : input.toArray()) {
        if (value.isDouble())
            dates.append(value.toInteger());
    }
    std::sort(dates.begin(), dates.end());
    dates.erase(std::unique(dates.begin(), dates.end()), dates.end());
    return dates;
}

QJsonArray clockMemoryDatesJson(const QList<qint64> &input) {
    QJsonArray dates;
    for (const auto date : input)
        dates.append(date);
    return dates;
}
} // namespace

IpodClockMemory clockMemory(const QJsonObject &object) {
    const auto origin = object.value(u"origin"_s).toString();
    const auto reading = object.value(u"reading"_s).toObject();
    return {origin == u"set"_s       ? IpodClockMemory::Origin::Set
            : origin == u"restore"_s ? IpodClockMemory::Origin::Restore
                                     : IpodClockMemory::Origin::None,
            clockMemoryDates(object.value(u"dates"_s)),
            {clockState(reading.value(u"state"_s)), clockDate(reading.value(u"newest"_s)),
             clockDate(reading.value(u"setAt"_s))},
            clockMemoryDates(object.value(u"fileDates"_s))};
}

QJsonObject clockMemoryJson(const IpodClockMemory &memory) {
    const QJsonObject reading{{u"state"_s, clockStateName(memory.reading.state)},
                              {u"newest"_s, memory.reading.newest.toString(Qt::ISODateWithMs)},
                              {u"setAt"_s, memory.reading.setAt.toString(Qt::ISODateWithMs)}};
    return {{u"origin"_s, memory.origin == IpodClockMemory::Origin::Set       ? u"set"_s
                          : memory.origin == IpodClockMemory::Origin::Restore ? u"restore"_s
                                                                              : u"none"_s},
            {u"dates"_s, clockMemoryDatesJson(memory.dates)},
            {u"fileDates"_s, clockMemoryDatesJson(memory.fileDates)},
            {u"reading"_s, reading}};
}

QVariantMap clockProperties(const IpodClockReading &reading, const QDateTime &now) {
    const auto state = clockStateName(reading.state);
    QString text = u"Set it to this computer's time?"_s, seen;
    switch (reading.state) {
    case IpodClockState::Unknown:
        break;
    case IpodClockState::Matches:
        text = u"Matches this computer's time"_s;
        break;
    case IpodClockState::Different:
        text = u"Different from this computer's time"_s;
        break;
    case IpodClockState::Set:
        text = u"Set to this computer's time"_s;
        break;
    }
    if (reading.state == IpodClockState::Set && reading.setAt.isValid())
        seen = clockDateText(reading.setAt.toLocalTime(), now);
    else if (reading.state != IpodClockState::Unknown && reading.newest.isValid())
        seen = u"Last seen:\n"_s + clockDateText(reading.newest, now);
    return {{u"ClockState"_s, state}, {u"ClockText"_s, text}, {u"ClockSeenText"_s, seen}};
}

Result runClockHelper(const QString &program, const QString &node, const QString &guid) {
    QProcess process;
    process.setProgram(program);
    process.setArguments(
        {u"--disable-internal-agent"_s, QString::fromUtf8(IPUT_CLOCK_HELPER), node, guid});
    process.start();
    if (!process.waitForStarted(5000))
        return {u"ClockFailed"_s,
                u"Cannot start pkexec to set the iPod's clock. Install polkit."_s};
    // Cancellation never abandons an in-flight clock command. The worker waits for its result.
    if (!process.waitForFinished(30000)) {
        process.kill();
        process.waitForFinished();
        return {u"ClockFailed"_s,
                u"The iPod didn't answer in time. Reconnect it and check its clock."_s};
    }
    if (process.exitStatus() == QProcess::NormalExit) {
        switch (process.exitCode()) {
        case 0:
            return {};
        case 2:
            return {u"ClockFailed"_s, u"Setting this iPod's clock is not allowed."_s};
        case 3:
            return {u"ClockFailed"_s, u"The connected disk is not the expected iPod."_s};
        case 4:
            return {u"ClockFailed"_s, u"The iPod refused the clock command."_s};
        case 126:
            return {u"ClockFailed"_s, u"Authorization to set the iPod's clock was cancelled."_s};
        case 127:
            return {u"ClockFailed"_s,
                    u"Authorization to set the iPod's clock failed. Check polkit and its agent."_s};
        default:
            break;
        }
    }
    return {u"ClockFailed"_s, u"iPut could not set the iPod's clock."_s};
}
} // namespace iput::daemon
