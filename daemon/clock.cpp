// SPDX-License-Identifier: GPL-3.0-or-later
#include "clock.h"

#include <QLocale>
#include <QProcess>

using namespace Qt::StringLiterals;
using namespace iput::core;

namespace iput::daemon {
namespace {
QDateTime clockDate(const QJsonValue &value) {
    return QDateTime::fromString(value.toString(), Qt::ISODateWithMs);
}

QString clockDateText(const QDateTime &date, const QDateTime &now) {
    const auto local = date.toLocalTime();
    return QLocale(QLocale::English)
        .toString(local, local.date().year() == now.toLocalTime().date().year()
                             ? u"MMM d, HH:mm"_s
                             : u"MMM d, yyyy, HH:mm"_s);
}
} // namespace

IpodClockMemory clockMemory(const QJsonObject &object) {
    const auto origin = object.value(u"origin"_s).toString();
    return {origin == u"set"_s       ? IpodClockMemory::Origin::Set
            : origin == u"restore"_s ? IpodClockMemory::Origin::Restore
                                     : IpodClockMemory::Origin::None,
            clockDate(object.value(u"newest"_s)), clockDate(object.value(u"setAt"_s))};
}

QJsonObject clockMemoryJson(const IpodClockMemory &memory) {
    return {{u"origin"_s, memory.origin == IpodClockMemory::Origin::Set       ? u"set"_s
                          : memory.origin == IpodClockMemory::Origin::Restore ? u"restore"_s
                                                                              : u"none"_s},
            {u"newest"_s, memory.newest.toString(Qt::ISODateWithMs)},
            {u"setAt"_s, memory.setAt.toString(Qt::ISODateWithMs)}};
}

QVariantMap clockProperties(const IpodClockReading &reading, const QDateTime &now) {
    QString state = u"unknown"_s, text = u"Set it to this computer's time?"_s, seen;
    switch (reading.state) {
    case IpodClockState::Unknown:
        break;
    case IpodClockState::Matches:
        state = u"matches"_s;
        text = u"Matches this computer's time"_s;
        break;
    case IpodClockState::Different:
        state = u"different"_s;
        text = u"Different from this computer's time"_s;
        break;
    case IpodClockState::Set:
        state = u"set"_s;
        text = u"Set to this computer's time"_s;
        break;
    }
    if (reading.state == IpodClockState::Set && reading.setAt.isValid())
        seen = clockDateText(reading.setAt, now);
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
        return {u"ClockFailed"_s, u"Setting the iPod's clock timed out."_s};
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
