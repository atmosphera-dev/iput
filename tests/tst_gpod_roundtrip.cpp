// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/device_identity.h"
#include "backup/backup.h"
#include "device/gpod_database.h"
#include "device/device_failure.h"
#include "device/verify_device.h"
#include "media/conversion_cache.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtEndian>
#include <QtTest>

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

using namespace iput::core;

namespace {

using namespace Qt::StringLiterals;
const QString guid = u"000A27000000F00D"_s;
const QString sysInfoExt = u"iPod_Control/Device/SysInfoExtended"_s;

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool putFile(const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.flush();
}

QString seedFakeIPod(const QDir &root, const QString &fixturePath) {
    const auto raw = readFile(fixturePath);
    if (raw.isEmpty() || !root.mkpath(u"iPod_Control/iTunes"_s) ||
        !root.mkpath(u"iPod_Control/Artwork"_s) || !root.mkpath(u"iPod_Control/Music/F00"_s))
        return u"Cannot create the fake iPod layout or read identity fixture"_s;
    return writeIdentityFiles(root.path(), raw, parseIdentity(raw, guid));
}

QByteArray bigEndian(quint32 value) {
    char bytes[4];
    qToBigEndian(value, bytes);
    return QByteArray(bytes, sizeof(bytes));
}

QByteArray pngChunk(const QByteArray &type, const QByteArray &data) {
    const auto body = type + data;
    quint32 crc = 0xffffffffU;
    for (unsigned char byte : body) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0U);
    }
    return bigEndian(data.size()) + body + bigEndian(~crc);
}

bool makeCover(const QString &path, char red) {
    // Generate a tiny RGB PNG without QtGui or optional GdkPixbuf loaders.
    constexpr int side = 8;
    QByteArray pixels;
    for (int y = 0; y < side; ++y) {
        pixels.append('\0'); // Unfiltered row.
        for (int x = 0; x < side; ++x) {
            pixels.append(red);
            pixels.append(char(20 * x));
            pixels.append(char(20 * y));
        }
    }
    const auto header = bigEndian(side) + bigEndian(side) + QByteArray::fromHex("0802000000");
    const auto png = QByteArray::fromHex("89504e470d0a1a0a") + pngChunk("IHDR", header) +
                     pngChunk("IDAT", qCompress(pixels).mid(4)) + pngChunk("IEND", {});
    return putFile(path, png);
}

TrackInput trackInput(const QDir &dir, const QString &title, const QString &fileName,
                      const QString &artName, MediaKind kind) {
    TrackInput input;
    input.tags.kind = kind;
    input.tags.title = title;
    input.tags.artists = {u"Test Performer"_s};
    input.tags.album = kind == MediaKind::MusicVideo ? u"Music Videos"_s : u"Test Album"_s;
    input.tags.albumArtists = {u"Various Artists"_s};
    input.tags.compilation = kind == MediaKind::MusicVideo;
    input.tags.trackNumber = 2;
    input.tags.discNumber = 3;
    input.tags.sortArtist = u"Performer, Test"_s;
    input.tags.sortTitle = u"Sort Title"_s;
    input.tags.sortAlbum = u"Sort Album"_s;
    input.tags.sortAlbumArtist = u"Artists, Various"_s;
    input.mediaFile = dir.filePath(fileName);
    input.artworkFile = dir.filePath(artName);
    input.durationMs = 12345;
    return input;
}

void checkVideo(const DatabaseTrack &track) {
    QCOMPARE(track.mediaType, quint32(32));
    QCOMPARE(track.tags.kind, MediaKind::MusicVideo);
    QCOMPARE(track.tags.artist(), u"Test Performer"_s);
    QCOMPARE(track.tags.albumArtists, track.tags.artists);
    QVERIFY(track.tags.album.isEmpty());
    QVERIFY(!track.tags.compilation);
    QVERIFY(track.tags.sortArtist.isEmpty());
    QVERIFY(track.tags.sortTitle.isEmpty());
    QVERIFY(track.tags.sortAlbum.isEmpty());
    QVERIFY(track.tags.sortAlbumArtist.isEmpty());
}

bool hasIssue(const DeviceVerification &report, DeviceIssueKind kind) {
    return std::ranges::any_of(report.issues,
                               [kind](const auto &issue) { return issue.kind == kind; });
}

} // namespace

class GpodRoundtripTest : public QObject {
    Q_OBJECT

private slots:
    void roundtrip();
    void artworkExpectations_data();
    void artworkExpectations();
    void playlistRoundtrip();
    void deviceNameRoundtrip();
    void invalidDeviceNames_data();
    void invalidDeviceNames();
    void refusesWritesWithoutMatchingExtendedGuid();
    void refusesWritesWithoutNativeArtwork();
    void refusesUnsafeArtworkPath();
    void journalsCopiesBeforeAnyMediaWrite();
    void journalFailuresKeepTheirReason_data();
    void journalFailuresKeepTheirReason();
    void databaseBackupRequiresItsMedia();
    void descriptorPathSurvivesMountNameReplacement();
};

void GpodRoundtripTest::deviceNameRoundtrip() {
    const QTemporaryDir mount, source;
    QCOMPARE(seedFakeIPod(QDir(mount.path()), QFINDTESTDATA("fixtures/SysInfoExtended")),
             QString());
    GpodDatabase db;
    QVERIFY(!db.setDeviceName(u"Closed"_s).isEmpty());
    QCOMPARE(db.open(mount.path(), DatabaseMode::CreateNew, guid), QString());
    const auto input =
        trackInput(QDir(source.path()), u"Song"_s, u"song.mp3"_s, u"art.png"_s, MediaKind::Music);
    QVERIFY(putFile(input.mediaFile, "track bytes"));
    QVERIFY(makeCover(input.artworkFile, 72));
    const auto id = db.addTrack(input).dbid;
    QVERIFY(id);
    const auto ordinary = db.setPlaylist(0, u"Keep this list"_s, {id, id}).id;
    QVERIFY(ordinary);
    const auto before = db.playlists();
    const auto master =
        std::find_if(before.cbegin(), before.cend(), [](const auto &list) { return list.master; });
    QVERIFY(master != before.cend());
    const auto masterId = master->id;
    QVERIFY(!db.setPlaylist(masterId, u"Wrong path"_s, {}).error.isEmpty());
    QCOMPARE(db.setDeviceName(u"  Blue iPod  "_s), QString());
    QCOMPARE(db.write(), QString());
    db.close();
    QCOMPARE(db.open(mount.path()), QString());
    const auto tracks = db.tracks();
    QCOMPARE(tracks.size(), 1);
    QCOMPARE(tracks.first().dbid, id);
    QVERIFY(tracks.first().hasArtwork);
    QCOMPARE(readFile(tracks.first().mediaPath), QByteArray("track bytes"));
    const auto lists = db.playlists();
    QCOMPARE(lists.size(), before.size());
    for (const auto &list : lists) {
        if (list.master) {
            QCOMPARE(list.id, masterId);
            QCOMPARE(list.name, u"Blue iPod"_s);
            QCOMPARE(list.trackIds, QList<quint64>{id});
        } else {
            QCOMPARE(list.id, ordinary);
            QCOMPARE(list.name, u"Keep this list"_s);
            QCOMPARE(list.trackIds, (QList<quint64>{id, id}));
        }
    }
    QVERIFY(!db.setDeviceName(u"Read only"_s).isEmpty());
}

void GpodRoundtripTest::invalidDeviceNames_data() {
    QTest::addColumn<QString>("name");
    QTest::newRow("empty") << QString();
    QTest::newRow("blank") << u" \t\n "_s;
    QTest::newRow("nul") << QString::fromUtf16(u"Bad\0name", 8);
    QTest::newRow("invalid-utf16") << QString(QChar(0xd800));
}

void GpodRoundtripTest::invalidDeviceNames() {
    QFETCH(QString, name);
    const QTemporaryDir mount;
    QCOMPARE(seedFakeIPod(QDir(mount.path()), QFINDTESTDATA("fixtures/SysInfoExtended")),
             QString());
    GpodDatabase db;
    QCOMPARE(db.open(mount.path(), DatabaseMode::CreateNew, guid), QString());
    const auto before = db.playlists().first().name;
    QCOMPARE(db.setDeviceName(name), deviceFailureKey(DeviceFailure::InvalidRequest));
    QCOMPARE(db.playlists().first().name, before);
}

void GpodRoundtripTest::databaseBackupRequiresItsMedia() {
    const QTemporaryDir mount, work;
    QVERIFY(mount.isValid() && work.isValid());
    QCOMPARE(seedFakeIPod(QDir(mount.path()), QFINDTESTDATA("fixtures/SysInfoExtended")),
             QString());
    const auto input =
        trackInput(QDir(work.path()), u"Song"_s, u"song.mp3"_s, u"art.png"_s, MediaKind::Music);
    QVERIFY(putFile(input.mediaFile, "test track"));
    QVERIFY(makeCover(input.artworkFile, 72));
    GpodDatabase db;
    QCOMPARE(db.open(mount.path(), DatabaseMode::CreateNew, guid), QString());
    QCOMPARE(db.addTrack(input).error, QString());
    QCOMPARE(db.write(), QString());
    const auto media = db.tracks().first().mediaPath;
    QVERIFY(!media.isEmpty());
    db.close();
    const auto backup = work.filePath(u"backup"_s);
    QCOMPARE(createSmallBackup(mount.path(), backup), QString());
    QVERIFY(backupScope(backup) == BackupScope::Database);
    QCOMPARE(databaseBackupMediaError(backup, mount.path()), QString());
    QVERIFY(putFile(media, "short"));
    const auto wrongSize = databaseBackupMediaError(backup, mount.path());
    QCOMPARE(wrongSize, deviceFailureKey(DeviceFailure::BackupMediaMissing));
    QVERIFY(QFile::remove(media));
    QCOMPARE(databaseBackupMediaError(backup, mount.path()), wrongSize);
}

void GpodRoundtripTest::journalFailuresKeepTheirReason_data() {
    QTest::addColumn<int>("boundary");
    QTest::newRow("intent") << 0;
    QTest::newRow("rejected-partial") << 1;
    QTest::newRow("publication") << 2;
}

void GpodRoundtripTest::journalFailuresKeepTheirReason() {
    QFETCH(int, boundary);
    const QTemporaryDir mount, source;
    QCOMPARE(seedFakeIPod(QDir(mount.path()), QFINDTESTDATA("fixtures/SysInfoExtended")),
             QString());
    const auto input =
        trackInput(QDir(source.path()), u"New"_s, u"song.mp3"_s, u"red.png"_s, MediaKind::Music);
    QVERIFY(putFile(input.mediaFile, "prepared bytes"));
    QVERIFY(makeCover(input.artworkFile, 99));
    GpodDatabase db;
    QCOMPARE(db.open(mount.path(), DatabaseMode::CreateNew, guid), QString());
    const auto reason = deviceFailureKey(DeviceFailure::RecordsWriteFailed);
    db.setCopyJournal({u"reason-test"_s,
                       [&](const QString &, const QString &partial, const QByteArray &) {
                           if (boundary == 1)
                               putFile(partial, "collision");
                           return boundary == 0 ? reason : QString{};
                       },
                       [&](const QString &) { return boundary == 2 ? reason : QString{}; },
                       [&](const QString &) { return reason; }});
    QCOMPARE(db.addTrack(input).error, reason);
    QVERIFY(db.tracks().isEmpty());
}

void GpodRoundtripTest::journalsCopiesBeforeAnyMediaWrite() {
    const QTemporaryDir mount;
    const QTemporaryDir source;
    QVERIFY(mount.isValid() && source.isValid());
    QCOMPARE(seedFakeIPod(QDir(mount.path()), QFINDTESTDATA("fixtures/SysInfoExtended")),
             QString());
    const QDir inputs(source.path());
    const auto input = trackInput(inputs, u"New"_s, u"song.mp3"_s, u"red.png"_s, MediaKind::Music);
    QVERIFY(putFile(input.mediaFile, "prepared file bytes"));
    QVERIFY(makeCover(input.artworkFile, 99));
    GpodDatabase db;
    QCOMPARE(db.open(mount.path(), DatabaseMode::CreateNew, guid), QString());
    QString final, partial;
    const auto hash = sha256File(input.mediaFile);
    bool unexpectedPublication = false;
    int mode = 0;
    db.setCopyJournal(
        {u"20261219T112233456"_s,
         [&](const QString &selected, const QString &scratch,
             const QByteArray &fingerprint) -> QString {
             final = selected;
             partial = scratch;
             if (fingerprint != hash || QFileInfo::exists(final) || QFileInfo::exists(partial))
                 return u"Invalid intent timing or fingerprint"_s;
             if (mode == 1 && !putFile(partial, "preexisting"))
                 return u"Failed to construct partial collision"_s;
             return {};
         },
         [&](const QString &path) -> QString {
             if (mode != 2 || path != final || QFileInfo::exists(partial) ||
                 sha256File(final) != hash)
                 unexpectedPublication = true;
             return {};
         },
         [&](const QString &path) { return path == final ? QString{} : u"Wrong intent"_s; },
         [&](const QString &scratch, const QString &destination) {
             if (mode != 2)
                 return EINVAL;
             int failure = 0;
             renameNewFile(scratch, destination, nullptr, &failure);
             return failure;
         }});

    QCOMPARE(db.addTrack(input).error, deviceFailureKey(DeviceFailure::UnsafePath));
    QVERIFY(!QFileInfo::exists(final));
    QVERIFY(!QFileInfo::exists(partial));
    mode = 1;
    const auto conflict = db.addTrack(input);
    QCOMPARE(conflict.error, deviceFailureKey(DeviceFailure::UnsafePath));
    QCOMPARE(readFile(partial), QByteArray("preexisting"));
    QVERIFY(!QFileInfo::exists(final));
    QVERIFY(db.tracks().isEmpty());
    mode = 2;
    const auto added = db.addTrack(input);
    QVERIFY2(added.error.isEmpty(), qPrintable(added.error));
    QVERIFY(!unexpectedPublication);
    QCOMPARE(db.tracks().size(), 1);
}

void GpodRoundtripTest::descriptorPathSurvivesMountNameReplacement() {
    using namespace Qt::StringLiterals;
    const QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    QDir dir(workspace.path());
    const QDir original(dir.filePath(u"device"_s));
    QVERIFY(dir.mkdir(u"device"_s));
    const auto fixture = QFINDTESTDATA("fixtures/SysInfoExtended");
    QVERIFY(!fixture.isEmpty());
    QCOMPARE(seedFakeIPod(original, fixture), QString{});
    const int fd =
        ::open(QFile::encodeName(original.path()).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    QVERIFY(fd >= 0);
    const auto close = qScopeGuard([fd] { ::close(fd); });
    const auto path = u"/proc/self/fd/%1"_s.arg(fd);
    GpodDatabase database;
    QCOMPARE(database.open(path, DatabaseMode::CreateNew, guid), QString{});
    QVERIFY(dir.rename(u"device"_s, u"original"_s));
    QCOMPARE(seedFakeIPod(original, fixture), QString{});
    QCOMPARE(database.write(), QString{});
    database.close();
    QCOMPARE(database.open(path), QString{});
    QVERIFY(QFileInfo::exists(dir.filePath(u"original/iPod_Control/iTunes/iTunesDB"_s)));
    QVERIFY(!QFileInfo::exists(original.filePath(u"iPod_Control/iTunes/iTunesDB"_s)));
}

void GpodRoundtripTest::roundtrip() {
    const QTemporaryDir fake;
    const QTemporaryDir sources;
    QVERIFY(fake.isValid() && sources.isValid());
    const QDir root(fake.path());
    const QDir input(sources.path());
    QCOMPARE(seedFakeIPod(root, QFINDTESTDATA("fixtures/SysInfoExtended")), QString{});

    const auto song1 = trackInput(input, u"One"_s, u"one.mp3"_s, u"one.png"_s, MediaKind::Music);
    const auto song2 = trackInput(input, u"Two"_s, u"two.mp3"_s, u"two.png"_s, MediaKind::Music);
    const auto video =
        trackInput(input, u"Clip"_s, u"clip.m4v"_s, u"clip.png"_s, MediaKind::MusicVideo);
    // M2 copies staged bytes; it does not encode, probe or decode the media itself.
    QVERIFY(putFile(song1.mediaFile, QByteArray(137, '1')));
    QVERIFY(putFile(song2.mediaFile, QByteArray(173, '2')));
    QVERIFY(putFile(video.mediaFile, QByteArray(321, 'v')));
    QVERIFY(makeCover(song1.artworkFile, 10));
    QVERIFY(makeCover(song2.artworkFile, 50));
    QVERIFY(makeCover(video.artworkFile, 200));

    GpodDatabase db;
    QCOMPARE(db.open(root.path(), DatabaseMode::CreateNew, guid), QString{});
    auto invalid = song1;
    invalid.durationMs = 0;
    QVERIFY(!db.addTrack(invalid).error.isEmpty());
    invalid = song1;
    invalid.artworkFile = input.filePath(u"missing.png"_s);
    QVERIFY(!db.addTrack(invalid).error.isEmpty());
    QVERIFY(db.tracks().isEmpty());
    const auto one = db.addTrack(song1);
    QCOMPARE(one.error, QString{});
    const auto two = db.addTrack(song2);
    QCOMPARE(two.error, QString{});
    const auto clip = db.addTrack(video);
    QCOMPARE(clip.error, QString{});
    const QList<quint64> ids{one.dbid, two.dbid, clip.dbid};
    QVERIFY(!ids.contains(0));
    QVERIFY(one.dbid != two.dbid && one.dbid != clip.dbid && two.dbid != clip.dbid);
    QCOMPARE(db.write(), QString{});
    db.close();

    QCOMPARE(db.open(root.path()), QString{});
    const auto rows = db.tracks();
    QCOMPARE(rows.size(), 3);
    for (const auto &row : rows)
        QCOMPARE(row.tags.discNumber, 3);
    QCOMPARE(rows[0].dbid, one.dbid);
    QCOMPARE(rows[1].dbid, two.dbid);
    QCOMPARE(rows[2].dbid, clip.dbid);
    QCOMPARE(rows[0].mediaType, quint32(1));
    QCOMPARE(rows[1].mediaType, quint32(1));
    QCOMPARE(rows[0].tags.title, song1.tags.title);
    QCOMPARE(rows[1].tags.title, song2.tags.title);
    QCOMPARE(rows[2].tags.title, video.tags.title);
    QCOMPARE(rows[0].tags.album, song1.tags.album);
    QCOMPARE(rows[0].tags.sortArtist, song1.tags.sortArtist);
    QCOMPARE(rows[0].tags.trackNumber, song1.tags.trackNumber);
    const QList<TrackInput> inputs{song1, song2, video};
    for (qsizetype i = 0; i < rows.size(); ++i) {
        const auto &source = inputs.at(i);
        QCOMPARE(rows[i].durationMs, source.durationMs);
        QVERIFY(rows[i].hasArtwork);
        QVERIFY(rows[i].filePresent);
        QCOMPARE(readFile(rows[i].mediaPath), readFile(source.mediaFile));
    }
    checkVideo(rows[2]);
    const auto lists = db.playlists();
    QCOMPARE(lists.size(), 1);
    QVERIFY(lists.first().master);
    QCOMPARE(lists.first().trackIds, ids);
    QVERIFY(!db.write().isEmpty());
    db.close();

    const auto report = verifyDevice(root.path(), 3);
    QVERIFY2(report.ok(), report.issues.isEmpty() ? "" : qPrintable(report.issues.first().path));
    for (int format : {1055, 1060, 1061, 1068, 1069}) {
        const QFileInfo ithmb(root.filePath(u"iPod_Control/Artwork/F%1_1.ithmb"_s.arg(format)));
        QVERIFY2(ithmb.size() > 0, qPrintable(ithmb.filePath()));
        if (format == 1061)
            QCOMPARE(ithmb.size(), qint64(3 * 6160));
    }

    // Native on-the-go playlist: 20-byte header, four 4-byte zero-based indexes.
    // Track 1 occurs twice, surrounding the tracks that should be retained.
    const auto otgPath = root.filePath(u"iPod_Control/iTunes/OTGPlaylistInfo"_s);
    const auto duplicated = QByteArray::fromHex(
        "6d68706f 14000000 04000000 04000000 00000000 01000000 00000000 01000000 02000000");
    QVERIFY(putFile(otgPath, duplicated));
    QCOMPARE(db.open(root.path(), DatabaseMode::ReadWrite, guid), QString{});
    QCOMPARE(db.playlists().size(), 2);
    const QList<quint64> duplicatedIds{two.dbid, one.dbid, two.dbid, clip.dbid};
    QCOMPARE(db.playlists().at(1).trackIds, duplicatedIds);
    auto replacement = song1;
    replacement.tags.title = u"One (updated)"_s;
    replacement.mediaFile = input.filePath(u"replacement.mp3"_s);
    QVERIFY(putFile(replacement.mediaFile, QByteArray(200, 'r')));
    replacement.artworkFile = song2.artworkFile;
    const auto update = db.updateTrack(one.dbid, replacement);
    QCOMPARE(update.error, QString{});
    QCOMPARE(update.dbid, one.dbid);
    QCOMPARE(update.retiredMediaPath, rows[0].mediaPath);
    const auto remove = db.removeTrack(two.dbid);
    QCOMPARE(remove.error, QString{});
    QCOMPARE(remove.retiredMediaPath, rows[1].mediaPath);
    QCOMPARE(db.playlists().first().trackIds, (QList<quint64>{one.dbid, clip.dbid}));
    QCOMPARE(db.playlists().at(1).trackIds, (QList<quint64>{one.dbid, clip.dbid}));
    QCOMPARE(db.write(), QString{});
    db.close();

    QCOMPARE(db.open(root.path()), QString{});
    const auto updated = db.tracks();
    QCOMPARE(updated.size(), 2);
    QCOMPARE(updated[0].dbid, one.dbid);
    QCOMPARE(updated[0].tags.title, replacement.tags.title);
    QVERIFY(updated[0].mediaPath != update.retiredMediaPath);
    QCOMPARE(readFile(updated[0].mediaPath), readFile(replacement.mediaFile));
    QCOMPARE(readFile(update.retiredMediaPath), readFile(song1.mediaFile));
    QCOMPARE(readFile(remove.retiredMediaPath), readFile(song2.mediaFile));
    QCOMPARE(updated[1].dbid, clip.dbid);
    checkVideo(updated[1]);
    db.close();
    QVERIFY(verifyDevice(root.path(), 2).ok());

    QVERIFY(putFile(updated[0].mediaPath, "bad length"));
    QVERIFY(QFile::remove(updated[1].mediaPath));
    QVERIFY(QFile::remove(root.filePath(u"iPod_Control/Artwork/F1069_1.ithmb"_s)));
    const auto dbPath = root.filePath(u"iPod_Control/iTunes/iTunesDB"_s);
    auto bytes = readFile(dbPath);
    QVERIFY(bytes.size() >= 0x6c);
    bytes[0x58] = char(bytes.at(0x58) ^ 1);
    QVERIFY(putFile(dbPath, bytes));
    const auto damaged = verifyDevice(root.path(), 3);
    QVERIFY(hasIssue(damaged, DeviceIssueKind::TrackCount));
    QVERIFY(hasIssue(damaged, DeviceIssueKind::MediaSize));
    QVERIFY(hasIssue(damaged, DeviceIssueKind::MissingMedia));
    QVERIFY(hasIssue(damaged, DeviceIssueKind::ArtworkCache));
    QVERIFY(hasIssue(damaged, DeviceIssueKind::Hash58));
}

void GpodRoundtripTest::artworkExpectations_data() {
    QTest::addColumn<QString>("scenario");
    QTest::newRow("no covers after write") << u"coverless"_s;
    QTest::newRow("last cover removed") << u"remove"_s;
    QTest::newRow("referenced cache empty") << u"truncated"_s;
}

void GpodRoundtripTest::artworkExpectations() {
    QFETCH(QString, scenario);
    QTemporaryDir fake, sources;
    QVERIFY(fake.isValid() && sources.isValid());
    const QDir root(fake.path()), input(sources.path());
    QCOMPARE(seedFakeIPod(root, QFINDTESTDATA("fixtures/SysInfoExtended")), QString{});
    auto plain = trackInput(input, u"No cover"_s, u"plain.mp3"_s, {}, MediaKind::Music);
    plain.artworkFile.clear();
    QVERIFY(putFile(plain.mediaFile, QByteArray(137, 'p')));
    GpodDatabase db;
    QCOMPARE(db.open(root.path(), DatabaseMode::CreateNew, guid), QString{});
    QCOMPARE(db.addTrack(plain).error, QString{});
    quint64 coveredId = 0;
    if (scenario != u"coverless"_s) {
        const auto covered =
            trackInput(input, u"Covered"_s, u"covered.mp3"_s, u"cover.png"_s, MediaKind::Music);
        QVERIFY(putFile(covered.mediaFile, QByteArray(173, 'c')));
        QVERIFY(makeCover(covered.artworkFile, 50));
        const auto added = db.addTrack(covered);
        QCOMPARE(added.error, QString{});
        coveredId = added.dbid;
        QVERIFY(coveredId != 0);
    }
    QCOMPARE(db.write(), QString{});
    db.close();
    const auto art = root.filePath(u"iPod_Control/Artwork"_s);
    QCOMPARE(db.open(root.path()), QString{});
    QCOMPARE(artworkExpected(db.tracks()), coveredId != 0);
    db.close();
    QVERIFY(verifyDevice(root.path(), coveredId ? 2 : 1).ok());
    if (scenario == u"remove"_s) {
        QCOMPARE(db.open(root.path(), DatabaseMode::ReadWrite, guid), QString{});
        QCOMPARE(db.removeTrack(coveredId).error, QString{});
        QCOMPARE(db.write(), QString{});
        db.close();
    }
    if (scenario == u"truncated"_s) {
        const auto cache = QDir(art).filePath(u"F1069_1.ithmb"_s);
        QVERIFY(QFileInfo(cache).size() > 0);
        QVERIFY(putFile(cache, {}));
        const auto report = verifyDevice(root.path(), 2);
        QVERIFY(!report.ok());
        QVERIFY(std::ranges::any_of(report.issues, [coveredId](const auto &issue) {
            return issue.kind == DeviceIssueKind::ArtworkLink && issue.dbid == coveredId;
        }));
        return;
    }
    QVERIFY(verifyDevice(root.path(), 1).ok());
    QVERIFY(QDir(art).removeRecursively());
    QCOMPARE(db.open(root.path()), QString{});
    QVERIFY(!artworkExpected(db.tracks()));
    db.close();
    QVERIFY(verifyDevice(root.path(), 1).ok());
}

void GpodRoundtripTest::refusesWritesWithoutMatchingExtendedGuid() {
    const QTemporaryDir fake;
    QVERIFY(fake.isValid());
    const QDir root(fake.path());
    QCOMPARE(seedFakeIPod(root, QFINDTESTDATA("fixtures/SysInfoExtended")), QString{});
    GpodDatabase db;
    QVERIFY(!db.open(root.path(), DatabaseMode::CreateNew, u"000A27000000F00E"_s).isEmpty());
    QCOMPARE(db.open(root.path(), DatabaseMode::CreateNew, guid), QString{});

    // Text SysInfo retains the valid GUID; it must not authorize an extended-less write.
    QVERIFY(QFile::remove(root.filePath(sysInfoExt)));
    QVERIFY(!db.write().isEmpty());
    db.close();
    QVERIFY(!db.open(root.path(), DatabaseMode::CreateNew, guid).isEmpty());
    QVERIFY(!root.exists(u"iPod_Control/iTunes/iTunesDB"_s));
    QVERIFY(hasIssue(verifyDevice(root.path(), 0), DeviceIssueKind::OpenFailed));
}

void GpodRoundtripTest::playlistRoundtrip() {
    const QTemporaryDir fake, sources;
    QVERIFY(fake.isValid() && sources.isValid());
    const QDir root(fake.path()), input(sources.path());
    QCOMPARE(seedFakeIPod(root, QFINDTESTDATA("fixtures/SysInfoExtended")), QString{});
    const auto first = trackInput(input, u"One"_s, u"one.mp3"_s, u"one.png"_s, MediaKind::Music);
    const auto second = trackInput(input, u"Two"_s, u"two.mp3"_s, u"two.png"_s, MediaKind::Music);
    QVERIFY(putFile(first.mediaFile, QByteArray(137, '1')));
    QVERIFY(putFile(second.mediaFile, QByteArray(173, '2')));
    QVERIFY(makeCover(first.artworkFile, 10));
    QVERIFY(makeCover(second.artworkFile, 50));
    GpodDatabase db;
    QCOMPARE(db.open(root.path(), DatabaseMode::CreateNew, guid), QString{});
    const auto a = db.addTrack(first), b = db.addTrack(second);
    QVERIFY2(a.dbid && b.dbid, qPrintable(a.error + b.error));
    const auto masterId = db.playlists().first().id;
    QVERIFY(!db.setPlaylist(masterId, u"Master"_s, {}).error.isEmpty());
    QVERIFY(!db.removePlaylist(masterId).isEmpty());
    QVERIFY(!db.setPlaylist(0, u"Invalid"_s, {0}).error.isEmpty());
    const QList<quint64> ordered{b.dbid, a.dbid, b.dbid};
    const auto added = db.setPlaylist(0, u"Custom order"_s, ordered);
    QVERIFY2(added.id, qPrintable(added.error));
    const auto empty = db.setPlaylist(0, u"Empty"_s, {});
    QVERIFY2(empty.id, qPrintable(empty.error));
    QCOMPARE(db.write(), QString{});
    db.close();
    QCOMPARE(db.open(root.path(), DatabaseMode::ReadWrite, guid), QString{});
    QCOMPARE(db.playlists().size(), 3);
    QCOMPARE(db.playlists().at(1).id, added.id);
    QCOMPARE(db.playlists().at(1).trackIds, ordered);
    QCOMPARE(db.playlists().at(2).id, empty.id);
    QVERIFY(db.playlists().at(2).trackIds.isEmpty());
    const auto changed = db.setPlaylist(added.id, u"Renamed"_s, {a.dbid, b.dbid});
    QCOMPARE(changed.id, added.id);
    QCOMPARE(changed.error, QString{});
    QCOMPARE(db.removePlaylist(empty.id), QString{});
    QCOMPARE(db.write(), QString{});
    db.close();
    QCOMPARE(db.open(root.path()), QString{});
    QCOMPARE(db.playlists().size(), 2);
    QCOMPARE(db.playlists().at(1).name, u"Renamed"_s);
    QCOMPARE(db.playlists().at(1).trackIds, (QList<quint64>{a.dbid, b.dbid}));
    QVERIFY(!db.removePlaylist(added.id).isEmpty());
    db.close();
    QCOMPARE(db.open(root.path(), DatabaseMode::ReadWrite, guid), QString{});
    QCOMPARE(db.removePlaylist(added.id), QString{});
    QCOMPARE(db.write(), QString{});
    db.close();
    QCOMPARE(db.open(root.path()), QString{});
    QCOMPARE(db.playlists().size(), 1);
    QCOMPARE(db.tracks().size(), 2);
}

void GpodRoundtripTest::refusesWritesWithoutNativeArtwork() {
    const QTemporaryDir fake;
    QVERIFY(fake.isValid());
    const QDir root(fake.path());
    QCOMPARE(seedFakeIPod(root, QFINDTESTDATA("fixtures/SysInfoExtended")), QString{});
    auto raw = readFile(root.filePath(sysInfoExt));
    QVERIFY(parseIdentity(raw, guid).hasNativeArtwork);
    raw.replace("<integer>55</integer>", "<integer>56</integer>");
    QVERIFY(putFile(root.filePath(sysInfoExt), raw));
    QVERIFY(!parseIdentity(raw, guid).hasNativeArtwork);
    GpodDatabase db;
    QVERIFY(!db.open(root.path(), DatabaseMode::CreateNew, guid).isEmpty());
}

void GpodRoundtripTest::refusesUnsafeArtworkPath() {
    const QTemporaryDir fake;
    QVERIFY(fake.isValid());
    const QDir root(fake.path());
    QCOMPARE(seedFakeIPod(root, QFINDTESTDATA("fixtures/SysInfoExtended")), QString{});
    const auto cache = root.filePath(u"iPod_Control/Artwork/F1069_1.ithmb"_s);
    QVERIFY(QFile::link(root.filePath(sysInfoExt), cache));
    GpodDatabase db;
    QVERIFY(!db.open(root.path(), DatabaseMode::CreateNew, guid).isEmpty());
}

QTEST_GUILESS_MAIN(GpodRoundtripTest)
#include "tst_gpod_roundtrip.moc"
