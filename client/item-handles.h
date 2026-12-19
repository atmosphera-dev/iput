// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"

namespace IPut::Client {

QString escapeField(QStringView text);
std::optional<QString> unescapeField(QStringView text);

struct ItemHandle {
    QString kind, id;
    QString text() const;
    bool operator==(const ItemHandle &) const = default;
};

std::optional<ItemHandle> parseItemHandle(const QString &text);
QString itemViewForKind(const QString &kind);
// Returns one match (or nullptr) per input handle, in operand order. Rows are borrowed.
QList<const Item *> resolveHandles(const QList<ItemHandle> &handles, const QList<Item> &rows);

} // namespace IPut::Client
