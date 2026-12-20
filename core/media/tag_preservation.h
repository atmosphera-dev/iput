// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/probe_result.h"

#include <QSet>

namespace iput::core {

// The caller supplies the exact frame/atom IDs it is replacing. Any unknown
// framing or unintended payload difference is a rejection, not an approximation.
bool preservationDiff(const QString &original, const QString &edited, Container container,
                      const QSet<QByteArray> &intendedFields);

} // namespace iput::core
