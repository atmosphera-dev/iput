// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "choices.h"

#include <optional>

namespace IPut::Client {

struct ContentType {
    QString id, icon, title;
    QStringList views, mediaKinds, folderKinds;
};

struct ContentTabTarget {
    QString contentType, view;
    bool operator==(const ContentTabTarget &) const = default;
};

class ContentTypeRegistry {
public:
    static const QList<ContentType> &all();
    static const ContentType *find(const QString &id);
};

QList<Choice> contentViews(const ContentType &type);
bool folderHoldsContentType(const ContentType &type, const QString &folderKind);
std::optional<ContentTabTarget> legacyTabTarget(const QString &view);

} // namespace IPut::Client
