// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/item_outcome.h"

#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <filesystem>
#include <optional>

namespace iput::core::detail {

inline bool pathAtOrBelow(const QString &path, const QString &prefix) {
    return path == prefix || path.startsWith(prefix + u'/');
}

inline QStringList scanLocalPaths(const QString &root, ItemOutcomes &outcomes) {
    namespace fs = std::filesystem;
    QStringList pending{root}, files;
    while (!pending.isEmpty()) {
        const auto path = pending.takeLast();
        std::error_code error;
        const auto report = [&](const QString &item, const std::error_code &diagnosis) {
            outcomes.skip(item, item, {}, QString::fromLocal8Bit(diagnosis.message().c_str()));
        };
        for (fs::directory_iterator it(QFile::encodeName(path).constData(), error), end;
             !error && it != end; it.increment(error)) {
            if (it->path().filename().native().starts_with('.'))
                continue;
            const auto child = QFile::decodeName(it->path().c_str());
            std::error_code statusError;
            const auto status = it->symlink_status(statusError);
            if (statusError)
                report(child, statusError);
            else if (fs::is_directory(status))
                pending.append(child);
            else if (fs::is_regular_file(status))
                files.append(child);
        }
        if (error)
            report(path, error);
    }
    files.sort();
    return files;
}

// Unlike a Qt directory iterator, reports traversal errors instead of treating them as deletions.
inline std::optional<QStringList> listLocalFiles(const QString &path) {
    namespace fs = std::filesystem;
    if (path.isEmpty() || path.contains(u'\0'))
        return std::nullopt;
    std::error_code error;
    fs::recursive_directory_iterator iterator(QFile::encodeName(path).constData(), error);
    QStringList result;
    for (; !error && iterator != fs::recursive_directory_iterator(); iterator.increment(error)) {
        const auto &entry = *iterator;
        if (entry.path().filename().native().starts_with('.')) {
            iterator.disable_recursion_pending();
            continue;
        }
        const auto status = entry.symlink_status(error);
        if (error)
            return std::nullopt;
        if (fs::is_regular_file(status))
            result.append(QFile::decodeName(entry.path().c_str()));
    }
    if (error)
        return std::nullopt;
    result.sort();
    return result;
}

inline bool isPlaylist(const QFileInfo &info) {
    const auto ext = info.suffix().toLower();
    return ext == QStringLiteral("m3u") || ext == QStringLiteral("m3u8");
}

} // namespace iput::core::detail
