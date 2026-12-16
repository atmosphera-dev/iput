// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <QByteArrayView>
#include <QList>
#include <QString>
#include <optional>

namespace iput::core {

struct SysInfoReadResult {
    QByteArray bytes;
    QString error;
};

// Input includes the four-byte INQUIRY VPD header in each reply.
std::optional<QList<quint8>> parseVpdPageList(QByteArrayView reply);
std::optional<QByteArray> concatenateVpdPayloads(const QList<quint8> &pages,
                                                 const QList<QByteArray> &replies);
SysInfoReadResult readSysInfoExtended(const QString &blockDevice);

} // namespace iput::core
