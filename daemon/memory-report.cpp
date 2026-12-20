// SPDX-License-Identifier: GPL-3.0-or-later
#include "memory-report.h"
#include "io/bounded-read.h"

#include <QCoreApplication>
#include <QDir>
#include <QSet>
#include <algorithm>
#include <limits>
#include <optional>
#include <utility>

namespace iput::daemon {
using namespace Qt::StringLiterals;
namespace {

constexpr qsizetype memoryReportInputLimit = 1024 * 1024;

QByteArray readFile(const QString &path) {
    auto input = core::readBounded(path, memoryReportInputLimit);
    return input ? std::move(input.bytes) : QByteArray{};
}

std::optional<quint64> unsignedValue(const QByteArray &text) {
    if (text.isEmpty() ||
        !std::all_of(text.cbegin(), text.cend(), [](char ch) { return ch >= '0' && ch <= '9'; }))
        return std::nullopt;
    bool ok = false;
    const auto value = text.toULongLong(&ok);
    return ok ? std::optional<quint64>(value) : std::nullopt;
}

QString memoryCgroup() {
    for (const auto &line : readFile(u"/proc/self/cgroup"_s).split('\n')) {
        if (line.startsWith("0::/")) {
            const auto path = QString::fromUtf8(line.sliced(3));
            // A namespaced mount may not expose the daemon's cgroup at all.
            if (!path.split(u'/').contains(u".."_s))
                return u"/sys/fs/cgroup"_s + path;
        }
    }
    return {};
}

QList<QVariantMap> childMemory(qint64 daemonPid) {
    QList<QVariantMap> children;
    QSet<qint64> seen{daemonPid};
    QList<qint64> parents{daemonPid};
    while (!parents.isEmpty()) {
        const auto parent = parents.takeLast();
        // Qt workers can spawn children from threads other than the group leader.
        const QDir tasks(u"/proc/%1/task"_s.arg(parent));
        for (const auto &task : tasks.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const auto pids = readFile(tasks.filePath(task + u"/children"_s)).simplified();
            for (const auto &pidText : pids.split(' ')) {
                const auto pid = pidText.toLongLong();
                if (pid <= 0 || seen.contains(pid))
                    continue;
                auto status = parseProcessStatus(readFile(u"/proc/%1/status"_s.arg(pid)));
                if (status.take(u"PPid"_s).toLongLong() != parent)
                    continue; // The child exited, was reparented, or its PID was recycled.
                status.remove(u"RssAnon"_s);
                status.insert(u"pid"_s, pid);
                children.append(status);
                parents.append(pid);
                seen.insert(pid);
            }
        }
    }
    std::sort(children.begin(), children.end(), [](const auto &a, const auto &b) {
        return a.value(u"pid"_s).toLongLong() < b.value(u"pid"_s).toLongLong();
    });
    return children;
}

} // namespace

QVariantMap parseMemoryStat(const QByteArray &contents) {
    QVariantMap values;
    for (const auto &line : contents.split('\n')) {
        const auto fields = line.simplified().split(' ');
        if (fields.size() != 2)
            continue;
        const auto &key = fields.first();
        if (key == "anon" || key == "file" || key == "shmem") {
            if (const auto value = unsignedValue(fields.last()))
                values.insert(QString::fromLatin1(key), *value);
        }
    }
    return values;
}

QVariantMap parseProcessStatus(const QByteArray &contents) {
    QVariantMap values;
    for (const auto &line : contents.split('\n')) {
        const auto colon = line.indexOf(':');
        if (colon < 0)
            continue;
        const auto key = line.first(colon);
        if (key != "Name" && key != "PPid" && key != "VmRSS" && key != "RssAnon")
            continue;
        const auto value = line.sliced(colon + 1).trimmed();
        if (key == "Name") {
            values.insert(u"name"_s, QString::fromUtf8(value));
        } else if (key == "PPid") {
            if (const auto pid = unsignedValue(value))
                values.insert(u"PPid"_s, *pid);
        } else {
            const auto fields = value.simplified().split(' ');
            if (fields.size() != 2 || fields.last() != "kB")
                continue;
            const auto kib = unsignedValue(fields.first());
            if (kib && *kib <= std::numeric_limits<quint64>::max() / 1024)
                values.insert(QString::fromLatin1(key), *kib * 1024);
        }
    }
    return values;
}

QVariantMap readMemoryReport() {
    QVariantMap report;
    if (const auto directory = memoryCgroup(); !directory.isEmpty()) {
        const QDir cgroup(directory);
        report = parseMemoryStat(readFile(cgroup.filePath(u"memory.stat"_s)));
        for (const auto &key : {u"memory.current"_s, u"memory.peak"_s}) {
            if (const auto value = unsignedValue(readFile(cgroup.filePath(key)).trimmed()))
                report.insert(key, *value);
        }
    }
    const auto status = parseProcessStatus(readFile(u"/proc/self/status"_s));
    if (status.contains(u"RssAnon"_s))
        report.insert(u"RssAnon"_s, status.value(u"RssAnon"_s));
    report.insert(u"children"_s,
                  QVariant::fromValue(childMemory(QCoreApplication::applicationPid())));
    return report;
}

} // namespace iput::daemon
