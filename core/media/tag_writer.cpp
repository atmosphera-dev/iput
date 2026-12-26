// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/tag_writer.h"
#include "files/media_generation.h"
#include "files/rename.h"
#include "io/one-pass-io.h"
#include "media/compatibility.h"
#include "media/conversion_cache.h"
#include "media/music_video.h"
#include "media/tag_preservation.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryFile>
#include <taglib/attachedpictureframe.h>
#include <taglib/fileref.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>
#include <taglib/id3v2header.h>
#include <taglib/id3v2tag.h>
#include <taglib/mp4coverart.h>
#include <taglib/mp4file.h>
#include <taglib/mp4item.h>
#include <taglib/mp4tag.h>
#include <taglib/mpegfile.h>
#include <taglib/textidentificationframe.h>
#include <taglib/tpropertymap.h>

#include <array>
#include <cstdio>
#include <limits>

namespace iput::core {
namespace {

namespace TL = TagLib;
namespace MP = TagLib::MP4;
using Picture = TL::ID3v2::AttachedPictureFrame;

struct TextField {
    QString TrackTags::*value;
    const char *id3;
    const char *mp4;
    const char *property;
};

constexpr std::array textFields{
    TextField{&TrackTags::title, "TIT2", "\251nam", "TITLE"},
    TextField{&TrackTags::album, "TALB", "\251alb", "ALBUM"},
    TextField{&TrackTags::sortArtist, "TSOP", "soar", "ARTISTSORT"},
    TextField{&TrackTags::sortTitle, "TSOT", "sonm", "TITLESORT"},
    TextField{&TrackTags::sortAlbum, "TSOA", "soal", "ALBUMSORT"},
    TextField{&TrackTags::sortAlbumArtist, "TSO2", "soaa", "ALBUMARTISTSORT"},
};
struct CreditField {
    QStringList TrackTags::*value;
    const char *id3, *mp4, *property;
};
constexpr std::array creditFields{
    CreditField{&TrackTags::artists, "TPE1", "\251ART", "ARTIST"},
    CreditField{&TrackTags::albumArtists, "TPE2", "aART", "ALBUMARTIST"},
};

constexpr int maxCoverSize = 16 * 1024 * 1024;

QString fromTag(const TL::String &text) {
    return QString::fromStdString(text.to8Bit(true));
}

TL::String toTag(const QString &text) {
    return TL::String(text.toUtf8().toStdString(), TL::String::UTF8);
}

QString firstText(const TL::StringList &list) {
    return list.isEmpty() ? QString() : fromTag(list.front());
}

QStringList readCredits(const TL::StringList &list) {
    QStringList values;
    for (const auto &text : list)
        values.append(fromTag(text));
    return values;
}

TL::StringList writeCredits(const QStringList &values) {
    TL::StringList list;
    for (const auto &value : values)
        list.append(toTag(value));
    return list;
}

int readDiscNumber(const QString &text) {
    bool ok = false;
    const auto slash = text.indexOf(u'/');
    const auto number = text.left(slash < 0 ? text.size() : slash).toInt(&ok);
    return ok && number > 0 ? number : 0;
}

QByteArray coverBytes(const TL::ByteVector &value) {
    if (value.size() > maxCoverSize)
        return {};
    const QByteArray bytes(value.data(), value.size());
    return coverFormat(bytes) != CoverFormat::Unknown ? bytes : QByteArray();
}

QString id3Text(const TL::ID3v2::Tag &tag, const char *id) {
    const auto &frames = tag.frameList(id);
    return frames.isEmpty() ? QString() : fromTag(frames.front()->toString());
}

void setId3Text(TL::ID3v2::Tag &tag, const char *id, const QString &text) {
    tag.removeFrames(id);
    if (!text.isEmpty()) {
        auto *frame = new TL::ID3v2::TextIdentificationFrame(id, TL::String::UTF16);
        frame->setText(toTag(text));
        tag.addFrame(frame);
    }
}

QByteArray id3Cover(const TL::ID3v2::Tag &tag) {
    QByteArray fallback;
    for (const auto *frame : tag.frameList("APIC")) {
        const auto *picture = dynamic_cast<const Picture *>(frame);
        if (!picture)
            continue;
        const auto bytes = coverBytes(picture->picture());
        if (bytes.isEmpty())
            continue;
        if (picture->type() == Picture::FrontCover)
            return bytes;
        if (fallback.isEmpty())
            fallback = bytes;
    }
    return fallback;
}

QByteArray flacCover(TL::FLAC::File &file) {
    QByteArray fallback;
    for (const auto *picture : file.pictureList()) {
        const auto bytes = coverBytes(picture->data());
        if (bytes.isEmpty())
            continue;
        if (picture->type() == TL::FLAC::Picture::FrontCover)
            return bytes;
        if (fallback.isEmpty())
            fallback = bytes;
    }
    return fallback;
}

void setId3Cover(TL::ID3v2::Tag &tag, const QByteArray &cover) {
    const auto frames = tag.frameList("APIC");
    for (auto *frame : frames) {
        if (const auto *picture = dynamic_cast<Picture *>(frame);
            picture && picture->type() == Picture::FrontCover)
            tag.removeFrame(frame);
    }
    auto *picture = new Picture;
    picture->setType(Picture::FrontCover);
    picture->setTextEncoding(TL::String::UTF16);
    picture->setDescription("Cover");
    picture->setMimeType(coverFormat(cover) == CoverFormat::Png ? "image/png" : "image/jpeg");
    picture->setPicture(TL::ByteVector(cover.constData(), static_cast<unsigned int>(cover.size())));
    tag.addFrame(picture);
}

void readBasicTags(TrackTags &result, const TL::Tag &tag) {
    result.title = fromTag(tag.title());
    result.artists = singleCredit(fromTag(tag.artist()));
    result.album = fromTag(tag.album());
    result.genre = fromTag(tag.genre());
    const auto track = tag.track();
    if (track <= static_cast<unsigned int>(std::numeric_limits<int>::max()))
        result.trackNumber = static_cast<int>(track);
}

bool hasYouTubeSource(const TL::PropertyMap &properties) {
    static const QRegularExpression url(
        QStringLiteral("https?://(?:[a-z0-9-]+\\.)?(?:youtube\\.com|youtu\\.be)/"),
        QRegularExpression::CaseInsensitiveOption);
    for (const auto *key : {"COMMENT", "PURL", "URL", "WEBSITE", "DESCRIPTION", "WOAS", "WOAF"}) {
        if (properties.contains(key)) {
            for (const auto &text : properties[key]) {
                if (url.match(fromTag(text)).hasMatch())
                    return true;
            }
        }
    }
    return false;
}

std::optional<ReadTagsResult> readMp3(const QByteArray &nativePath) {
    TL::MPEG::File file(nativePath.constData(), false);
    if (!file.isValid())
        return std::nullopt;
    ReadTagsResult result;
    if (const auto *id3 = file.ID3v2Tag(false)) {
        readBasicTags(result.tags, *id3);
        for (const auto &field : textFields)
            result.tags.*(field.value) = id3Text(*id3, field.id3);
        for (const auto &field : creditFields) {
            auto &values = result.tags.*(field.value);
            values.clear();
            for (const auto *frame : id3->frameList(field.id3)) {
                if (const auto *text =
                        dynamic_cast<const TL::ID3v2::TextIdentificationFrame *>(frame))
                    values.append(readCredits(text->fieldList()));
            }
        }
        result.tags.compilation = id3Text(*id3, "TCMP") == QStringLiteral("1");
        result.tags.discNumber = readDiscNumber(id3Text(*id3, "TPOS"));
        result.cover = id3Cover(*id3);
    } else if (const auto *tag = file.tag()) {
        readBasicTags(result.tags, *tag);
    }
    result.tags.fromYouTube = hasYouTubeSource(file.properties());
    return result;
}

bool writeMp3(const QByteArray &nativePath, const TrackTags &tags, const QByteArray &cover,
              bool replaceCover, bool preserveArtwork = false) {
    TL::MPEG::File file(nativePath.constData(), false);
    if (!file.isValid() || file.readOnly())
        return false;
    auto *tag = file.ID3v2Tag(true);
    for (const auto &field : textFields)
        setId3Text(*tag, field.id3, tags.*(field.value));
    for (const auto &field : creditFields) {
        tag->removeFrames(field.id3);
        const auto &values = tags.*(field.value);
        if (!values.isEmpty()) {
            auto *frame = new TL::ID3v2::TextIdentificationFrame(field.id3, TL::String::UTF16);
            frame->setText(writeCredits(values));
            tag->addFrame(frame);
        }
    }
    tag->setTrack(static_cast<unsigned int>(tags.trackNumber));
    setId3Text(*tag, "TPOS", tags.discNumber ? QString::number(tags.discNumber) : QString());
    setId3Text(*tag, "TCMP", tags.compilation ? QStringLiteral("1") : QString());
    tag->setGenre(toTag(tags.genre));
    tag->removeFrames("GEOB");
    if (replaceCover)
        tag->removeFrames("APIC");
    if (!cover.isEmpty())
        setId3Cover(*tag, cover);
    const auto version =
        preserveArtwork && tag->header()->majorVersion() == 4 ? TL::ID3v2::v4 : TL::ID3v2::v3;
    return file.save(TL::MPEG::File::ID3v2, TL::File::StripNone, version, TL::File::DoNotDuplicate);
}

std::optional<ReadTagsResult> readMp4(const QByteArray &nativePath) {
    MP::File file(nativePath.constData(), false);
    const auto *tag = file.tag();
    if (!file.isValid() || !tag)
        return std::nullopt;
    ReadTagsResult result;
    for (const auto &field : textFields) {
        if (tag->contains(field.mp4))
            result.tags.*(field.value) = firstText(tag->item(field.mp4).toStringList());
    }
    for (const auto &field : creditFields) {
        if (tag->contains(field.mp4))
            result.tags.*(field.value) = readCredits(tag->item(field.mp4).toStringList());
    }
    if (tag->contains("trkn"))
        result.tags.trackNumber = tag->item("trkn").toIntPair().first;
    if (tag->contains("disk"))
        result.tags.discNumber = tag->item("disk").toIntPair().first;
    if (tag->contains("cpil"))
        result.tags.compilation = tag->item("cpil").toBool();
    result.tags.genre = fromTag(tag->genre());
    result.tags.fromYouTube = hasYouTubeSource(file.properties());
    if (!result.tags.fromYouTube && tag->contains("purl")) {
        TL::PropertyMap source;
        source.insert("PURL", tag->item("purl").toStringList());
        result.tags.fromYouTube = hasYouTubeSource(source);
    }
    if (tag->contains("stik"))
        result.mp4MediaType = tag->item("stik").toByte();
    if (result.mp4MediaType == 6)
        result.tags.kind = MediaKind::MusicVideo;
    if (tag->contains("covr")) {
        for (const auto &art : tag->item("covr").toCoverArtList()) {
            result.cover = coverBytes(art.data());
            if (!result.cover.isEmpty())
                break;
        }
    }
    return result;
}

bool writeMp4(const QByteArray &nativePath, const TrackTags &tags, const QByteArray &cover,
              bool replaceCover) {
    MP::File file(nativePath.constData(), false);
    auto *tag = file.tag();
    if (!file.isValid() || file.readOnly() || !tag || tags.trackNumber > 32767 ||
        tags.discNumber > 32767)
        return false;
    for (const auto &field : textFields) {
        const auto &text = tags.*(field.value);
        if (text.isEmpty())
            tag->removeItem(field.mp4);
        else
            tag->setItem(field.mp4, MP::Item(TL::StringList(toTag(text))));
    }
    for (const auto &field : creditFields) {
        const auto &values = tags.*(field.value);
        if (values.isEmpty())
            tag->removeItem(field.mp4);
        else
            tag->setItem(field.mp4, MP::Item(writeCredits(values)));
    }
    const int total = tag->contains("trkn") ? tag->item("trkn").toIntPair().second : 0;
    tag->setItem("trkn", MP::Item(tags.trackNumber, total));
    const int discs = tag->contains("disk") ? tag->item("disk").toIntPair().second : 0;
    if (tags.discNumber || discs)
        tag->setItem("disk", MP::Item(tags.discNumber, discs));
    else
        tag->removeItem("disk");
    tag->setItem("cpil", MP::Item(tags.compilation));
    tag->setItem("stik",
                 MP::Item(static_cast<unsigned char>(tags.kind == MediaKind::Music ? 1 : 6)));
    tag->setGenre(toTag(tags.genre));
    if (!cover.isEmpty()) {
        MP::CoverArtList images;
        const auto format =
            coverFormat(cover) == CoverFormat::Png ? MP::CoverArt::PNG : MP::CoverArt::JPEG;
        images.append(MP::CoverArt(
            format, TL::ByteVector(cover.constData(), static_cast<unsigned int>(cover.size()))));
        tag->setItem("covr", MP::Item(images));
    } else if (replaceCover)
        tag->removeItem("covr");
    return file.save();
}

std::optional<ReadTagsResult> readGeneric(const QByteArray &nativePath) {
    const TL::FileRef file(nativePath.constData(), false);
    if (file.isNull() || !file.tag())
        return std::nullopt;
    ReadTagsResult result;
    readBasicTags(result.tags, *file.tag());
    const auto properties = file.file()->properties();
    result.tags.fromYouTube = hasYouTubeSource(properties);
    for (const auto &field : textFields) {
        if (properties.contains(field.property))
            result.tags.*(field.value) = firstText(properties[field.property]);
    }
    for (const auto &field : creditFields) {
        if (properties.contains(field.property))
            result.tags.*(field.value) = readCredits(properties[field.property]);
    }
    if (properties.contains("COMPILATION"))
        result.tags.compilation = firstText(properties["COMPILATION"]) == QStringLiteral("1");
    if (properties.contains("DISCNUMBER"))
        result.tags.discNumber = readDiscNumber(firstText(properties["DISCNUMBER"]));
    if (auto *flac = dynamic_cast<TL::FLAC::File *>(file.file()))
        result.cover = flacCover(*flac);
    return result;
}

} // namespace

CoverFormat coverFormat(const QByteArray &bytes) {
    if (bytes.size() <= maxCoverSize && bytes.startsWith("\xff\xd8\xff") &&
        bytes.endsWith("\xff\xd9"))
        return CoverFormat::Jpeg;
    if (bytes.size() <= maxCoverSize && bytes.size() >= 33 &&
        bytes.startsWith("\x89PNG\r\n\x1a\n") && bytes.mid(12, 4) == "IHDR" &&
        bytes.mid(bytes.size() - 8, 4) == "IEND")
        return CoverFormat::Png;
    return CoverFormat::Unknown;
}

std::optional<ReadTagsResult> readTags(const QString &path, Container container) {
    const QFileInfo info(path);
    if (path.contains(u'\0') || !info.isFile())
        return std::nullopt;
    const auto nativePath = QFile::encodeName(info.absoluteFilePath());
    if (container == Container::Unknown) {
        const auto ext = info.suffix().toLower();
        if (const auto format = musicAudioFormatForSuffix(ext))
            container = *format == MusicAudioFormat::Mp3 ? Container::Mp3 : Container::Mp4;
        else if (ext == QStringLiteral("mp4") || ext == QStringLiteral("m4v") ||
                 ext == QStringLiteral("mov"))
            container = Container::Mp4;
    }
    if (container == Container::Mp3)
        return readMp3(nativePath);
    if (container == Container::Mp4)
        return readMp4(nativePath);
    return readGeneric(nativePath);
}

static bool writeStagingTags(const QString &path, const TrackTags &tags, const QByteArray &cover,
                             bool replaceCover, bool preserveArtwork = false) {
    const QFileInfo info(path);
    if (path.contains(u'\0') || !info.isFile() || info.isSymLink() || tags.trackNumber < 0 ||
        tags.discNumber < 0 || (!cover.isEmpty() && coverFormat(cover) == CoverFormat::Unknown))
        return false;
    const auto nativePath = QFile::encodeName(info.absoluteFilePath());
    const auto ext = info.suffix().toLower();
    if (tags.kind == MediaKind::Music) {
        const auto format = musicAudioFormatForSuffix(ext);
        if (format == MusicAudioFormat::Mp3)
            return writeMp3(nativePath, tags, cover, replaceCover, preserveArtwork);
        if (format == MusicAudioFormat::AacM4a)
            return writeMp4(nativePath, tags, cover, replaceCover);
    }
    if (tags.kind == MediaKind::MusicVideo &&
        (ext == QStringLiteral("m4v") || ext == QStringLiteral("mp4")))
        return writeMp4(nativePath, applyMusicVideoRules(tags), cover, replaceCover);
    return false;
}

bool writeTags(const QString &path, const TrackTags &tags, const QByteArray &cover) {
    return writeStagingTags(path, tags, cover, false);
}

bool writeTagsReplacingCover(const QString &path, const TrackTags &tags, const QByteArray &cover) {
    return writeStagingTags(path, tags, cover, true);
}

bool writeTagsWithArtwork(const QString &path, const TrackTags &tags,
                          const ArtworkIntent &artwork) {
    if (artwork.mode == ArtworkIntent::Preserve)
        return writeStagingTags(path, tags, {}, false, true);
    if (artwork.mode == ArtworkIntent::Replace && artwork.bytes.isEmpty())
        return false;
    return writeTagsReplacingCover(
        path, tags, artwork.mode == ArtworkIntent::Replace ? artwork.bytes : QByteArray{});
}

std::optional<MediaError> writeMediaTags(const QString &path, const TrackTags &tags,
                                         const ArtworkIntent &artwork) {
    if (writeTagsWithArtwork(path, tags, artwork))
        return std::nullopt;
    return MediaError{MediaFailure::TagWriteFailed, {}};
}

bool tagsMatch(const TrackTags &actual, const TrackTags &expected) {
    for (const auto &field : textFields) {
        if (actual.*(field.value) != expected.*(field.value))
            return false;
    }
    for (const auto &field : creditFields) {
        if (actual.*(field.value) != expected.*(field.value))
            return false;
    }
    return actual.kind == expected.kind && actual.trackNumber == expected.trackNumber &&
           actual.discNumber == expected.discNumber && actual.compilation == expected.compilation &&
           actual.genre == expected.genre;
}

namespace {

constexpr std::array patchTextFields{
    std::pair{&TagPatch::title, TextField{&TrackTags::title, "TIT2", "\251nam", "TITLE"}},
    std::pair{&TagPatch::album, TextField{&TrackTags::album, "TALB", "\251alb", "ALBUM"}},
    std::pair{&TagPatch::genre, TextField{&TrackTags::genre, "TCON", "\251gen", "GENRE"}},
};
constexpr std::array patchCreditFields{&TagPatch::artists, &TagPatch::albumArtists};

QSet<QByteArray> intendedFields(const TagPatch &patch, Container container) {
    const bool mp3 = container == Container::Mp3;
    QSet<QByteArray> result;
    for (const auto &[edit, field] : patchTextFields) {
        if (patch.*edit)
            result.insert(mp3 ? field.id3 : field.mp4);
    }
    for (size_t i = 0; i < creditFields.size(); ++i) {
        if (patch.*patchCreditFields[i])
            result.insert(mp3 ? creditFields[i].id3 : creditFields[i].mp4);
    }
    if (patch.trackNumber)
        result.insert(mp3 ? "TRCK" : "trkn");
    if (patch.discNumber)
        result.insert(mp3 ? "TPOS" : "disk");
    if (patch.artwork.mode != ArtworkIntent::Preserve)
        result.insert(mp3 ? "APIC" : "covr");
    return result;
}

void setId3Number(TL::ID3v2::Tag &tag, const char *id, int value) {
    const auto previous = id3Text(tag, id);
    const auto slash = previous.indexOf(u'/');
    const auto total = slash < 0 ? QString{} : previous.mid(slash);
    setId3Text(tag, id, value || !total.isEmpty() ? QString::number(value) + total : QString{});
}

bool patchMp3(const QByteArray &path, const TagPatch &patch) {
    TL::MPEG::File file(path.constData(), false);
    if (!file.isValid() || file.readOnly() ||
        (!file.hasID3v2Tag() && (file.hasID3v1Tag() || file.hasAPETag())))
        return false;
    auto *tag = file.ID3v2Tag(true);
    for (const auto &[edit, field] : patchTextFields) {
        if (const auto &value = patch.*edit)
            setId3Text(*tag, field.id3, *value);
    }
    for (size_t i = 0; i < creditFields.size(); ++i) {
        if (const auto &values = patch.*patchCreditFields[i]) {
            const auto id = creditFields[i].id3;
            tag->removeFrames(id);
            if (!values->isEmpty()) {
                auto *frame = new TL::ID3v2::TextIdentificationFrame(id, TL::String::UTF16);
                frame->setText(writeCredits(*values));
                tag->addFrame(frame);
            }
        }
    }
    if (patch.trackNumber)
        setId3Number(*tag, "TRCK", *patch.trackNumber);
    if (patch.discNumber)
        setId3Number(*tag, "TPOS", *patch.discNumber);
    if (patch.artwork.mode != ArtworkIntent::Preserve) {
        tag->removeFrames("APIC");
        if (patch.artwork.mode == ArtworkIntent::Replace)
            setId3Cover(*tag, patch.artwork.bytes);
    }
    const auto version = tag->header()->majorVersion() == 3 ? TL::ID3v2::v3 : TL::ID3v2::v4;
    return file.save(TL::MPEG::File::ID3v2, TL::File::StripNone, version, TL::File::DoNotDuplicate);
}

void setMp4List(MP::Tag &tag, const char *id, const QStringList &values) {
    if (values.isEmpty())
        tag.removeItem(id);
    else
        tag.setItem(id, MP::Item(writeCredits(values)));
}

void setMp4Number(MP::Tag &tag, const char *id, int value) {
    const auto total = tag.contains(id) ? tag.item(id).toIntPair().second : 0;
    if (value || total)
        tag.setItem(id, MP::Item(value, total));
    else
        tag.removeItem(id);
}

bool patchMp4(const QByteArray &path, const TagPatch &patch) {
    MP::File file(path.constData(), false);
    auto *tag = file.tag();
    if (!file.isValid() || file.readOnly() || !tag)
        return false;
    for (const auto &[edit, field] : patchTextFields) {
        if (const auto &value = patch.*edit)
            setMp4List(*tag, field.mp4, singleCredit(*value));
    }
    for (size_t i = 0; i < creditFields.size(); ++i) {
        if (const auto &values = patch.*patchCreditFields[i])
            setMp4List(*tag, creditFields[i].mp4, *values);
    }
    if (patch.trackNumber)
        setMp4Number(*tag, "trkn", *patch.trackNumber);
    if (patch.discNumber)
        setMp4Number(*tag, "disk", *patch.discNumber);
    if (patch.artwork.mode == ArtworkIntent::Remove)
        tag->removeItem("covr");
    else if (patch.artwork.mode == ArtworkIntent::Replace) {
        const auto &bytes = patch.artwork.bytes;
        const auto format =
            coverFormat(bytes) == CoverFormat::Png ? MP::CoverArt::PNG : MP::CoverArt::JPEG;
        MP::CoverArtList images;
        images.append(MP::CoverArt(format, TL::ByteVector(bytes.data(), unsigned(bytes.size()))));
        tag->setItem("covr", MP::Item(images));
    }
    return file.save();
}

bool patchMatches(const ReadTagsResult &read, const TagPatch &patch) {
    for (const auto &[edit, field] : patchTextFields) {
        if ((patch.*edit) && read.tags.*field.value != *(patch.*edit))
            return false;
    }
    for (size_t i = 0; i < creditFields.size(); ++i) {
        const auto &values = patch.*patchCreditFields[i];
        if (values && read.tags.*(creditFields[i].value) != *values)
            return false;
    }
    return (!patch.trackNumber || read.tags.trackNumber == *patch.trackNumber) &&
           (!patch.discNumber || read.tags.discNumber == *patch.discNumber) &&
           (patch.artwork.mode == ArtworkIntent::Preserve || read.cover == patch.artwork.bytes);
}

bool copyToTemporary(const QString &source, QTemporaryFile &temp) {
    if (!temp.open() || !copyFile(source, temp))
        return false;
    temp.close();
    return true;
}
} // namespace

Container patchableTagContainer(const QString &path) {
    const auto suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QStringLiteral("mp3"))
        return Container::Mp3;
    if (suffix == QStringLiteral("m4a") || suffix == QStringLiteral("mp4") ||
        suffix == QStringLiteral("m4v"))
        return Container::Mp4;
    return Container::Unknown;
}

std::optional<MediaError> patchMediaTags(const QString &path, const QByteArray &expectedHash,
                                         const TagPatch &patch,
                                         const std::function<bool()> &beforePublish) {
    const auto container = patchableTagContainer(path);
    if (container == Container::Unknown)
        return MediaError{MediaFailure::UnsupportedContainer, {}};
    const auto validNumber = [container](const std::optional<int> &value) {
        return !value || (*value >= 0 && (container == Container::Mp3 || *value <= 32767));
    };
    if (!validNumber(patch.trackNumber) || !validNumber(patch.discNumber) ||
        (patch.artwork.mode == ArtworkIntent::Replace &&
         coverFormat(patch.artwork.bytes) == CoverFormat::Unknown))
        return MediaError{MediaFailure::MetadataNotPreservable, {}};
    const QFileInfo info(path);
    if (!info.isAbsolute() || info.isSymLink() || !info.isWritable() || path.contains(u'\0'))
        return MediaError{MediaFailure::Io, {}};
    const OpenMediaGeneration original(path, true);
    const auto source = original.descriptorPath();
    if (!original.identity || expectedHash.isEmpty() || sha256File(source) != expectedHash)
        return MediaError{MediaFailure::VerifyFailed, {}};
    const auto intended = intendedFields(patch, container);
    if (intended.isEmpty())
        return std::nullopt;
    QTemporaryFile temp(info.absoluteDir().filePath(QStringLiteral(".iput-edit-XXXXXX")));
    if (!copyToTemporary(source, temp))
        return MediaError{MediaFailure::Io, {}};
    const auto native = QFile::encodeName(temp.fileName());
    const bool written =
        container == Container::Mp3 ? patchMp3(native, patch) : patchMp4(native, patch);
    if (!written)
        return MediaError{MediaFailure::MetadataNotPreservable, {}};
    QFile pending(temp.fileName());
    if (!pending.open(QIODevice::ReadOnly) || !pending.setPermissions(info.permissions()) ||
        ::fsync(pending.handle()) != 0)
        return MediaError{MediaFailure::Io, {}};
    // Durability point: release the queued cache of the copy with it.
    WritebackQueue::shared().flush();
    const OpenMediaGeneration verifiedCopy(temp.fileName(), true);
    if (!verifiedCopy.identity)
        return MediaError{MediaFailure::VerifyFailed, {}};
    const auto pendingSource = verifiedCopy.descriptorPath();
    const auto read = readTags(pendingSource, container);
    if (!read || !patchMatches(*read, patch) ||
        !preservationDiff(source, pendingSource, container, intended))
        return MediaError{MediaFailure::MetadataNotPreservable, {}};
    if (!original.unchanged() || !verifiedCopy.unchanged())
        return MediaError{MediaFailure::VerifyFailed, {}};
    if (beforePublish && !beforePublish())
        return MediaError{MediaFailure::Cancelled, {}};
    if (!exchangeFiles(temp.fileName(), path))
        return MediaError{MediaFailure::Io, {}};
    if (sha256File(source) != expectedHash || !original.matchesMovedPath(temp.fileName()) ||
        !verifiedCopy.matchesMovedPath(path)) {
        // Exchange keeps the displaced file intact. Never delete it when it
        // cannot be returned without displacing an unrelated replacement.
        if (!verifiedCopy.matchesMovedPath(path) || !exchangeFiles(temp.fileName(), path)) {
            temp.setAutoRemove(false);
            return MediaError{MediaFailure::VerifyFailed, {}, temp.fileName()};
        }
        return MediaError{MediaFailure::VerifyFailed, {}};
    }
    return std::nullopt;
}

} // namespace iput::core
