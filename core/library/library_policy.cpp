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

} // namespace

// Resolve through the nearest existing ancestor even if the file is now missing.
QString libraryCanonicalPath(const QString &path) {
    QString prefix = QDir::cleanPath(path);
    QStringList suffix;
    QSet<QString> seenLinks;
    while (true) {
        const QFileInfo info(prefix);
        if (const auto canonical = info.canonicalFilePath(); !canonical.isEmpty())
            return QDir::cleanPath(QDir(canonical).filePath(suffix.join(u'/')));
        if (info.isSymLink() && !seenLinks.contains(prefix)) {
            seenLinks.insert(prefix);
            prefix = info.symLinkTarget();
            continue;
        }
        const auto parent = info.absolutePath();
        if (parent == prefix)
            return QDir::cleanPath(path);
        suffix.prepend(info.fileName());
        prefix = parent;
    }
}

QString libraryDirectoryRelativePath(const QString &directory, const QString &path) {
    if (directory.isEmpty() || path.isEmpty())
        return {};
    const auto root = QDir::cleanPath(directory);
    const auto file = QDir::cleanPath(path);
    const auto prefix = root.endsWith(u'/') ? root : root + u'/';
    return file.startsWith(prefix) && file.size() > prefix.size() ? file.mid(prefix.size())
                                                                  : QString{};
}

QString libraryDirectorySpelling(const QString &root, const QString &directory) {
    if (root.isEmpty() || !QDir::isAbsolutePath(directory))
        return {};
    const auto canonicalRoot = libraryCanonicalPath(root);
    auto ancestor = QDir::cleanPath(directory);
    QStringList components;
    while (!ancestor.isEmpty()) {
        const bool interior = !libraryDirectoryRelativePath(root, ancestor).isEmpty() ||
                              !libraryDirectoryRelativePath(canonicalRoot, ancestor).isEmpty();
        if (ancestor == root || (!interior && libraryCanonicalPath(ancestor) == canonicalRoot)) {
            auto result = root;
            for (const auto &part : components) {
                if (part.startsWith(u'.'))
                    return {};
                result = QDir(result).filePath(part);
                if (QFileInfo(result).isSymLink())
                    return {};
            }
            return result;
        }
        const QFileInfo info(ancestor);
        if (info.absolutePath() == ancestor)
            break;
        components.prepend(info.fileName());
        ancestor = info.absolutePath();
    }
    return {};
}

QPair<QString, QString> libraryDirectorySelection(const QStringList &roots,
                                                  const QString &directory) {
    QPair<QString, QString> selected;
    qsizetype specificity = -1;
    bool registered = false;
    for (const auto &root : roots) {
        const auto spelling = libraryDirectorySpelling(root, directory);
        const auto depth = libraryCanonicalPath(root).size();
        const bool exact =
            directory == root || !libraryDirectoryRelativePath(root, directory).isEmpty();
        if (!spelling.isEmpty() &&
            (depth > specificity ||
             (depth == specificity &&
              ((exact && !registered) ||
               (exact == registered && root.size() > selected.first.size()))))) {
            selected = {root, spelling};
            specificity = depth;
            registered = exact;
        }
    }
    return selected;
}

LibraryPolicy::LibraryPolicy(const QStringList &exclusions) {
    for (const auto &path : exclusions) {
        if (QDir::isAbsolutePath(path) && !path.contains(u'\0'))
            m_exclusions.append(libraryCanonicalPath(path));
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
    const auto mapped = QDir::cleanPath(
        QDir(libraryCanonicalPath(folder)).filePath(QDir(folder).relativeFilePath(path)));
    const auto real = QFileInfo(path).canonicalFilePath();
    return std::any_of(m_exclusions.cbegin(), m_exclusions.cend(), [&](const auto &root) {
        return atOrBelow(mapped, root) || (!real.isEmpty() && atOrBelow(real, root));
    });
}

bool LibraryPolicy::admits(const QString &path, const QString &folder, FolderKind kind,
                           std::optional<LibraryKind> media, const QByteArray &hash,
                           const LibraryExclusions &hidden) const {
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
    if (!hash.isEmpty() && !hidden.isEmpty() &&
        hidden.contains({real.isEmpty() ? libraryCanonicalPath(path) : real, hash}))
        return false;
    // The walk does not follow links below the configured root. Missing paths are left
    // for liveness classification; a known resolved path must match the walk's path.
    return real.isEmpty() || real == QDir(libraryCanonicalPath(folder)).filePath(relative);
}

bool folderCovered(const QString &storedKey, const LibraryPolicy &policy, FolderKind kind) {
    return !storedKey.isEmpty() && storedKey == policy.scanPolicyKey(kind);
}

} // namespace iput::core
