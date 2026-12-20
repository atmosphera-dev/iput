// SPDX-License-Identifier: GPL-3.0-or-later
#include "library/library_policy.h"
#include "library/library_index.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>

namespace iput::core {
namespace {

bool atOrBelow(const QString &path, const QString &root) {
    return path == root || path.startsWith(root.endsWith(u'/') ? root : root + u'/');
}

// Resolve through the nearest existing ancestor, even when staging has not been created yet.
QString canonicalPath(const QString &path) {
    QString prefix = QDir::cleanPath(path);
    QStringList suffix;
    while (true) {
        const QFileInfo info(prefix);
        if (const auto canonical = info.canonicalFilePath(); !canonical.isEmpty())
            return QDir::cleanPath(QDir(canonical).filePath(suffix.join(u'/')));
        const auto parent = info.absolutePath();
        if (parent == prefix)
            return QDir::cleanPath(path);
        suffix.prepend(info.fileName());
        prefix = parent;
    }
}

} // namespace

LibraryPolicy::LibraryPolicy(const QStringList &exclusions) {
    for (const auto &path : exclusions) {
        if (QDir::isAbsolutePath(path) && !path.contains(u'\0'))
            m_exclusions.append(canonicalPath(path));
    }
    m_exclusions.removeDuplicates();
    m_exclusions.sort();
}

QString LibraryPolicy::scanPolicyKey(FolderKind kind) const {
    const auto roots = QJsonDocument(QJsonArray::fromStringList(m_exclusions));
    const auto hash =
        QCryptographicHash::hash(roots.toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
    return QString::number(kLibraryScanPolicy) + u':' + folderKindKey(kind) + u':' +
           QString::fromLatin1(hash.toHex());
}

bool LibraryPolicy::excludes(const QString &path, const QString &folder) const {
    if (m_exclusions.isEmpty())
        return false;
    const auto mapped =
        QDir::cleanPath(QDir(canonicalPath(folder)).filePath(QDir(folder).relativeFilePath(path)));
    const auto real = QFileInfo(path).canonicalFilePath();
    return std::any_of(m_exclusions.cbegin(), m_exclusions.cend(), [&](const auto &root) {
        return atOrBelow(mapped, root) || (!real.isEmpty() && atOrBelow(real, root));
    });
}

bool LibraryPolicy::admits(const QString &path, const QString &folder, FolderKind kind,
                           std::optional<LibraryKind> media) const {
    if (!QDir::isAbsolutePath(path) || !QDir::isAbsolutePath(folder) || path.contains(u'\0') ||
        folder.contains(u'\0') || QDir::cleanPath(path) != path || path == folder ||
        !atOrBelow(path, folder) || (media && !folderAllowsLibraryKind(kind, *media)))
        return false;
    const auto relative = QDir(folder).relativeFilePath(path);
    for (const auto &component : QStringView(relative).split(u'/')) {
        if (component.startsWith(u'.'))
            return false;
    }
    if (excludes(path, folder))
        return false;
    const auto real = QFileInfo(path).canonicalFilePath();
    // The walk does not follow links below the configured root. Missing paths are left
    // for liveness classification; a known resolved path must match the walk's path.
    return real.isEmpty() || real == QDir(canonicalPath(folder)).filePath(relative);
}

bool folderCovered(const QString &storedKey, const LibraryPolicy &policy, FolderKind kind) {
    return !storedKey.isEmpty() && storedKey == policy.scanPolicyKey(kind);
}

} // namespace iput::core
