// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QByteArrayView>
#include <QString>
#include <functional>

class QFile;
class QFileDevice;

namespace iput::core {

// The view is valid only for the call. Return false to stop the stream.
using ConsumeChunk = std::function<bool(QByteArrayView)>;

bool streamFile(const QString &path, const ConsumeChunk &consume);
// Only the requested range is delivered; neither overload moves a file cursor.
bool streamRange(const QString &path, qint64 offset, qint64 length, const ConsumeChunk &consume);
bool streamRange(int fd, qint64 offset, qint64 length, const ConsumeChunk &consume);

// Devices start at offset zero; the output is a new file owned by the caller.
// The caller publishes/commits it only on success.
bool copyFile(QFile &source, QFileDevice &output, const ConsumeChunk &consume = {});
bool copyFile(const QString &source, QFileDevice &output, const ConsumeChunk &consume = {});

} // namespace iput::core
