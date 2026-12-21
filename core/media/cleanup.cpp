// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/cleanup.h"
#include "media/music_video.h"
#include "media/tag_writer.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSize>
#include <algorithm>

namespace iput::core {
using namespace Qt::StringLiterals;

namespace {
constexpr auto insensitive = QRegularExpression::CaseInsensitiveOption;
constexpr auto unicode = QRegularExpression::UseUnicodePropertiesOption;

QString normalizeShouting(QString title) {
    // Qualifiers describe versions and credits, not the display casing of the song name.
    const auto boundary = title.indexOf(u'(');
    auto main = title.left(boundary < 0 ? title.size() : boundary);
    qsizetype upper = 0;
    qsizetype cased = 0;
    for (const auto cp : main.toUcs4()) {
        if (QChar::isUpper(cp)) {
            ++upper;
            ++cased;
        } else if (QChar::isLower(cp)) {
            ++cased;
        }
    }
    if (main.trimmed().size() < 6 || cased == 0 || upper * 10 <= cased * 7)
        return title;

    static const QRegularExpression words(u"\\p{L}+(?:['\\x{2019}]\\p{L}+)*"_s);
    static const QStringList acronyms{
        u"\u0414\u0414\u0422"_s, u"ZAZ"_s, u"HD"_s, u"DJ"_s, u"MC"_s, u"I"_s};
    auto matches = words.globalMatch(main);
    QString result;
    qsizetype offset = 0;
    bool first = true;
    while (matches.hasNext()) {
        const auto word = matches.next();
        auto text = word.captured();
        result += main.mid(offset, word.capturedStart() - offset);
        if (!acronyms.contains(text)) {
            text = text.toLower();
            if (first)
                text.replace(0, 1, text.left(1).toUpper());
        }
        result += text;
        offset = word.capturedEnd();
        first = false;
    }
    return result + title.mid(offset);
}

bool pairedQuotes(QStringView text) {
    if (text.size() < 2)
        return false;
    const auto first = text.front();
    const auto last = text.back();
    return ((first == u'"' || first == u'\'') && first == last) ||
           (first == u'\u201C' && last == u'\u201D') || (first == u'\u00AB' && last == u'\u00BB');
}

void trimTitleEdges(QString &text) {
    static const QRegularExpression trailing(u"(?:[.!]{3,}|\\.+| +[-|]) *$"_s);
    QString previous;
    do {
        previous = text;
        text = text.remove(trailing).trimmed();
        if (pairedQuotes(text))
            text = text.mid(1, text.size() - 2).trimmed();
    } while (text != previous);
}

QSize baselineJpegSize(const QByteArray &bytes) {
    if (coverFormat(bytes) != CoverFormat::Jpeg)
        return {};
    const auto byte = [&bytes](qsizetype i) { return static_cast<unsigned char>(bytes[i]); };
    const auto word = [&byte](qsizetype i) { return (byte(i) << 8) | byte(i + 1); };
    QSize dimensions;
    for (qsizetype pos = 2; pos + 3 < bytes.size();) {
        if (byte(pos++) != 0xff)
            return {};
        while (pos < bytes.size() && byte(pos) == 0xff)
            ++pos;
        if (pos + 2 >= bytes.size())
            return {};
        const auto marker = byte(pos++);
        const auto length = word(pos);
        if (length < 2 || pos + length > bytes.size() - 2)
            return {};
        if (marker == 0xc0 && length >= 11 && byte(pos + 2) == 8)
            dimensions = QSize(word(pos + 5), word(pos + 3));
        else if (marker == 0xda)
            return dimensions;
        pos += length;
    }
    return {};
}
} // namespace

QString stripTransportChars(QString text) {
    static const QRegularExpression invisible(
        u"[\\p{Co}\\p{Cf}\\x{034F}\\x{180B}-\\x{180D}\\x{FE00}-\\x{FE0F}"
        u"\\x{E0100}-\\x{E01EF}]"_s);
    return text.remove(invisible)
        .replace(u'\uFF02', u'"')
        .replace(u'\uFF07', u'\'')
        .replace(u'\uFF1A', u':')
        .simplified();
}

bool isYouTubeVideoId(QStringView stem) {
    static const QRegularExpression id(u"\\A[A-Za-z0-9_-]{11}\\z"_s);
    return id.matchView(stem).hasMatch();
}

TrackTags parseMetadataFromFilename(const QString &fileName, MediaKind kind) {
    auto stem = stripTransportChars(QFileInfo(fileName).completeBaseName());
    TrackTags tags;
    tags.kind = kind;
    if (isYouTubeVideoId(stem))
        return tags;
    static const QRegularExpression numbered(u"^([0-9]{1,3})(?: *- +|\\. +| +)(.+)$"_s);
    static const QRegularExpression credited(u"^([^()]+?)(?: +- +|\\. +)(.+)$"_s);
    const auto track = numbered.match(stem);
    if (track.hasMatch()) {
        tags.trackNumber = track.captured(1).toInt();
        stem = track.captured(2);
    }
    const auto pair = credited.match(stem);
    if (pair.hasMatch()) {
        tags.artists = singleCredit(pair.captured(1).trimmed());
        stem = pair.captured(2).trimmed();
    }
    if (stem != u"_" && !isYouTubeVideoId(stem))
        tags.title = stem;
    return tags;
}

QString cleanArtist(const QString &rawArtist, const ArtistAliases &aliases, QStringList *warnings) {
    auto artist = stripTransportChars(rawArtist);
    const auto key = artist.toCaseFolded();
    if (const auto match = aliases.constFind(key); match != aliases.cend()) {
        artist = stripTransportChars(*match);
    } else if (!key.isEmpty()) {
        for (auto it = aliases.cbegin(); it != aliases.cend(); ++it) {
            if (stripTransportChars(it.key()).toCaseFolded() == key) {
                artist = stripTransportChars(it.value());
                break;
            }
        }
    }
    static const QRegularExpression uploader(
        u"^UC[A-Za-z0-9_-]{22}$|(?:^| )@[\\p{L}\\p{N}_.-]+|\\x{3010}\\x{516C}\\x{5F0F}\\x{3011}"
        u"|(?:^| )(?:TV|\\x{0422}\\x{0412})$|[\\x{1F000}-\\x{1FAFF}\\x{2600}-\\x{27BF}]"_s,
        insensitive);
    if (warnings && uploader.match(artist).hasMatch())
        warnings->append(u"Artist looks like a channel or uploader"_s);
    return artist;
}

QString cleanTitle(const QString &rawTitle, const QString &artist) {
    auto title = stripTransportChars(rawTitle);
    // Download suffixes are transport metadata, not a version or performance qualifier.
    static const QRegularExpression downloadId(u" +\\[[A-Za-z0-9_-]{11}\\]$"_s);
    title.remove(downloadId);
    static const QRegularExpression clutter(
        u"(?<![\\p{L}\\p{N}])#[\\p{L}\\p{N}_]+"
        u"|[\\[(] *(?:4K|Official (?:Music )?Video) *[\\])]"
        u"|(?<![\\p{L}\\p{N}])(?:4K(?:-[0-9]+FPS)?|HD720p|1080p|720p)(?![\\p{L}\\p{N}])"
        u"| *- *on +(?:Deezer(?:/iTunes)?|iTunes)\\b"_s,
        insensitive | unicode);
    static const QRegularExpression leadingHandle(u"^@[\\p{L}\\p{N}_.-]+(?: +|$)"_s);
    // Do not strip handle, resolution or hashtag text from a distinguishing qualifier.
    static const QRegularExpression qualifier(
        u"\\((?:cover|live|french version|\\x{043D}\\x{0430} +\\x{044F}\\x{043F}\\x{043E}\\x{043D}"
        u"\\x{0441}\\x{043A}\\x{043E}\\x{043C}|feat\\.|contest edit|extended)[^)]*\\)"_s,
        insensitive);
    QString cleaned;
    qsizetype offset = 0;
    for (const auto &match : qualifier.globalMatch(title)) {
        cleaned += title.mid(offset, match.capturedStart() - offset).remove(clutter);
        cleaned += match.captured();
        offset = match.capturedEnd();
    }
    cleaned += title.mid(offset).remove(clutter);
    cleaned = cleaned.simplified();
    trimTitleEdges(cleaned);
    if (!artist.isEmpty()) {
        for (const auto &separator : {u" - "_s, u" -- "_s, u". "_s}) {
            if (const auto prefix = artist + separator;
                cleaned.startsWith(prefix, Qt::CaseInsensitive)) {
                cleaned.remove(0, prefix.size());
                break;
            }
        }
    }
    cleaned.remove(leadingHandle);
    trimTitleEdges(cleaned);
    return isYouTubeVideoId(cleaned) ? QString() : normalizeShouting(cleaned);
}

bool isYouTubeCategoryGenre(QStringView genre, bool fromYouTube) {
    const auto key = genre.trimmed().toString().toCaseFolded();
    static const QStringList categories{u"autos & vehicles"_s, u"people & blogs"_s,
                                        u"news & politics"_s, u"nonprofits & activism"_s,
                                        u"entertainment"_s};
    return categories.contains(key) || (fromYouTube && key == u"music");
}

static QStringList cleanCredits(const QStringList &credits, const ArtistAliases &aliases,
                                QStringList *warnings = nullptr) {
    QStringList result;
    for (const auto &credit : credits) {
        const auto cleaned = cleanArtist(credit, aliases, warnings);
        if (!cleaned.isEmpty())
            result.append(cleaned);
    }
    return result;
}

CleanupProposal cleanTrackTags(const CleanupInput &input, CleanupSurface surface,
                               std::optional<bool> hasUsableCover) {
    CleanupProposal result;
    auto &tags = result.tags;
    tags = input.tags;
    const auto fallback = parseMetadataFromFilename(input.fileName, tags.kind);
    const auto rawArtists =
        std::all_of(tags.artists.cbegin(), tags.artists.cend(),
                    [](const auto &name) { return stripTransportChars(name).isEmpty(); })
            ? fallback.artists
            : tags.artists;
    tags.artists = cleanCredits(rawArtists, input.artistAliases, &result.warnings);
    tags.title = cleanTitle(cleanTitle(tags.title, stripTransportChars(joinCredits(rawArtists))),
                            tags.artist());
    if (tags.title.isEmpty())
        tags.title = cleanTitle(fallback.title, tags.artist());
    if (!tags.trackNumber)
        tags.trackNumber = fallback.trackNumber;
    tags.album = stripTransportChars(tags.album);
    tags.albumArtists = cleanCredits(tags.albumArtists, input.artistAliases);
    tags.genre = stripTransportChars(tags.genre);
    if (isYouTubeCategoryGenre(tags.genre, tags.fromYouTube))
        tags.genre.clear();
    if (surface == CleanupSurface::Staging) {
        tags.sortArtist.clear();
        tags.sortTitle.clear();
        tags.sortAlbum.clear();
        tags.sortAlbumArtist.clear();
        if (tags.kind == MediaKind::MusicVideo)
            tags = applyMusicVideoRules(tags);
    }

    static const QMap<QString, QString TrackTags::*> textFields{
        {u"title"_s, &TrackTags::title},
        {u"album"_s, &TrackTags::album},
        {u"genre"_s, &TrackTags::genre},
        {u"sortArtist"_s, &TrackTags::sortArtist},
        {u"sortTitle"_s, &TrackTags::sortTitle},
        {u"sortAlbum"_s, &TrackTags::sortAlbum},
        {u"sortAlbumArtist"_s, &TrackTags::sortAlbumArtist}};
    for (auto it = textFields.cbegin(); it != textFields.cend(); ++it) {
        if (tags.*it.value() != input.tags.*it.value())
            result.changedFields.append(it.key());
    }
    if (tags.artists != input.tags.artists)
        result.changedFields.append(u"artist"_s);
    if (tags.albumArtists != input.tags.albumArtists)
        result.changedFields.append(u"albumArtist"_s);
    if (tags.trackNumber != input.tags.trackNumber)
        result.changedFields.append(u"trackNumber"_s);
    if (tags.compilation != input.tags.compilation)
        result.changedFields.append(u"compilation"_s);
    if (surface == CleanupSurface::Staging && isDummyCoverHash(input.cover)) {
        result.changedFields.append(u"cover"_s);
        result.warnings.append(u"Placeholder cover removed"_s);
    } else {
        result.cover = input.cover;
    }

    QStringList reasons;
    if (tags.title.isEmpty())
        result.infoIssues.append(InfoIssue::Title);
    if (tags.artists.isEmpty())
        result.infoIssues.append(InfoIssue::Artist);
    if (tags.title.isEmpty() && tags.artists.isEmpty())
        reasons.append(u"Missing artist and title"_s);
    else if (tags.title.isEmpty())
        reasons.append(u"Missing title"_s);
    else if (tags.artists.isEmpty())
        reasons.append(u"Missing artist"_s);
    for (const auto &warning : std::as_const(result.warnings)) {
        if (warning != u"Placeholder cover removed") {
            reasons.append(warning);
            result.infoIssues.append(InfoIssue::SuspiciousArtist);
        }
    }
    if (!hasUsableCover.value_or(coverFormat(result.cover) != CoverFormat::Unknown)) {
        reasons.append(u"Missing cover art"_s);
        result.infoIssues.append(InfoIssue::Cover);
    }
    result.needsInfo = !reasons.isEmpty();
    result.needsInfoReason = reasons.join(u"; "_s);
    return result;
}

CleanupProposal DeterministicCleanup::propose(const CleanupInput &input) const {
    return cleanTrackTags(input);
}

bool isDummyCoverDigest(QByteArrayView sha256) {
    // The provisioning reference records the first 64 bits of each digest.
    if (sha256.size() != 32)
        return false;
    const auto digest = sha256.first(8).toByteArray().toHex();
    return digest == "20d9c367d364be26" || digest == "9b2351a1cf77d82a";
}

bool isDummyCoverHash(QByteArrayView bytes) {
    return !bytes.empty() &&
           isDummyCoverDigest(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));
}

QByteArray normalizeCoverArt(const QByteArray &bytes, int maxDim, const QString &workDir) {
    std::optional<MediaError> error;
    return normalizeCoverArtWithProcess(bytes, maxDim, workDir, {}, workDir, error);
}

QByteArray normalizeCoverArtWithProcess(const QByteArray &bytes, int maxDim, const QString &workDir,
                                        const MediaProcess &media, const QString &source,
                                        std::optional<MediaError> &error) {
    error.reset();
    const auto format = coverFormat(bytes);
    if (maxDim <= 0 || format == CoverFormat::Unknown || isDummyCoverHash(bytes)) {
        error = MediaError{MediaFailure::ArtworkFailed, {}};
        return {};
    }
    const auto size = baselineJpegSize(bytes);
    if (!size.isEmpty() && size.width() == size.height() && size.width() <= maxDim)
        return bytes;
    const QFileInfo directory(workDir);
    if (!directory.isAbsolute() || !directory.isDir()) {
        error = MediaError{MediaFailure::Io, {}};
        return {};
    }

    const auto filter = u"crop=w='min(iw,ih)':h=ow:exact=1,"
                        u"scale=w='min(%1,iw)':h=ow,setsar=1"_s.arg(maxDim);
    const ProcessRequest request{.tool = u"ffmpeg"_s,
                                 .step = u"artwork normalization"_s,
                                 .file = source,
                                 .args = {u"-nostdin"_s,
                                          u"-v"_s,
                                          u"error"_s,
                                          u"-xerror"_s,
                                          u"-f"_s,
                                          u"image2pipe"_s,
                                          u"-c:v"_s,
                                          format == CoverFormat::Jpeg ? u"mjpeg"_s : u"png"_s,
                                          u"-i"_s,
                                          u"pipe:0"_s,
                                          u"-vf"_s,
                                          filter,
                                          u"-frames:v"_s,
                                          u"1"_s,
                                          u"-map_metadata"_s,
                                          u"-1"_s,
                                          u"-c:v"_s,
                                          u"mjpeg"_s,
                                          u"-threads:v"_s,
                                          u"1"_s,
                                          u"-q:v"_s,
                                          u"2"_s,
                                          u"-f"_s,
                                          u"image2pipe"_s,
                                          u"pipe:1"_s},
                                 .out = ProcessOutput::collect(),
                                 .input = bytes,
                                 .workingDirectory = workDir};
    const auto result = media.run(request);
    if (!result.ok()) {
        error = processFailure(result, request, MediaFailure::ArtworkFailed);
        media.logFailure(source, *error);
        return {};
    }
    const auto &jpeg = result.out;
    const auto output = baselineJpegSize(jpeg);
    if (!output.isEmpty() && output.width() == output.height() && output.width() <= maxDim)
        return jpeg;
    error = MediaError{MediaFailure::OutputInvalid, {}};
    return {};
}

} // namespace iput::core
