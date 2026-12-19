// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>

namespace iput::core {

bool renameNewFile(const QString &src, const QString &dst, QString *error = nullptr,
                   int *errorNumber = nullptr);
bool exchangeFiles(const QString &a, const QString &b, QString *error = nullptr);

} // namespace iput::core
