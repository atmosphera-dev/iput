// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QMap>
#include <QStringList>
#include <QVariant>

namespace IPut::Client {

using DictionaryList = QList<QVariantMap>;
using ObjectProperties = QMap<QString, QVariantMap>;

struct Snapshot {
    QVariantMap root;
    ObjectProperties devices;
    // Also includes recently finished jobs, which are not in root["Jobs"].
    ObjectProperties jobs;
};

struct Item {
    QString id, kind, title, artist, album, albumArtist;
    uint trackNumber = 0, discNumber = 0;
    qulonglong durationMs = 0, sizeBytes = 0;
    uint count = 0;
    QString state;
    double progress = -1;
    QString artwork;
    bool available = true;
    QString reason;
    bool needsInfo = false, canCleanUp = false, canEdit = false;
    QString needsInfoReason, cleanUpLabel, editLabel, categoryCleanUpLabel;
};

struct JobResult {
    QString state, errorCode, message;
    uint skippedCount = 0;
};

struct DeviceBattery {
    int percent = -1;
    QString state = QStringLiteral("unknown");
    QString text, detail, icon;
};

// Converts the wire types used in property maps to QtCore/QML-friendly values.
QVariant unpack(const QVariant &value);
void mergeProperties(QVariantMap &snapshot, const QVariantMap &changed,
                     const QStringList &invalidated);
QList<Item> decodeItems(const QVariantList &rows);
DeviceBattery decodeDeviceBattery(const QVariantMap &properties);
QVariantMap libraryQuery(QVariantMap query);
QStringList sortedDevicePaths(const ObjectProperties &devices);
bool isTerminalJobState(const QString &state);
JobResult jobResultFromProperties(const QVariantMap &properties);
bool isMissingJobReply(const QString &errorName, bool emptyProperties);
JobResult unknownJobResult();

} // namespace IPut::Client
