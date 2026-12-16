// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <filesystem>
#include <optional>

namespace iput::core::detail {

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
