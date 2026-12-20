// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArray>
#include <optional>

class QFile;

namespace iput::core {

struct Mp4Box {
    QByteArray type;
    qint64 payload, end;
};

// Read one bounded box. The device probe and preservation check share this framing.
std::optional<Mp4Box> readMp4Box(QFile &file, qint64 start, qint64 end);

} // namespace iput::core
