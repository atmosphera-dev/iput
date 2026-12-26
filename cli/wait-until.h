// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QEventLoop>
#include <QTimer>
#include <functional>

namespace IPut::Cli {

inline bool waitUntil(const std::function<bool()> &done, QEventLoop &loop,
                      const QTimer *deadline = nullptr) {
    // A wake-up is only a reason to check again, not evidence of completion.
    while (!done()) {
        if (deadline && !deadline->isActive())
            return false;
        loop.exec();
    }
    return true;
}

} // namespace IPut::Cli
