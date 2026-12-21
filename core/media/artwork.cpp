// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/artwork.h"
#include "files/media_generation.h"
#include "media/cleanup.h"
#include "media/tag_writer.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QRegularExpression>
#include <QSaveFile>

namespace iput::core {
using namespace Qt::StringLiterals;

namespace {
QStringList sidecarCandidates(const QString &trackPath) {
    const auto folder = QFileInfo(trackPath).absoluteDir();
    const QDir parent(QDir::cleanPath(folder.filePath(u".."_s)));
    return {folder.filePath(u"cover.jpg"_s), folder.filePath(u"folder.jpg"_s),
            folder.filePath(u"front.jpg"_s), parent.filePath(u"cover.jpg"_s)};
}

QString sidecarIdentity(const QString &path, const QString &deviceMount) {
    const auto identity = FileGeneration::read(path);
    if (!identity)
        return {};
    if (deviceMount.isEmpty())
        return identity->key();
    const auto device = MountedFileGeneration::of(deviceMount, path, *identity);
    return device ? device->path + u':' + device->key() : QString{};
}

QByteArray readSidecar(const QString &path) {
    constexpr int maxBytes = 16 * 1024 * 1024;
    const QFileInfo info(path);
    QFile file(path);
    if (!info.isFile() || !file.open(QIODevice::ReadOnly) || file.size() > maxBytes)
        return {};
    const auto bytes = file.read(maxBytes + 1);
    return coverFormat(bytes) == CoverFormat::Unknown || isDummyCoverHash(bytes) ? QByteArray()
                                                                                 : bytes;
}

QByteArray renderArtworkThumbnail(const QByteArray &cover, CoverFormat format,
                                  const MediaProcess &media, const QString &source) {
    const auto result =
        media.run({.tool = u"ffmpeg"_s,
                   .step = u"artwork thumbnail"_s,
                   .file = source,
                   .args = {u"-v"_s, u"error"_s, u"-f"_s, u"image2pipe"_s, u"-c:v"_s,
                            format == CoverFormat::Png ? u"png"_s : u"mjpeg"_s, u"-i"_s,
                            u"pipe:0"_s, u"-frames:v"_s, u"1"_s, u"-vf"_s,
                            u"scale=128:128:force_original_aspect_ratio=decrease"_s, u"-c:v"_s,
                            u"png"_s, u"-threads"_s, u"1"_s, u"-f"_s, u"image2pipe"_s, u"pipe:1"_s},
                   .out = ProcessOutput::collect(),
                   .idleMs = 5000,
                   .input = cover});
    return result.ok() ? result.out : QByteArray{};
}
} // namespace

QString artworkSidecarGeneration(const QString &trackPath, const QString &deviceMount) {
    QStringList identities;
    for (const auto &sidecar : sidecarCandidates(trackPath))
        identities.append(sidecarIdentity(sidecar, deviceMount));
    return identities.join(u'|');
}

ArtworkSource resolveArtworkSource(const QString &trackPath, MediaKind kind, bool hasEmbeddedArt,
                                   const QSet<QString> &sidecars) {
    if (hasEmbeddedArt)
        return {ArtworkKind::Embedded, {}};

    if (!trackPath.startsWith(u'/') || trackPath.endsWith(u'/') || trackPath.contains(u'\0'))
        return {};

    const QString cover = QStringLiteral("cover.jpg");
    const QString directory = trackPath.left(trackPath.lastIndexOf(u'/'));
    for (const QString &name : {cover, QStringLiteral("folder.jpg"), QStringLiteral("front.jpg")}) {
        const QString path = directory + u'/' + name;
        if (sidecars.contains(path))
            return {ArtworkKind::File, path};
    }

    static const QRegularExpression discFolder(QStringLiteral("\\A(?:CD|Disc) [0-9]+\\z"),
                                               QRegularExpression::CaseInsensitiveOption);
    const qsizetype parentSlash = directory.lastIndexOf(u'/');
    if (parentSlash >= 0 && discFolder.match(directory.mid(parentSlash + 1)).hasMatch()) {
        const QString path = directory.left(parentSlash + 1) + cover;
        if (sidecars.contains(path))
            return {ArtworkKind::File, path};
    }

    if (kind == MediaKind::MusicVideo)
        return {ArtworkKind::VideoFrame, trackPath};
    return {};
}

QByteArray readArtworkCover(const QString &trackPath, MediaKind kind, const QByteArray &embedded) {
    if (coverFormat(embedded) != CoverFormat::Unknown && !isDummyCoverHash(embedded))
        return embedded;
    if (!QDir::isAbsolutePath(trackPath) || !QFileInfo(trackPath).isFile())
        return {};
    QSet<QString> valid;
    QMap<QString, QByteArray> candidates;
    for (const auto &path : sidecarCandidates(trackPath)) {
        const auto cover = readSidecar(path);
        if (!cover.isEmpty()) {
            valid.insert(path);
            candidates.insert(path, cover);
        }
    }
    return candidates.value(resolveArtworkSource(trackPath, kind, false, valid).path);
}

QString cacheArtworkThumbnail(const QString &cacheDirectory, const QByteArray &cover,
                              const MediaProcess &media, const QString &source) {
    const auto format = coverFormat(cover);
    if (format == CoverFormat::Unknown || !QDir::isAbsolutePath(cacheDirectory) ||
        !QDir().mkpath(cacheDirectory))
        return {};
    const auto key = QCryptographicHash::hash(cover, QCryptographicHash::Sha256).toHex();
    const auto path = QDir(cacheDirectory).filePath(QString::fromLatin1(key) + u".png"_s);
    const QFileInfo existing(path);
    if (existing.isFile() && !existing.isSymLink() && existing.size() > 0)
        return path;
    if (existing.isSymLink())
        return {};
    const auto png = renderArtworkThumbnail(cover, format, media, source);
    if (coverFormat(png) != CoverFormat::Png)
        return {};
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(png) != png.size() || !file.commit())
        return {};
    return path;
}

} // namespace iput::core
