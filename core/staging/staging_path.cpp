// SPDX-License-Identifier: GPL-3.0-or-later
#include "staging/staging_path.h"

#include <QByteArray>
#include <QRegularExpression>

namespace iput::core {
namespace {

QString safeComponent(QString value, qsizetype maxBytes) {
    const QString forbidden = QStringLiteral("\"*/:<>?\\|");
    for (QChar &ch : value) {
        if (ch.category() == QChar::Other_Control || forbidden.contains(ch))
            ch = u'_';
    }
    value = value.trimmed();

    const QByteArray bytes = value.toUtf8();
    if (bytes.size() > maxBytes) {
        while ((static_cast<unsigned char>(bytes.at(maxBytes)) & 0xc0) == 0x80)
            --maxBytes;
        value = QString::fromUtf8(bytes.constData(), maxBytes);
    }

    while (value.endsWith(u'.') || value.endsWith(u' '))
        value.chop(1);
    if (value.isEmpty())
        return QStringLiteral("_");
    if (value.startsWith(u'.'))
        value[0] = u'_';

    static const QRegularExpression reserved(
        QStringLiteral("\\A(?:CON|PRN|AUX|NUL|(?:COM|LPT)[1-9\\x{B9}\\x{B2}\\x{B3}]) *(?:\\.|\\z)"),
        QRegularExpression::CaseInsensitiveOption);
    if (reserved.match(value).hasMatch()) {
        // Reserve one byte for the prefix even when the input is at the length limit.
        if (value.toUtf8().size() == maxBytes)
            return safeComponent(u'_' + value, maxBytes);
        value.prepend(u'_');
    }
    return value;
}

} // namespace

QString stagingCollisionKey(const QString &path) {
    return path.normalized(QString::NormalizationForm_C).toCaseFolded();
}

QString stagingPathFor(const TrackTags &tags, MediaKind kind, const QSet<QString> &occupiedPaths,
                       MusicAudioFormat audioFormat) {
    QSet<QString> occupied;
    for (const QString &path : occupiedPaths)
        occupied.insert(stagingCollisionKey(path));
    return allocateStagingPath(tags, kind, audioFormat, [&](const QString &path) {
        return occupied.contains(stagingCollisionKey(path));
    });
}

QString allocateStagingPath(const TrackTags &tags, MediaKind kind, MusicAudioFormat audioFormat,
                            const StagingPathOccupied &occupied) {
    constexpr qsizetype componentLimit = 255;
    QString directory;
    QString stem;
    QString extension;

    switch (kind) {
    case MediaKind::Music: {
        const auto albumArtist = tags.albumArtists.isEmpty() ? tags.artist() : tags.albumArtist();
        directory = QStringLiteral("Music/%1/%2/")
                        .arg(safeComponent(albumArtist, componentLimit),
                             safeComponent(tags.album, componentLimit));
        const QString number = QStringLiteral("%1").arg(qMax(0, tags.trackNumber), 2, 10, u'0');
        stem = number + u' ' + safeComponent(tags.title, componentLimit);
        extension = u'.' + musicAudioSuffix(audioFormat);
        break;
    }
    case MediaKind::MusicVideo:
        directory =
            QStringLiteral("Music Videos/%1/").arg(safeComponent(tags.artist(), componentLimit));
        stem = tags.title;
        extension = QStringLiteral(".m4v");
        break;
    default:
        return {};
    }

    QString suffix;
    for (qsizetype number = 2;; ++number) {
        const QString candidate =
            directory + safeComponent(stem, componentLimit - suffix.size() - extension.size()) +
            suffix + extension;
        if (!occupied(candidate))
            return candidate;
        suffix = QStringLiteral(" (%1)").arg(number);
    }
}

QString stagingPlaylistPath(const QString &name, const QSet<QString> &occupiedPaths) {
    QSet<QString> occupied;
    for (const auto &path : occupiedPaths)
        occupied.insert(stagingCollisionKey(path));
    QString suffix;
    for (qsizetype number = 2;; ++number) {
        const auto stem = safeComponent(name, 250 - suffix.size());
        const auto path = QStringLiteral("Playlists/") + stem + suffix + QStringLiteral(".m3u8");
        if (!occupied.contains(stagingCollisionKey(path)))
            return path;
        suffix = QStringLiteral(" (%1)").arg(number);
    }
}

bool isStagingPlaylistPath(const QString &path) {
    const auto parts = path.split(u'/');
    if (parts.size() < 2 || parts.first() != QStringLiteral("Playlists"))
        return false;
    for (const auto &part : parts) {
        if (part.isEmpty() || part.startsWith(u'.') || part.contains(u'\0'))
            return false;
    }
    return parts.last().endsWith(QStringLiteral(".m3u8"), Qt::CaseInsensitive);
}

} // namespace iput::core
