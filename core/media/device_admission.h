// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/probe_result.h"
#include "model/track_tags.h"

#include <QByteArray>

struct _Itdb_Device;
struct _Itdb_Track;

namespace iput::core {

QString deviceAdmission(const QString &file, const ProbeResult &probe, MediaKind kind,
                        const QByteArray &artwork = {});
QString deviceArtworkAdmission(const QString &file, const QByteArray &artwork);

namespace detail {
bool attachDecodableArtwork(_Itdb_Device *device, _Itdb_Track *track, const QByteArray &artwork);
}

} // namespace iput::core
