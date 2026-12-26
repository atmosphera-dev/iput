// SPDX-License-Identifier: GPL-3.0-or-later
#include "ffmpeg_fixture.h"
#include "files/trash.h"
#include "media/music_video.h"
#include "media/artwork.h"
#include "media/device_admission.h"
#include "media/conversion_cache.h"
#include "media/mp4_boxes.h"
#include "media/probe.h"
#include "media/tag_preservation.h"
#include "media/tag_writer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>
#include <QtEndian>
#include <limits>
#include <sys/wait.h>
#include <taglib/attachedpictureframe.h>
#include <taglib/flacfile.h>
#include <taglib/flacpicture.h>
#include <taglib/id3v2tag.h>
#include <taglib/mp4file.h>
#include <taglib/mp4tag.h>
#include <taglib/mpegfile.h>

using namespace iput::core;
using namespace Qt::StringLiterals;

namespace {

bool imageFixture(const QString &path, QByteArray &error) {
    return iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=red:s=32x32"_s, u"-frames:v"_s,
                               u"1"_s, u"-threads:v"_s, u"1"_s, u"-update"_s, u"1"_s, path},
                              error);
}

QByteArray fileBytes(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeFixture(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

QByteArray syncSafeSize(quint32 size) {
    QByteArray result(4, '\0');
    for (int i = 3; i >= 0; --i, size >>= 7)
        result[i] = size & 127;
    return result;
}

QByteArray id3Frame(const QByteArray &id, const QByteArray &data) {
    return id + syncSafeSize(data.size()) + QByteArray(2, '\0') + data;
}

QByteArray mp4Box(const QByteArray &type, const QByteArray &payload) {
    QByteArray size(4, '\0');
    qToBigEndian<quint32>(payload.size() + 8, size.data());
    return size + type + payload;
}

bool stripMp4UserData(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    qint64 start = 0;
    for (; start < file.size();) {
        const auto movie = readMp4Box(file, start, file.size());
        if (!movie)
            return false;
        if (movie->type == "moov" && movie->end == file.size()) {
            auto data = fileBytes(path);
            for (qint64 pos = movie->payload; pos < movie->end;) {
                const auto box = readMp4Box(file, pos, movie->end);
                if (!box)
                    return false;
                if (box->type == "udta") {
                    data.remove(pos, box->end - pos);
                    qToBigEndian<quint32>(data.size() - start, data.data() + start);
                    file.close();
                    return writeFixture(path, data);
                }
                pos = box->end;
            }
            return true;
        }
        start = movie->end;
    }
    return false;
}

bool addDuplicateMp4Atom(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    qint64 start = 0, end = file.size();
    QList<qint64> parents;
    for (const auto *type : {"moov", "udta", "meta", "ilst", "\251ART"}) {
        bool found = false;
        while (start < end) {
            const auto box = readMp4Box(file, start, end);
            if (!box)
                return false;
            if (box->type == type) {
                parents.append(start);
                start = box->payload + (box->type == "meta" ? 4 : 0);
                end = box->end;
                found = true;
                break;
            }
            start = box->end;
        }
        if (!found)
            return false;
    }
    file.close();
    auto bytes = fileBytes(path);
    const auto last = parents.takeLast();
    const auto duplicate = bytes.mid(last, end - last);
    bytes.insert(end, duplicate);
    for (const auto pos : parents) {
        auto *data = bytes.data() + pos;
        qToBigEndian<quint32>(qFromBigEndian<quint32>(data) + duplicate.size(), data);
    }
    return writeFixture(path, bytes);
}

} // namespace

class TagWriterTest : public QObject {
    Q_OBJECT

private slots:
    void flacPrefersFrontCoverAndFallsBackToFirstReadableImage() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(u"song.flac"_s);
        const auto image = dir.filePath(u"cover.png"_s);
        const auto jpeg = dir.filePath(u"cover.jpg"_s);
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s, source},
                                    error),
                 error.constData());
        QVERIFY(imageFixture(image, error));
        QVERIFY(imageFixture(jpeg, error));
        const auto png = fileBytes(image);
        const auto jpg = fileBytes(jpeg);
        {
            TagLib::FLAC::File file(QFile::encodeName(source).constData(), false);
            QVERIFY(file.isValid());
            const auto add = [&](const QByteArray &bytes, TagLib::FLAC::Picture::Type type) {
                auto *picture = new TagLib::FLAC::Picture;
                picture->setType(type);
                picture->setMimeType("image/png");
                picture->setData(TagLib::ByteVector(bytes.data(), unsigned(bytes.size())));
                file.addPicture(picture);
            };
            add("invalid image", TagLib::FLAC::Picture::FrontCover);
            add(png, TagLib::FLAC::Picture::BackCover);
            add(jpg, TagLib::FLAC::Picture::FrontCover);
            QVERIFY(file.save());
        }
        QCOMPARE(readTags(source)->cover, jpg);
        {
            TagLib::FLAC::File file(QFile::encodeName(source).constData(), false);
            const auto pictures = file.pictureList();
            for (auto *picture : pictures)
                if (picture->type() == TagLib::FLAC::Picture::FrontCover)
                    file.removePicture(picture);
            QVERIFY(file.save());
        }
        QCOMPARE(readTags(source)->cover, png);
    }

    void id3VersionIsPartOfPreservation() {
        const QTemporaryDir dir;
        const auto v3 = dir.filePath(u"v3.mp3"_s);
        const auto v4 = dir.filePath(u"v4.mp3"_s);
        // Small frame sizes use the same wire bytes in v3 and v4.
        const auto frames = id3Frame("TALB", QByteArray("\0album", 6));
        const auto trailer = syncSafeSize(frames.size()) + frames + "audio";
        QVERIFY(writeFixture(v3, QByteArray("ID3\x03\0\0", 6) + trailer));
        QVERIFY(writeFixture(v4, QByteArray("ID3\x04\0\0", 6) + trailer));
        QVERIFY(preservationDiff(v3, v3, Container::Mp3, {"TIT2"}));
        QVERIFY(!preservationDiff(v3, v4, Container::Mp3, {"TIT2"}));
    }

    void addingFirstMp4Metadata() {
        const QTemporaryDir dir;
        const auto video = dir.filePath(u"untagged.mp4"_s);
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=black:s=96x64:d=0.2"_s,
                                     u"-c:v"_s, u"libx264"_s, video},
                                    error),
                 error.constData());
        QVERIFY(stripMp4UserData(video));
        const auto before = dir.filePath(u"before.mp4"_s);
        QVERIFY(QFile::copy(video, before));
        const auto tags = readTags(video);
        QVERIFY(tags && tags->tags.title.isEmpty());
        QVERIFY(!patchMediaTags(video, sha256File(video), {.title = u"first title"_s}));
        QVERIFY(preservationDiff(before, video, Container::Mp4, {"\251nam"}));
        QCOMPARE(readTags(video)->tags.title, u"first title"_s);
    }

    void verifiesRelocatedMp4Chunks() {
        const QTemporaryDir dir;
        const auto source = dir.filePath(u"source.mp4"_s);
        const auto edit = dir.filePath(u"edited.mp4"_s);
        const auto corruption = dir.filePath(u"corrupt.mp4"_s);
        const auto clip = [](int padding, int badOffset, bool wide) {
            const auto pad = padding ? mp4Box("free", QByteArray(padding, '\0')) : QByteArray{};
            const auto media = mp4Box("mdat", "AAAABBBBCCCC");
            QByteArray table(8 + (wide ? 16 : 8), '\0');
            qToBigEndian<quint32>(2, table.data() + 4);
            const quint64 offset = pad.size() + 8;
            if (wide) {
                qToBigEndian<quint64>(offset, table.data() + 8);
                qToBigEndian<quint64>(offset + 4 + badOffset, table.data() + 16);
            } else {
                qToBigEndian<quint32>(offset, table.data() + 8);
                qToBigEndian<quint32>(offset + 4 + badOffset, table.data() + 12);
            }
            return pad + media +
                   mp4Box("moov",
                          mp4Box("trak",
                                 mp4Box("mdia",
                                        mp4Box("minf", mp4Box("stbl", mp4Box(wide ? "co64" : "stco",
                                                                             table))))));
        };
        for (const bool wide : {false, true}) {
            QVERIFY(writeFixture(source, clip(0, 0, wide)));
            QVERIFY(writeFixture(edit, clip(39, 0, wide)));
            QVERIFY(writeFixture(corruption, clip(39, 4, wide)));
            QVERIFY(preservationDiff(source, edit, Container::Mp4, {"\251nam"}));
            QVERIFY(!preservationDiff(source, corruption, Container::Mp4, {"\251nam"}));
        }
    }

    void preservingMp3PatchAndFault() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"song.mp3"_s);
        const auto image = dir.filePath(u"cover.jpg"_s);
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s,
                                     u"-id3v2_version"_s, u"0"_s, path},
                                    error),
                 error.constData());
        QVERIFY2(imageFixture(image, error), error.constData());
        const auto cover = fileBytes(image);
        const auto frames = id3Frame("TIT2", QByteArray("\0original", 9)) +
                            id3Frame("TPE1", QByteArray("\0One\0Two", 8)) +
                            id3Frame("TPE2", QByteArray("\0Album one\0Album two", 20)) +
                            id3Frame("TSOT", QByteArray("\0sort title", 11)) +
                            id3Frame("ZABC", "unknown frame") +
                            id3Frame("TXXX", QByteArray("\0A\0hello", 8)) +
                            id3Frame("TXXX", QByteArray("\0B\0world", 8)) +
                            id3Frame("COMM", QByteArray("\0engA\0hello", 11)) +
                            id3Frame("COMM", QByteArray("\0engB\0world", 11)) +
                            id3Frame("APIC", QByteArray("\0image/jpeg\0\x03\0", 14) + cover);
        const auto initial =
            QByteArray("ID3\x04\0\0", 6) + syncSafeSize(frames.size()) + frames + fileBytes(path);
        QVERIFY(writeFixture(path, initial));
        const auto copy = dir.filePath(u"before.mp3"_s);
        QVERIFY(QFile::copy(path, copy));

        const auto fault = ::fork();
        QVERIFY(fault >= 0);
        if (fault == 0) {
            patchMediaTags(path, sha256File(path), {.title = u"interrupted"_s}, [&]() -> bool {
                const auto names =
                    QDir(dir.path()).entryList({u".iput-edit-*"_s}, QDir::Files | QDir::Hidden);
                if (names.size() != 1 || fileBytes(path) != initial)
                    ::_exit(2);
                const auto pending = dir.filePath(names.first());
                const auto tags = readTags(pending, Container::Mp3);
                if (!tags || tags->tags.title != u"interrupted"_s ||
                    !preservationDiff(path, pending, Container::Mp3, {"TIT2"}) ||
                    !writeFixture(dir.filePath(u"verified-before-publish"_s), "verified"))
                    ::_exit(3);
                ::_exit(42); // Process dies after the verified write, before publication.
            });
            ::_exit(1);
        }
        int status = 0;
        QCOMPARE(::waitpid(fault, &status, 0), fault);
        QVERIFY(WIFEXITED(status));
        QCOMPARE(WEXITSTATUS(status), 42);
        QCOMPARE(fileBytes(dir.filePath(u"verified-before-publish"_s)), QByteArray("verified"));
        QCOMPARE(fileBytes(path), initial);

        const auto displaced = dir.filePath(u"external-original.mp3"_s);
        const auto replacement = QByteArray("unrelated replacement");
        bool swapped = false;
        const auto conflict =
            patchMediaTags(path, sha256File(path), {.title = u"never published"_s}, [&] {
                swapped = QFile::rename(path, displaced) && writeFixture(path, replacement);
                return swapped;
            });
        QVERIFY(swapped && conflict);
        QCOMPARE(conflict->kind, MediaFailure::VerifyFailed);
        QCOMPARE(fileBytes(path), replacement);
        QCOMPARE(fileBytes(displaced), initial);
        QVERIFY(QFile::remove(path) && QFile::rename(displaced, path));

        const auto failure = patchMediaTags(path, sha256File(path), {.title = u"changed"_s});
        QVERIFY(!failure);
        QVERIFY(preservationDiff(copy, path, Container::Mp3, {"TIT2"}));
        const auto tags = readTags(path);
        QVERIFY(tags);
        QCOMPARE(tags->tags.title, u"changed"_s);
        QCOMPARE(tags->tags.artists, (QStringList{u"One"_s, u"Two"_s}));
        QCOMPARE(tags->tags.albumArtists, (QStringList{u"Album one"_s, u"Album two"_s}));
        QCOMPARE(tags->tags.sortTitle, u"sort title"_s);
        QCOMPARE(tags->cover, cover);
    }

    void checkedTrashAndUndo() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto target = dir.filePath(u"original.mp3"_s);
        const auto parked = dir.filePath(u"parked.mp3"_s);
        QVERIFY(writeFixture(target, "known original"));
        const auto hash = sha256File(target);
        QString trash;
        QByteArray movedHash;
        bool swapped = false;
        const auto refused = trashVerifiedFile(target, hash, trash, movedHash, [&] {
            swapped = QFile::rename(target, parked) && writeFixture(target, "replacement");
        });
        QVERIFY(swapped && refused);
        QCOMPARE(refused->kind, MediaFailure::VerifyFailed);
        QCOMPARE(fileBytes(target), QByteArray("replacement"));
        QCOMPARE(sha256File(parked), hash);
        QVERIFY(!QFileInfo::exists(trash));
        QVERIFY(QFile::remove(target) && QFile::rename(parked, target));
        QVERIFY(!trashVerifiedFile(target, hash, trash, movedHash));
        QCOMPARE(movedHash, hash);
        QVERIFY(!QFileInfo::exists(target));

        swapped = false;
        const auto undo = restoreVerifiedTrashFile(trash, target, hash, [&] {
            swapped = QFile::rename(trash, parked) && writeFixture(trash, "replacement in Trash");
        });
        QVERIFY(swapped && undo);
        QCOMPARE(undo->kind, MediaFailure::VerifyFailed);
        QVERIFY(!QFileInfo::exists(target));
        QCOMPARE(fileBytes(trash), QByteArray("replacement in Trash"));
        QVERIFY(QFile::remove(trash) && QFile::rename(parked, trash));
        QVERIFY(!restoreVerifiedTrashFile(trash, target, hash));
        QCOMPARE(sha256File(target), hash);
        QVERIFY(!QFileInfo::exists(trash));
    }

    void trashRestoreNeedsAbsolutePaths() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto file = dir.filePath(u"files/song.mp3"_s);
        const auto folder = dir.filePath(u"files/Album"_s);
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(writeFixture(file, "song"));
        const auto hash = sha256File(file);
        const auto identity = directoryIdentity(folder);
        const auto target = dir.filePath(u"restored"_s);
        // The same places, named from the working directory.
        const auto relative = [](const QString &path) {
            return QDir::current().relativeFilePath(path);
        };
        for (const auto &failure :
             {restoreVerifiedTrashFile(file, relative(target), hash),
              restoreVerifiedTrashFile(relative(file), target, hash),
              restoreVerifiedTrashDirectory(folder, relative(target), identity)}) {
            QVERIFY(failure);
            QCOMPARE(failure->kind, MediaFailure::VerifyFailed);
        }
        QVERIFY(QFileInfo(file).isFile() && QFileInfo(folder).isDir());
        QVERIFY(!QFileInfo::exists(target));
    }

    void trashRestoreClearsInfoOrWarns() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto file = dir.filePath(u"files/song.mp3"_s);
        const auto folder = dir.filePath(u"files/Album"_s);
        const auto fileInfo = dir.filePath(u"info/song.mp3.trashinfo"_s);
        const auto folderInfo = dir.filePath(u"info/Album.trashinfo"_s);
        const auto fileTarget = dir.filePath(u"song.mp3"_s);
        const auto folderTarget = dir.filePath(u"Album"_s);
        QVERIFY(QDir().mkpath(folder) && QDir().mkpath(dir.filePath(u"info"_s)));
        QVERIFY(writeFixture(file, "song") && writeFixture(fileInfo, "[Trash Info]\n") &&
                writeFixture(folderInfo, "[Trash Info]\n"));
        const auto hash = sha256File(file);
        const auto identity = directoryIdentity(folder);

        // Another file under the same name is not the one that was trashed.
        QVERIFY(writeFixture(file, "replacement"));
        const auto refused = restoreVerifiedTrashFile(file, fileTarget, hash);
        QVERIFY(refused);
        QCOMPARE(refused->kind, MediaFailure::VerifyFailed);
        QCOMPARE(fileBytes(file), QByteArray("replacement"));
        QVERIFY(!QFileInfo::exists(fileTarget) && QFileInfo::exists(fileInfo));
        QVERIFY(writeFixture(file, "song"));

        QVERIFY(!restoreVerifiedTrashFile(file, fileTarget, hash));
        QVERIFY(!restoreVerifiedTrashDirectory(folder, folderTarget, identity));
        QVERIFY(!QFileInfo::exists(fileInfo) && !QFileInfo::exists(folderInfo));

        // A directory in place of the entry can't be removed as a file.
        QVERIFY(QFile::rename(fileTarget, file) && QDir().rename(folderTarget, folder));
        QVERIFY(QDir().mkpath(fileInfo) && QDir().mkpath(folderInfo));
        const auto warning = u"Restored from Trash, but its Trash info entry remains: "_s;
        QTest::ignoreMessage(QtWarningMsg, qPrintable(warning + file));
        QVERIFY(!restoreVerifiedTrashFile(file, fileTarget, hash));
        QTest::ignoreMessage(QtWarningMsg, qPrintable(warning + folder));
        QVERIFY(!restoreVerifiedTrashDirectory(folder, folderTarget, identity));
        QCOMPARE(sha256File(fileTarget), hash);
        QCOMPARE(directoryIdentity(folderTarget), identity);
        QVERIFY(QFileInfo(fileInfo).isDir() && QFileInfo(folderInfo).isDir());
    }

    void preservingMp4PatchAndDuplicateRejection() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"clip.m4v"_s);
        const auto image = dir.filePath(u"cover.png"_s);
        const auto metadata = dir.filePath(u"chapters.txt"_s);
        QByteArray error;
        QVERIFY(writeFixture(metadata, ";FFMETADATA1\n[CHAPTER]\nTIMEBASE=1/1000\n"
                                       "START=0\nEND=100\ntitle=First chapter\n"));
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=black:s=96x64:d=0.2"_s,
                                     u"-i"_s, metadata, u"-map_chapters"_s, u"1"_s, u"-c:v"_s,
                                     u"libx264"_s, u"-f"_s, u"mp4"_s, path},
                                    error),
                 error.constData());
        QVERIFY2(imageFixture(image, error), error.constData());
        const auto cover = fileBytes(image);
        TrackTags tags;
        tags.artists = {u"One"_s, u"Two"_s};
        tags.albumArtists = {u"Various"_s, u"Guests"_s};
        // Seed the fixture through TagLib without staging video normalization.
        const auto native = QFile::encodeName(path);
        {
            TagLib::MP4::File media(native.constData(), false);
            auto *tag = media.tag();
            tag->setItem("\251ART", TagLib::MP4::Item(TagLib::StringList{"One", "Two"}));
            tag->setItem("aART", TagLib::MP4::Item(TagLib::StringList{"Various", "Guests"}));
            tag->setItem("----:example.org:opaque",
                         TagLib::MP4::Item(TagLib::StringList("marker")));
            TagLib::MP4::CoverArtList list;
            list.append(TagLib::MP4::CoverArt(TagLib::MP4::CoverArt::PNG,
                                              TagLib::ByteVector(cover.data(), cover.size())));
            tag->setItem("covr", TagLib::MP4::Item(list));
            QVERIFY(media.save());
        }
        const auto copy = dir.filePath(u"before.m4v"_s);
        QVERIFY(QFile::copy(path, copy));
        QVERIFY(!patchMediaTags(path, sha256File(path), {.title = u"edited title"_s}));
        QVERIFY(preservationDiff(copy, path, Container::Mp4, {"\251nam"}));
        const auto read = readTags(path);
        QVERIFY(read);
        QCOMPARE(read->tags.title, u"edited title"_s);
        QCOMPARE(read->tags.artists, tags.artists);
        QCOMPARE(read->tags.albumArtists, tags.albumArtists);
        QCOMPARE(read->cover, cover);

        QVERIFY(addDuplicateMp4Atom(path));
        const auto duplicate = fileBytes(path);
        const auto failure = patchMediaTags(path, sha256File(path), {.title = u"reject"_s});
        QVERIFY(failure);
        QCOMPARE(failure->kind, MediaFailure::MetadataNotPreservable);
        QCOMPARE(fileBytes(path), duplicate);
        QVERIFY(
            QDir(dir.path()).entryList({u".iput-edit-*"_s}, QDir::Files | QDir::Hidden).isEmpty());
    }

    void rejectsUnknownCover() {
        QCOMPARE(coverFormat("not an image"), CoverFormat::Unknown);
        QCOMPARE(coverFormat(QByteArray::fromHex("ffd8ff")), CoverFormat::Unknown);
        QVERIFY(!writeTags(QString(), {}));
        QVERIFY(!readTags(QString()));
    }

    void roundTripMp3() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty())
            QSKIP("ffmpeg is required to generate the MP3 and JPEG fixtures");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"song.mp3"_s);
        const auto image = dir.filePath(u"cover.jpg"_s);
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s,
                                     u"sine=frequency=1000:sample_rate=22050:duration=1"_s,
                                     u"-c:a"_s, u"libmp3lame"_s, u"-q:a"_s, u"4"_s, path},
                                    error),
                 error.constData());
        QVERIFY2(imageFixture(image, error), error.constData());
        const auto cover = fileBytes(image);
        QCOMPARE(coverFormat(cover), CoverFormat::Jpeg);
        TrackTags tags;
        tags.title = u"Caf\u00e9"_s;
        tags.album = u"Album"_s;
        tags.artists = {u"Artist"_s, u"Guest, Jr."_s};
        tags.albumArtists = {u"Various Artists"_s, u"A & B"_s};
        tags.compilation = true;
        tags.trackNumber = 9;
        tags.discNumber = 2;
        QVERIFY(writeTags(path, tags, cover));
        QVERIFY(fileBytes(path).startsWith(QByteArray("ID3\x03", 4)));
        const auto read = readTags(path);
        QVERIFY(read && tagsMatch(read->tags, tags));
        QCOMPARE(read->cover, cover);
        QCOMPARE(read->tags.discNumber, 2);
        tags.title = u"New title"_s;
        QVERIFY(writeTags(path, tags));
        const auto edited = readTags(path);
        QVERIFY(edited && tagsMatch(edited->tags, tags));
        QCOMPARE(edited->cover, cover);
        if (!QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty()) {
            const auto probed = runProbe(path);
            QCOMPARE(probed.container, Container::Mp3);
            QVERIFY(probed.durationMs > 0);
            QCOMPARE(probed.streams[0].mpegVersion, MpegVersion::V2);
            QCOMPARE(probed.streams[0].mpegLayer, 3);
        }
    }

    void roundTripMp4() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty())
            QSKIP("ffmpeg is required to generate the MP4 and PNG fixtures");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(u"clip.m4v"_s);
        const auto image = dir.filePath(u"cover.png"_s);
        QByteArray error;
        QVERIFY2(iput::test::videoFixture(path, error), error.constData());
        QVERIFY2(imageFixture(image, error), error.constData());
        const auto cover = fileBytes(image);
        QCOMPARE(coverFormat(cover), CoverFormat::Png);
        TrackTags tags;
        tags.kind = MediaKind::MusicVideo;
        tags.title = u"Title"_s;
        tags.artists = {u"Performer"_s};
        tags.album = u"Not for music videos"_s;
        tags.albumArtists = {u"Various Artists"_s};
        tags.compilation = true;
        tags.sortArtist = u"Remove this"_s;
        tags.trackNumber = 3;
        tags.discNumber = 4;
        QVERIFY(writeTags(path, tags, cover));
        const auto read = readTags(path);
        QVERIFY(read && tagsMatch(read->tags, applyMusicVideoRules(tags)));
        QCOMPARE(read->mp4MediaType, 6);
        QCOMPARE(read->cover, cover);
        QCOMPARE(read->tags.discNumber, 4);
        QVERIFY(hasClassicMp4Layout(path));
        QVERIFY2(iput::test::ffmpeg(
                     {u"-i"_s, path, u"-map"_s, u"0:v:0"_s, u"-f"_s, u"null"_s, u"-"_s}, error),
                 error.constData());
    }

    void artworkThumbnail() {
        if (QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty())
            QSKIP("ffmpeg is required to render cover thumbnails");
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto sidecar = dir.filePath(u"cover.jpg"_s);
        const auto cache = dir.filePath(u"artwork"_s);
        const auto media = dir.filePath(u"song.mp3"_s);
        QFile placeholder(media);
        QVERIFY(placeholder.open(QIODevice::WriteOnly));
        placeholder.close();
        QByteArray error;
        QVERIFY2(imageFixture(sidecar, error), error.constData());
        const auto jpeg = fileBytes(sidecar);
        QCOMPARE(readArtworkCover(media, MediaKind::Music, {}), jpeg);
        const auto embedded = QByteArray::fromHex("ffd8ff1122ffd9");
        QCOMPARE(readArtworkCover(media, MediaKind::Music, embedded), embedded);
        const auto first = cacheArtworkThumbnail(cache, jpeg);
        QVERIFY(first.startsWith(cache + u'/'));
        QVERIFY(first.endsWith(u".png"_s));
        QCOMPARE(coverFormat(fileBytes(first)), CoverFormat::Png);
        QCOMPARE(cacheArtworkThumbnail(cache, jpeg), first);
        QVERIFY(cacheArtworkThumbnail(cache, {}).isEmpty());
    }

    void preservesAllEmbeddedPictures_data() {
        QTest::addColumn<bool>("video");
        QTest::newRow("MP3 APIC frames") << false;
        QTest::newRow("MP4 covr items") << true;
    }

    void preservesAllEmbeddedPictures() {
        QFETCH(bool, video);
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath(video ? u"video.m4v"_s : u"song.mp3"_s);
        const auto image = dir.filePath(u"cover.png"_s);
        QByteArray error;
        if (video)
            QVERIFY2(iput::test::videoFixture(path, error), error.constData());
        else
            QVERIFY2(iput::test::ffmpeg(
                         {u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.3"_s, path}, error),
                     error.constData());
        QVERIFY2(imageFixture(image, error), error.constData());
        const auto png = fileBytes(image);
        auto large = png;
        large.append(QByteArray(17 * 1024 * 1024, 'x'));
        const auto native = QFile::encodeName(path);
        const auto blob = [](const QByteArray &bytes) {
            return TagLib::ByteVector(bytes.constData(), unsigned(bytes.size()));
        };
        if (video) {
            TagLib::MP4::File media(native.constData(), false);
            TagLib::MP4::CoverArtList covers;
            for (const auto &bytes : {large, png})
                covers.append(TagLib::MP4::CoverArt(TagLib::MP4::CoverArt::PNG, blob(bytes)));
            media.tag()->setItem("covr", TagLib::MP4::Item(covers));
            QVERIFY(media.save());
        } else {
            TagLib::MPEG::File media(native.constData(), false);
            auto *tag = media.ID3v2Tag(true);
            for (const auto &bytes : {large, png}) {
                auto *frame = new TagLib::ID3v2::AttachedPictureFrame;
                frame->setMimeType("image/png");
                frame->setTextEncoding(TagLib::String::UTF8);
                frame->setDescription("Preserve me");
                frame->setPicture(blob(bytes));
                tag->addFrame(frame);
            }
            QVERIFY(media.save(TagLib::MPEG::File::ID3v2, TagLib::File::StripNone,
                               TagLib::ID3v2::v4, TagLib::File::DoNotDuplicate));
        }
        const auto pictures = [&] {
            QList<QByteArray> result;
            const auto append = [&](const TagLib::ByteVector &bytes) {
                result.append(QByteArray(bytes.data(), bytes.size()));
            };
            if (video) {
                TagLib::MP4::File media(native.constData(), false);
                for (const auto &cover : media.tag()->item("covr").toCoverArtList())
                    append(cover.data());
            } else {
                TagLib::MPEG::File media(native.constData(), false);
                for (const auto *frame : media.ID3v2Tag()->frameList("APIC"))
                    append(frame->render());
            }
            return result;
        };
        const auto before = pictures();
        QCOMPARE(before.size(), 2);
        TrackTags tags;
        tags.kind = video ? MediaKind::MusicVideo : MediaKind::Music;
        tags.title = u"Updated title"_s;
        QVERIFY(writeTagsWithArtwork(path, tags, {}));
        QCOMPARE(pictures(), before);
        QCOMPARE(readTags(path)->tags.title, tags.title);
    }

    void deviceAdmissionExplainsSuffixSizeAndArtwork() {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProbeResult probe;
        probe.durationMs = 1000;
        probe.sizeBytes = 1;
        for (const auto &suffix : {u"mp3"_s, u"mpga"_s, u"m4v"_s}) {
            QFile file(dir.filePath(u"candidate."_s + suffix));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("x"), 1);
        }
        const auto song = dir.filePath(u"candidate.mp3"_s);
        const auto renamed = dir.filePath(u"candidate.mpga"_s);
        QVERIFY(deviceAdmission(song, probe, MediaKind::Music).isEmpty());
        QVERIFY(deviceAdmission(renamed, probe, MediaKind::Music).contains(renamed));
        QCOMPARE(deviceAdmission(song, probe, MediaKind::Music, "not decodable"),
                 u"Cover art could not be read"_s);
        const auto video = dir.filePath(u"candidate.m4v"_s);
        probe.sizeBytes = std::numeric_limits<qint32>::max();
        QVERIFY(deviceAdmission(video, probe, MediaKind::MusicVideo).isEmpty());
        ++probe.sizeBytes;
        QCOMPARE(deviceAdmission(video, probe, MediaKind::MusicVideo),
                 u"Invalid iPod-ready media file: %1"_s.arg(video));
    }
};

QTEST_GUILESS_MAIN(TagWriterTest)
#include "tst_tag_writer.moc"
