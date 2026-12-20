// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/tag_preservation.h"
#include "io/one-pass-io.h"
#include "media/mp4_boxes.h"

#include <QCryptographicHash>
#include <QFile>
#include <QMap>
#include <QtEndian>
#include <algorithm>

namespace iput::core {
namespace {

struct Inventory {
    QMap<QPair<QByteArray, QByteArray>, qsizetype> metadata;
    QList<QByteArray> media;
    QMap<QByteArray, QList<QPair<qsizetype, quint64>>> chunks;
    QByteArray id3Version;
    bool mp4Meta = false;
    QList<QByteArray> scaffold;
    bool operator==(const Inventory &) const = default;
};

using MediaRanges = QList<QPair<qint64, qint64>>;

std::optional<MediaRanges> mp4MediaRanges(QFile &file) {
    MediaRanges result;
    for (qint64 start = 0; start < file.size();) {
        const auto box = readMp4Box(file, start, file.size());
        if (!box || box->type == "moof")
            return std::nullopt;
        if (box->type == "mdat")
            result.append({box->payload, box->end});
        start = box->end;
    }
    return result;
}

bool appendChunkOffsets(QByteArrayView bytes, qint64 width, const MediaRanges &media,
                        QList<QPair<qsizetype, quint64>> &chunks) {
    for (qsizetype pos = 0; pos < bytes.size(); pos += width) {
        const auto *entry = bytes.data() + pos;
        const quint64 offset =
            width == 8 ? qFromBigEndian<quint64>(entry) : qFromBigEndian<quint32>(entry);
        qsizetype index = 0;
        while (index < media.size() &&
               !(offset >= quint64(media[index].first) && offset < quint64(media[index].second)))
            ++index;
        if (index == media.size())
            return false;
        // Together with the unchanged sample tables and the ordered mdat hashes,
        // this normalized address identifies the exact bytes of each chunk.
        chunks.append({index, offset - quint64(media[index].first)});
    }
    return true;
}

bool recordChunks(QFile &file, const Mp4Box &box, const QByteArray &track, const MediaRanges &media,
                  Inventory &inventory) {
    if (inventory.chunks.contains(track) || box.end - box.payload < 8 || !file.seek(box.payload))
        return false;
    const auto header = file.read(8);
    const qint64 width = box.type == "co64" ? 8 : 4;
    const auto length = box.end - box.payload - 8;
    if (header.size() != 8 || header.first(4) != QByteArray(4, '\0') || length % width != 0 ||
        qFromBigEndian<quint32>(header.constData() + 4) != length / width)
        return false;
    auto &chunks = inventory.chunks[track];
    const auto consume = [&](QByteArrayView bytes) {
        return appendChunkOffsets(bytes, width, media, chunks);
    };
    return streamRange(file.handle(), box.payload + 8, length, consume);
}

QByteArray hashRange(QFile &file, qint64 start, qint64 end) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    const auto consume = [&](QByteArrayView data) {
        hash.addData(data);
        return true;
    };
    if (end < start || !streamRange(file.handle(), start, end - start, consume))
        return {};
    return hash.result();
}

bool record(Inventory &inventory, QFile &file, const QByteArray &id, qint64 start, qint64 end) {
    const auto hash = hashRange(file, start, end);
    if (hash.isEmpty())
        return false;
    ++inventory.metadata[{id, hash}];
    return true;
}

enum class BoxLevel { Root, Movie, UserData, Meta, Items, Track, Media, MediaInfo, SampleTable };

bool inventoryMp4(QFile &file, qint64 start, qint64 end, BoxLevel level, Inventory &result,
                  const QSet<QByteArray> &intendedFields, const MediaRanges &media,
                  const QByteArray &scope = {}) {
    bool containerSeen = false;
    int track = 0;
    while (start < end) {
        const auto box = readMp4Box(file, start, end);
        if (!box)
            return false;
        const auto &[type, payload, next] = *box;
        std::optional<BoxLevel> child;
        if (level == BoxLevel::Root && type == "moov")
            child = BoxLevel::Movie;
        else if (level == BoxLevel::Movie && type == "udta")
            child = BoxLevel::UserData;
        else if (level == BoxLevel::UserData && type == "meta")
            child = BoxLevel::Meta;
        else if (level == BoxLevel::Meta && type == "ilst")
            child = BoxLevel::Items;
        else if (level == BoxLevel::Movie && type == "trak")
            child = BoxLevel::Track;
        else if (level == BoxLevel::Track && type == "mdia")
            child = BoxLevel::Media;
        else if (level == BoxLevel::Media && type == "minf")
            child = BoxLevel::MediaInfo;
        else if (level == BoxLevel::MediaInfo && type == "stbl")
            child = BoxLevel::SampleTable;
        if (child) {
            if (*child != BoxLevel::Track && containerSeen)
                return false; // An ambiguous path is not safe to patch.
            if (*child != BoxLevel::Track)
                containerSeen = true;
            const auto childScope =
                *child == BoxLevel::Track ? QByteArray::number(++track) + ':' : scope;
            const auto skip = type == "meta" ? 4 : 0; // FullBox version and flags.
            if (skip) {
                if (next - payload < skip || !file.seek(payload))
                    return false;
                const auto flags = file.read(skip);
                if (flags.size() != skip)
                    return false;
                result.mp4Meta = true;
                result.scaffold.append(flags);
            }
            if (!inventoryMp4(file, payload + skip, next, *child, result, intendedFields, media,
                              childScope))
                return false;
        } else if (level == BoxLevel::Root && type == "mdat") {
            const auto hash = hashRange(file, payload, next);
            if (hash.isEmpty())
                return false;
            result.media.append(hash);
        } else if (level == BoxLevel::SampleTable && (type == "stco" || type == "co64")) {
            if (!recordChunks(file, *box, scope, media, result))
                return false;
        } else if (level == BoxLevel::Meta && type == "hdlr") {
            const auto hash = hashRange(file, payload, next);
            if (hash.isEmpty())
                return false;
            result.scaffold.append(hash);
        } else if ((level != BoxLevel::Items || !intendedFields.contains(type)) &&
                   !((level == BoxLevel::Root || level == BoxLevel::Meta) && type == "free")) {
            const auto id = scope + QByteArray(1, static_cast<char>(level)) + type;
            if (!record(result, file, id, payload, next))
                return false;
        }
        start = next;
    }
    return level != BoxLevel::Root || (containerSeen && !result.media.isEmpty());
}

std::optional<quint32> syncSafe(const QByteArray &bytes) {
    quint32 result = 0;
    for (const unsigned char byte : bytes) {
        if (byte & 0x80)
            return std::nullopt;
        result = (result << 7) | byte;
    }
    return result;
}

bool id3FrameId(const QByteArray &id) {
    for (const auto c : id) {
        if (!(c >= 'A' && c <= 'Z') && !(c >= '0' && c <= '9'))
            return false;
    }
    return true;
}

bool paddingChunk(QByteArrayView bytes) {
    return std::ranges::all_of(bytes, [](char byte) { return byte == '\0'; });
}

bool id3Padding(QFile &file, qint64 start, qint64 end) {
    return streamRange(file.handle(), start, end - start, paddingChunk);
}

bool inventoryMp3(QFile &file, Inventory &result, const QSet<QByteArray> &intendedFields) {
    const auto header = file.read(10);
    qint64 media = 0;
    if (header.startsWith("ID3")) {
        // Other versions or extended/unsynchronized tags require a different parser.
        if (header.size() != 10 || (header[3] != 3 && header[3] != 4) || header[5] != '\0')
            return false;
        result.id3Version = header.mid(3, 2);
        const auto size = syncSafe(header.mid(6, 4));
        if (!size || *size > file.size() - 10)
            return false;
        media = 10 + *size;
        for (qint64 start = 10; start < media;) {
            if (!file.seek(start))
                return false;
            const auto frame = file.read(qMin<qint64>(media - start, 10));
            if (frame.startsWith('\0')) {
                if (!id3Padding(file, start, media))
                    return false;
                break;
            }
            const auto id = frame.left(4);
            if (frame.size() != 10 || !id3FrameId(id))
                return false;
            const auto length = header[3] == 4 ? syncSafe(frame.mid(4, 4))
                                               : qFromBigEndian<quint32>(frame.constData() + 4);
            if (!length || *length > media - start - 10)
                return false;
            const auto next = start + 10 + *length;
            // Include the frame flags. Dropping a flag can change payload interpretation.
            if (!intendedFields.contains(id) && !record(result, file, id, start + 8, next))
                return false;
            start = next;
        }
    }
    // The MPEG stream plus any appended legacy tags are unchanged as one range.
    const auto hash = hashRange(file, media, file.size());
    if (hash.isEmpty() || media >= file.size())
        return false;
    result.media.append(hash);
    return true;
}

std::optional<Inventory> inventory(const QString &path, Container container,
                                   const QSet<QByteArray> &intendedFields) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    Inventory result;
    if (container == Container::Mp4) {
        const auto ranges = mp4MediaRanges(file);
        if (ranges &&
            inventoryMp4(file, 0, file.size(), BoxLevel::Root, result, intendedFields, *ranges))
            return result;
    }
    if (container == Container::Mp3 && inventoryMp3(file, result, intendedFields))
        return result;
    return std::nullopt;
}
} // namespace

bool preservationDiff(const QString &original, const QString &edited, Container container,
                      const QSet<QByteArray> &intendedFields) {
    const auto before = inventory(original, container, intendedFields);
    auto after = inventory(edited, container, intendedFields);
    if (!before || !after)
        return false;
    if (before->id3Version.isEmpty())
        after->id3Version.clear(); // Adding a first tag has no source frames to reinterpret.
    if (!before->mp4Meta && after->mp4Meta) {
        const auto handler = QByteArray(8, '\0') + "mdirappl" + QByteArray(9, '\0');
        const QList<QByteArray> scaffold{
            QByteArray(4, '\0'), QCryptographicHash::hash(handler, QCryptographicHash::Sha256)};
        if (after->scaffold != scaffold)
            return false;
        after->mp4Meta = false;
        after->scaffold.clear();
    }
    return before == after;
}

} // namespace iput::core
