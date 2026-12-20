// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/tag_preservation.h"
#include "media/mp4_boxes.h"

#include <QCryptographicHash>
#include <QFile>
#include <QMap>
#include <QtEndian>

namespace iput::core {
namespace {

struct Inventory {
    QMap<QPair<QByteArray, QByteArray>, qsizetype> metadata;
    QList<QByteArray> media;
    bool operator==(const Inventory &) const = default;
};

QByteArray hashRange(QFile &file, qint64 start, qint64 end) {
    if (end < start || !file.seek(start))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    while (start < end) {
        const auto data = file.read(qMin<qint64>(end - start, 128 * 1024));
        if (data.isEmpty())
            return {};
        hash.addData(data);
        start += data.size();
    }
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
                  const QSet<QByteArray> &intendedFields, const QByteArray &scope = {}) {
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
            if (next - payload < skip ||
                (skip && !record(result, file, "meta flags", payload, payload + skip)) ||
                !inventoryMp4(file, payload + skip, next, *child, result, intendedFields,
                              childScope))
                return false;
        } else if (level == BoxLevel::Root && type == "mdat") {
            const auto hash = hashRange(file, payload, next);
            if (hash.isEmpty())
                return false;
            result.media.append(hash);
        } else if ((level != BoxLevel::Items || !intendedFields.contains(type)) &&
                   !((level == BoxLevel::Root || level == BoxLevel::Meta) && type == "free") &&
                   !(level == BoxLevel::SampleTable && (type == "stco" || type == "co64"))) {
            // Chunk offsets can move when TagLib grows metadata. Other track boxes,
            // including chapter references and sample descriptions, cannot change.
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

bool id3Padding(QFile &file, qint64 start, qint64 end) {
    if (!file.seek(start))
        return false;
    while (start < end) {
        const auto bytes = file.read(qMin<qint64>(end - start, 4096));
        if (bytes.isEmpty() || bytes.count('\0') != bytes.size())
            return false;
        start += bytes.size();
    }
    return true;
}

bool inventoryMp3(QFile &file, Inventory &result, const QSet<QByteArray> &intendedFields) {
    const auto header = file.read(10);
    qint64 media = 0;
    if (header.startsWith("ID3")) {
        // Other versions or extended/unsynchronized tags require a different parser.
        if (header.size() != 10 || (header[3] != 3 && header[3] != 4) || header[5] != '\0')
            return false;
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
    if (container == Container::Mp4 &&
        inventoryMp4(file, 0, file.size(), BoxLevel::Root, result, intendedFields))
        return result;
    if (container == Container::Mp3 && inventoryMp3(file, result, intendedFields))
        return result;
    return std::nullopt;
}
} // namespace

bool preservationDiff(const QString &original, const QString &edited, Container container,
                      const QSet<QByteArray> &intendedFields) {
    const auto before = inventory(original, container, intendedFields);
    return before && inventory(edited, container, intendedFields) == before;
}

} // namespace iput::core
