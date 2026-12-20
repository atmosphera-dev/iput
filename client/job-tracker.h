// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"

namespace IPut::Client {

// One job path in one service-owner generation. Progress is kept in the
// snapshot; the terminal result can outlive the exported object.
class JobTracker {
public:
    bool onRemoved(const QVariantMap &observed);
    bool applyReply(QVariantMap &properties);
    bool observeProperties(const QVariantMap &properties);
    void observeResult(const JobResult &result);
    const JobResult &result() const { return m_result; }
    bool removed() const { return m_removed; }

private:
    JobResult m_result;
    bool m_removed = false;
};

} // namespace IPut::Client
