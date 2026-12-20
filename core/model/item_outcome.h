// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QFileInfo>
#include <QList>
#include <QString>

namespace iput::core {

struct ItemOutcome {
    QString id, path, title, reason, artist;
    QString reasonKind;
};

struct ItemOutcomes {
    QList<ItemOutcome> skipped;
    void skip(const QString &id, const QString &path, const QString &title, const QString &reason,
              const QString &artist = {}, const QString &reasonKind = {}) {
        skipped.append({id, path, title.isEmpty() ? QFileInfo(path).fileName() : title,
                        reason.isEmpty() ? QStringLiteral("Unknown item error") : reason, artist,
                        reasonKind});
    }
    bool isEmpty() const { return skipped.isEmpty(); }
};

} // namespace iput::core
