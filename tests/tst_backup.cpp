// SPDX-License-Identifier: GPL-3.0-or-later
#include "backup/backup.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

using namespace iput::core;

namespace {

using namespace Qt::StringLiterals;
const QString db = u"iPod_Control/iTunes/iTunesDB"_s;
const QString artwork = u"iPod_Control/Artwork/ArtworkDB"_s;
const QString thumb = u"iPod_Control/Artwork/F1061_1.ithmb"_s;
const QString otherThumb = u"iPod_Control/Artwork/Other/F1069_2.ITHMB"_s;
const QString device = u"iPod_Control/Device"_s;
const QString media = u"iPod_Control/Music/F00/song.mp3"_s;

bool putFile(const QDir &dir, const QString &relative, const QByteArray &data) {
    const QFileInfo info(dir.filePath(relative));
    QFile file(info.filePath());
    return QDir().mkpath(info.path()) && file.open(QIODevice::WriteOnly) &&
           file.write(data) == data.size() && file.flush();
}

QByteArray readFile(const QDir &dir, const QString &relative) {
    QFile file(dir.filePath(relative));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

// Backdates a file, as media synced before the previous backup.
bool age(const QDir &dir, const QString &relative, qint64 seconds) {
    QFile file(dir.filePath(relative));
    return file.open(QIODevice::ReadWrite) &&
           file.setFileTime(QDateTime::currentDateTime().addSecs(-seconds),
                            QFileDevice::FileModificationTime);
}

// Sums the media bytes read from the device per path.
struct MediaReads {
    QMap<QString, quint64> bytes;
    CountSourceRead counter() {
        return [this](const QString &relative, quint64 n) {
            if (relative.startsWith(u"iPod_Control/Music/"_s))
                bytes[relative] += n;
        };
    }
    quint64 total() const {
        quint64 sum = 0;
        for (const auto n : bytes)
            sum += n;
        return sum;
    }
};

} // namespace

class BackupTest : public QObject {
    Q_OBJECT

private slots:
    void smallBackupAndScopedRestore();
    void initialBackupAndExactRestore();
    void initialBackupProgress();
    void restorePreservesOnDeviceIdentity();
    void corruptBackupCannotBeRestored();
    void verifiesManifestSidecar();
    void roundTripsSidecarWithUnsignedTrackId();
    void refusesPartialCollisionAndNestedBackup();
    void rejectsLinksAndRestorePathConflict();
    void guardedBackupIsNotPublishedAfterInterruption();
    void restoreCanCancelBeforeCommit();
    void restoreSpaceFollowsCopyOrder_data();
    void restoreSpaceFollowsCopyOrder();
    void remountStopsRestoreBeforeDatabaseAndDeletion();
    void remountStopsRestoreBeforeDeletingExtras();
    void incrementalBackupReadsOnlyChangedMedia();
    void legacyFullBackupServesAsBase();
    void countsWorkDown();
    void firstBackupTakesStoredCopies();
    void rejectedCopiesCountOnce();
    void sourceChangeStopsBackup_data();
    void sourceChangeStopsBackup();
};

void BackupTest::incrementalBackupReadsOnlyChangedMedia() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    QVERIFY(QDir().mkpath(temp.filePath(u"backups"_s)));
    const QDir backups(temp.filePath(u"backups"_s));
    const auto kept = u"iPod_Control/Music/F00/kept.mp3"_s;
    const auto changed = u"iPod_Control/Music/F01/changed.mp3"_s;
    const auto deleted = u"iPod_Control/Music/F02/deleted.mp3"_s;
    QVERIFY(putFile(mount, db, "db 1"));
    QVERIFY(putFile(mount, artwork, "artwork"));
    QVERIFY(putFile(mount, kept, QByteArray(4096, 'k')));
    QVERIFY(putFile(mount, changed, QByteArray(2048, 'c')));
    QVERIFY(putFile(mount, deleted, QByteArray(1024, 'd')));
    for (const auto &path : {kept, changed, deleted})
        QVERIFY(age(mount, path, 3600));

    MediaReads first;
    const auto one = backups.filePath(u"1"_s);
    QCOMPARE(createInitialBackup(mount.path(), one, "raw", {}, {}, std::nullopt, first.counter()),
             QString{});
    QCOMPARE(first.total(), quint64(4096 + 2048 + 1024)); // Hashed while copied.

    MediaReads second;
    const auto two = backups.filePath(u"2"_s);
    QMap<QString, BackupProgress> progress;
    QStringList compared;
    const auto report = [&](const BackupProgress &p) {
        progress.insert(p.phase, p);
        if (p.phase == u"compare-base"_s && !p.currentItem.isEmpty())
            compared.append(p.currentItem);
    };
    QCOMPARE(
        createInitialBackup(mount.path(), two, "raw", {}, report, std::nullopt, second.counter()),
        QString{});
    QCOMPARE(second.total(), quint64(0));
    QVERIFY(compared.contains(kept));
    QVERIFY(progress.value(u"find-base"_s).bytesRead > 0);
    QCOMPARE(progress.value(u"copy"_s).bytesRead, quint64(4 + 7)); // DB and artwork only.
    QCOMPARE(verifyBackup(two), QString{});
    QCOMPARE(readFile(QDir(two), kept), QByteArray(4096, 'k'));

    QVERIFY(putFile(mount, db, "db 2"));
    QVERIFY(putFile(mount, changed, QByteArray(2048, 'C')));
    QVERIFY(age(mount, changed, 1800));
    QVERIFY(QFile::remove(mount.filePath(deleted)));
    MediaReads third;
    const auto three = backups.filePath(u"3"_s);
    QCOMPARE(createInitialBackup(mount.path(), three, "raw", {}, {}, std::nullopt, third.counter()),
             QString{});
    QCOMPARE(third.bytes.keys(), QStringList{changed});
    QCOMPARE(verifyBackup(three), QString{});
    QCOMPARE(readFile(QDir(three), changed), QByteArray(2048, 'C'));
    QCOMPARE(readFile(QDir(three), db), QByteArray("db 2"));
    QVERIFY(!QDir(three).exists(deleted));
    QCOMPARE(readFile(QDir(two), deleted), QByteArray(1024, 'd'));
    QCOMPARE(readFile(QDir(two), changed), QByteArray(2048, 'c'));
    QCOMPARE(verifyBackup(two), QString{});

    QVERIFY(putFile(mount, kept, "overwritten"));
    QVERIFY(putFile(mount, deleted, "returned"));
    QVERIFY(QFile::remove(mount.filePath(changed)));
    QCOMPARE(restoreBackup(three, mount.path()), QString{});
    QCOMPARE(readFile(mount, kept), QByteArray(4096, 'k'));
    QCOMPARE(readFile(mount, changed), QByteArray(2048, 'C'));
    QCOMPARE(readFile(mount, db), QByteArray("db 2"));
    QVERIFY(!mount.exists(deleted));
}

void BackupTest::countsWorkDown() {
    QCOMPARE(backupWork(100, 30), (BackupWork{70, 70 + 60 + 100}));
    QCOMPARE(backupWork(100, 300), (BackupWork{0, 200 + 100}));
    BackupCountdown work(backupWork(100, 30));
    work.beginItem(70, false);
    work.readDevice(50);
    QCOMPARE(work.left(), (BackupWork{20, 230}));
    work.readDevice(50); // It grew. That takes nothing from the other files.
    work.usedDisk(1000);
    QCOMPARE(work.left(), (BackupWork{0, 160}));
    work.endItem();
    QCOMPARE(work.left(), (BackupWork{0, 160}));
    work.beginItem(30, true);
    work.usedDisk(30);
    QCOMPARE(work.left(), (BackupWork{0, 130}));
    work.localCopyRejected(); // Now it has to come from the iPod after all.
    QCOMPARE(work.left(), (BackupWork{30, 130}));
    work.localCopyRejected();
    QCOMPARE(work.left(), (BackupWork{30, 130}));
    work.readDevice(30);
    work.endItem();
    QCOMPARE(work.left(), backupCheckWork(100));
}

// A copy that turns out to be another file is read again from the iPod. The bar must not count
// that file twice, and what is left must include the second read.
void BackupTest::rejectedCopiesCountOnce() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s)), staged(temp.filePath(u"staged"_s));
    constexpr qint64 mb = 1024 * 1024;
    const QMap<QString, qint64> sizes{
        {u"a.mp3"_s, 3 * mb}, {u"b.mp3"_s, 5 * mb}, {u"c.mp3"_s, 2 * mb}, {u"d.mp3"_s, 4 * mb}};
    QMap<QString, StoredCopy> copies;
    quint64 total = 0;
    for (auto it = sizes.cbegin(); it != sizes.cend(); ++it) {
        const QByteArray bytes(it.value(), it.key().front().toLatin1());
        QVERIFY(putFile(mount, u"iPod_Control/Music/F00/"_s + it.key(), bytes));
        QVERIFY(putFile(staged, it.key(), bytes));
        total += quint64(it.value());
        if (it.key() != u"d.mp3")
            copies.insert(u"ipod_control/music/f00/"_s + it.key(),
                          {QCryptographicHash::hash(bytes, QCryptographicHash::Sha256),
                           staged.filePath(it.key())});
    }
    QVERIFY(putFile(staged, u"b.mp3"_s, QByteArray(5 * mb, '?'))); // Same size, other bytes.
    QVERIFY(QFile::remove(staged.filePath(u"c.mp3"_s)));
    QVERIFY(putFile(mount, db, "db"));
    total += 2;

    QList<BackupProgress> copy, check;
    const auto backup = temp.filePath(u"backup"_s);
    // Each report comes only after a while, so make every chunk and check take that long.
    const auto slow = [] { QThread::msleep(101); };
    QCOMPARE(createInitialBackup(
                 mount.path(), backup, {},
                 [&] {
                     slow();
                     return QString{};
                 },
                 [&](const BackupProgress &p) {
                     if (p.phase == u"copy")
                         copy.append(p);
                     if (p.phase == u"verify")
                         check.append(p);
                 },
                 std::nullopt, [&](const QString &, quint64) { slow(); },
                 [&](const MountedFileGeneration &file) -> std::optional<StoredCopy> {
                     const auto found = copies.constFind(file.path);
                     return found == copies.cend() ? std::nullopt : std::optional(*found);
                 }),
             QString{});
    QVERIFY(!copy.isEmpty() && !check.isEmpty());
    // Expected from local copies: a, b and c.
    QCOMPARE(copy.first().left, std::optional(backupWork(total, 10 * mb)));
    quint64 finished = 0, done = 0;
    QString item;
    bool sawSecondRead = false;
    for (const auto &p : std::as_const(copy)) {
        if (!p.currentItem.isEmpty() && p.currentItem != item) {
            finished += quint64(sizes.value(QFileInfo(item).fileName()));
            item = p.currentItem;
        }
        const auto size = quint64(sizes.value(QFileInfo(item).fileName()));
        QVERIFY2(p.bytesDone <= finished + size + 2, qPrintable(item));
        QVERIFY(p.bytesDone >= done);
        done = p.bytesDone;
        QVERIFY(p.left);
        // b: tried locally, and now 5 MB more to read than expected.
        sawSecondRead |= item.endsWith(u"b.mp3") && p.left->deviceBytes > quint64(5 * mb) + 2;
    }
    QVERIFY(sawSecondRead);
    QCOMPARE(done, total);
    QCOMPARE(copy.last().bytesRead, quint64(5 + 2 + 4) * mb + 2);
    QCOMPARE(copy.last().left, std::optional(backupCheckWork(total)));
    QCOMPARE(check.first().left, std::optional(backupCheckWork(total)));
    QCOMPARE(check.last().left, std::optional(BackupWork{}));
    QCOMPARE(check.last().diskBytes, total);
}

void BackupTest::firstBackupTakesStoredCopies() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s)), staged(temp.filePath(u"staged"_s));
    const auto song = [](const QString &name) { return u"iPod_Control/Music/F00/"_s + name; };
    const QMap<QString, QByteArray> originals{
        {song(u"good.mp3"_s), QByteArray(3 * 1024 * 1024, 'g')},
        {song(u"edited.mp3"_s), QByteArray(4096, 'e')},
        {song(u"damaged.mp3"_s), QByteArray(2048, 'd')},
        {song(u"deleted.mp3"_s), QByteArray(1024, 'x')},
        {song(u"unknown.mp3"_s), QByteArray(512, 'u')},
        {artwork, "artwork"},
        {db, "database"}};
    QMap<QString, StoredCopy> copies;
    for (auto it = originals.cbegin(); it != originals.cend(); ++it) {
        QVERIFY(putFile(mount, it.key(), it.value()));
        const auto name = QFileInfo(it.key()).fileName();
        QVERIFY(putFile(staged, name, it.value()));
        if (!name.startsWith(u"unknown"))
            copies.insert(it.key().toCaseFolded(),
                          {QCryptographicHash::hash(it.value(), QCryptographicHash::Sha256),
                           staged.filePath(name)});
    }
    // Between the import and the backup.
    QVERIFY(putFile(staged, u"edited.mp3"_s, "new tags" + QByteArray(4096, 'e')));
    QVERIFY(putFile(staged, u"damaged.mp3"_s, QByteArray(2047, 'd') + '?'));
    QVERIFY(QFile::remove(staged.filePath(u"deleted.mp3"_s)));
    // Never asked for, even if someone offers one.
    QVERIFY(putFile(staged, u"iTunesDB"_s, "another database"));

    MediaReads reads;
    quint64 bytesRead = 0;
    const auto backup = temp.filePath(u"backup"_s);
    QCOMPARE(createInitialBackup(
                 mount.path(), backup, "raw", {},
                 [&](const BackupProgress &p) {
                     if (p.phase == u"copy"_s)
                         bytesRead = p.bytesRead;
                     QVERIFY(p.bytesDone <= p.bytesTotal);
                 },
                 std::nullopt, reads.counter(),
                 [&](const MountedFileGeneration &file) -> std::optional<StoredCopy> {
                     const auto copy = copies.constFind(file.path);
                     return copy == copies.cend() ? std::nullopt : std::optional(*copy);
                 }),
             QString{});
    QVERIFY(!reads.bytes.contains(song(u"good.mp3"_s)));
    QCOMPARE(reads.total(), quint64(4096 + 2048 + 1024 + 512)); // Each of the others once.
    QCOMPARE(bytesRead, reads.total() + 7 + 8);                 // And artwork and the database.
    QCOMPARE(verifyBackup(backup), QString{});
    const auto exact = [&](const QDir &where) {
        for (auto it = originals.cbegin(); it != originals.cend(); ++it)
            if (readFile(where, it.key()) != it.value())
                return it.key();
        return QString{};
    };
    QCOMPARE(exact(QDir(backup)), QString{});

    // Staged files are edited in place later. The backup must not follow.
    const auto good = staged.filePath(u"good.mp3"_s);
    QVERIFY(FileGeneration::read(good)->inode !=
            FileGeneration::read(QDir(backup).filePath(song(u"good.mp3"_s)))->inode);
    QFile edit(good);
    QVERIFY(edit.open(QIODevice::ReadWrite));
    QCOMPARE(edit.write("edited in place"), 15);
    edit.close();
    QCOMPARE(exact(QDir(backup)), QString{});
    QCOMPARE(verifyBackup(backup), QString{});

    for (auto it = originals.cbegin(); it != originals.cend(); ++it)
        QVERIFY(putFile(mount, it.key(), "lost"));
    QCOMPARE(restoreBackup(backup, mount.path()), QString{});
    QCOMPARE(exact(mount), QString{});
}

void BackupTest::sourceChangeStopsBackup_data() {
    QTest::addColumn<QString>("when");
    QTest::newRow("while it is copied") << u"during"_s;
    QTest::newRow("after it was copied") << u"after"_s;
    QTest::newRow("before it is copied") << u"before"_s;
    QTest::newRow("removed after it was copied") << u"removed"_s;
    QTest::newRow("after its stored copy was taken") << u"stored"_s;
}

// One read can't be compared with a second one, so size and time must show any change.
void BackupTest::sourceChangeStopsBackup() {
    QFETCH(QString, when);
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s)), staged(temp.filePath(u"staged"_s));
    const auto first = u"iPod_Control/Music/F00/a.mp3"_s, last = u"iPod_Control/Music/F01/b.mp3"_s;
    const QByteArray bytes(2 * 1024 * 1024, 'a');
    QVERIFY(putFile(mount, db, "database"));
    QVERIFY(putFile(mount, first, bytes));
    QVERIFY(putFile(mount, last, QByteArray(1024, 'b')));
    for (const auto &path : {db, first, last})
        QVERIFY(age(mount, path, 3600));
    QVERIFY(putFile(staged, u"a.mp3"_s, bytes));
    const auto change = [&] { return putFile(mount, first, QByteArray(bytes.size(), 'z')); };
    bool changed = false;
    const CountSourceRead hook = [&](const QString &relative, quint64) {
        if (changed)
            return;
        if (when == u"during" && relative == first)
            changed = change();
        else if ((when == u"after" || when == u"stored") && relative == last)
            changed = change();
        else if (when == u"removed" && relative == last)
            changed = QFile::remove(mount.filePath(first));
        else if (when == u"before" && relative == first)
            changed = putFile(mount, last, QByteArray(1024, 'z'));
    };
    const FindStoredCopy stored =
        [&](const MountedFileGeneration &file) -> std::optional<StoredCopy> {
        if (when != u"stored" || file.path != first.toCaseFolded())
            return std::nullopt;
        return StoredCopy{QCryptographicHash::hash(bytes, QCryptographicHash::Sha256),
                          staged.filePath(u"a.mp3"_s)};
    };
    const auto backup = temp.filePath(u"backup"_s);
    const auto error =
        createInitialBackup(mount.path(), backup, "raw", {}, {}, std::nullopt, hook, stored);
    QVERIFY(changed);
    QVERIFY2(!error.isEmpty(), "A backup of a changing iPod must not be published");
    QVERIFY(!QFileInfo::exists(backup));
}

void BackupTest::legacyFullBackupServesAsBase() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    QVERIFY(QDir().mkpath(temp.filePath(u"backups"_s)));
    const QDir backups(temp.filePath(u"backups"_s));
    const auto old = u"iPod_Control/Music/F00/old.mp3"_s;
    const auto recent = u"iPod_Control/Music/F01/recent.mp3"_s;
    QVERIFY(putFile(mount, db, "db"));
    QVERIFY(putFile(mount, old, QByteArray(4096, 'o')));
    QVERIFY(putFile(mount, recent, QByteArray(1024, 'r')));
    QVERIFY(age(mount, old, 3 * 86400));
    QVERIFY(age(mount, recent, 3600));
    const auto legacy = backups.filePath(u"legacy"_s);
    QCOMPARE(createInitialBackup(mount.path(), legacy, "raw"), QString{});
    // A backup written before stats were recorded.
    QFile manifest(QDir(legacy).filePath(u"manifest.json"_s));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    auto saved = QJsonDocument::fromJson(manifest.readAll()).object();
    manifest.close();
    QVERIFY(saved.contains(u"files"_s));
    saved.remove(u"files"_s);
    QVERIFY(manifest.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QVERIFY(manifest.write(QJsonDocument(saved).toJson()) > 0);
    manifest.close();
    QCOMPARE(verifyBackup(legacy), QString{});

    MediaReads reads;
    const auto next = backups.filePath(u"next"_s);
    QCOMPARE(createInitialBackup(mount.path(), next, "raw", {}, {}, std::nullopt, reads.counter()),
             QString{});
    QCOMPARE(reads.bytes.keys(), QStringList{recent});
    QCOMPARE(verifyBackup(next), QString{});
    QCOMPARE(readFile(QDir(next), old), QByteArray(4096, 'o'));

    // Another device's backup is never a base.
    MediaReads other;
    QCOMPARE(createInitialBackup(mount.path(), backups.filePath(u"other"_s), "other raw", {}, {},
                                 std::nullopt, other.counter()),
             QString{});
    QCOMPARE(other.total(), quint64(4096 + 1024));
}

void BackupTest::restorePreservesOnDeviceIdentity() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    const auto extended = device + u"/SysInfoExtended"_s;
    QVERIFY(putFile(mount, db, "old db"));
    QVERIFY(putFile(mount, extended, "original identity"));
    const QDir backup(temp.filePath(u"initial"_s));
    QCOMPARE(createInitialBackup(mount.path(), backup.path()), QString{});
    QVERIFY(putFile(mount, db, "new db"));
    QVERIFY(putFile(mount, extended, "changed identity"));
    QVERIFY(!restoreBackup(backup.path(), mount.path(), {}, {}, {}, true).isEmpty());
    QCOMPARE(readFile(mount, db), QByteArray("new db"));
    QCOMPARE(readFile(mount, extended), QByteArray("changed identity"));
    QVERIFY(putFile(mount, extended, "original identity"));
    QCOMPARE(restoreBackup(backup.path(), mount.path(), {}, {}, {}, true), QString{});
    QCOMPARE(readFile(mount, extended), QByteArray("original identity"));
    QCOMPARE(readFile(mount, db), QByteArray("old db"));
}

void BackupTest::smallBackupAndScopedRestore() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    QVERIFY(putFile(mount, db, "old db"));
    QVERIFY(putFile(mount, artwork, "old artwork"));
    const QByteArray thumbBytes("\0\xff\0", 3);
    QVERIFY(putFile(mount, thumb, thumbBytes));
    QVERIFY(putFile(mount, otherThumb, "additional cache"));
    QVERIFY(putFile(mount, device + u"/Extras/marker"_s, "original device file"));
    QVERIFY(putFile(mount, media, "old song"));
    QVERIFY(putFile(mount, u"iPod_Control/iTunes/Play Counts"_s, "counts"));

    const QDir backup(temp.filePath(u"small"_s));
    QCOMPARE(createSmallBackup(mount.path(), backup.path()), QString{});
    QCOMPARE(verifyBackup(backup.path()), QString{});
    QVERIFY(!QFileInfo::exists(backup.path() + u".partial"_s));
    QCOMPARE(readFile(backup, db), QByteArray("old db"));
    QCOMPARE(readFile(backup, artwork), QByteArray("old artwork"));
    QCOMPARE(readFile(backup, thumb), thumbBytes);
    QCOMPARE(readFile(backup, otherThumb), QByteArray("additional cache"));
    QCOMPARE(readFile(backup, device + u"/Extras/marker"_s), QByteArray("original device file"));
    QVERIFY(!backup.exists(media));

    const auto extraThumb = u"iPod_Control/Artwork/F1055_2.ithmb"_s;
    QVERIFY(putFile(mount, db, "new db"));
    QVERIFY(putFile(mount, media, "new song"));
    QVERIFY(putFile(mount, thumb, "new bytes"));
    QVERIFY(putFile(mount, extraThumb, "late cache"));
    QVERIFY(putFile(mount, device + u"/SysInfoExtended"_s, "late identity"));
    QVERIFY(QFile::remove(mount.filePath(u"iPod_Control/iTunes/Play Counts"_s)));
    QCOMPARE(restoreBackup(backup.path(), mount.path()), QString{});
    QCOMPARE(readFile(mount, db), QByteArray("old db"));
    QCOMPARE(readFile(mount, thumb), thumbBytes);
    QCOMPARE(readFile(mount, media), QByteArray("new song"));
    QCOMPARE(readFile(mount, u"iPod_Control/iTunes/Play Counts"_s), QByteArray("counts"));
    QVERIFY(!mount.exists(extraThumb));
    QVERIFY(!mount.exists(device + u"/SysInfoExtended"_s));
}

void BackupTest::initialBackupAndExactRestore() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    QVERIFY(putFile(mount, db, "old db"));
    QVERIFY(putFile(mount, media, "old song"));
    QVERIFY(mount.mkpath(device + u"/empty"_s));
    QVERIFY(putFile(mount, u"notes.txt"_s, "outside control"));
    const QByteArray capture("raw\0xml", 7);
    const QDir backup(temp.filePath(u"initial"_s));
    QCOMPARE(createInitialBackup(mount.path(), backup.path(), capture), QString{});
    QCOMPARE(verifyBackup(backup.path()), QString{});
    QCOMPARE(readFile(backup, u"SysInfoExtended"_s), capture);
    QCOMPARE(readFile(backup, media), QByteArray("old song"));
    QVERIFY(backup.exists(device + u"/empty"_s));
    QVERIFY(!backup.exists(u"notes.txt"_s));

    QVERIFY(putFile(mount, db, "new db"));
    QVERIFY(QFile::remove(mount.filePath(media)));
    QVERIFY(mount.rmdir(device + u"/empty"_s));
    const auto extra = u"iPod_Control/Music/F99/new.mp3"_s;
    QVERIFY(putFile(mount, extra, "extra"));
    QCOMPARE(restoreBackup(backup.path(), mount.path()), QString{});
    QCOMPARE(readFile(mount, db), QByteArray("old db"));
    QCOMPARE(readFile(mount, media), QByteArray("old song"));
    QCOMPARE(readFile(mount, u"notes.txt"_s), QByteArray("outside control"));
    QVERIFY(mount.exists(device + u"/empty"_s));
    QVERIFY(!mount.exists(extra));
    QVERIFY(!mount.exists(u"iPod_Control/Music/F99"_s));
    QVERIFY(!mount.exists(device + u"/SysInfoExtended"_s));
}

void BackupTest::initialBackupProgress() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    const QByteArray song(3 * 1024 * 1024, 'x');
    const QByteArray capture("raw capture");
    QVERIFY(putFile(mount, db, "db"));
    QVERIFY(putFile(mount, media, song));
    QVERIFY(putFile(mount, artwork, {}));
    const auto backup = temp.filePath(u"backup"_s);
    QMap<QString, QList<BackupProgress>> phases;
    QStringList order;
    const ReportBackup report = [&](const BackupProgress &p) {
        phases[p.phase].append(p);
        if (order.isEmpty() || order.last() != p.phase)
            order.append(p.phase);
    };
    QCOMPARE(createInitialBackup(mount.path(), backup, capture, {}, report), QString());
    QCOMPARE(order, (QStringList{u"list"_s, u"inspect-source"_s, u"find-base"_s, u"copy"_s,
                                 u"list"_s, u"verify"_s, u"publish"_s}));
    const auto assertPhase = [&](const QString &phase, quint32 files, quint64 bytes) {
        const auto updates = phases.value(phase);
        QVERIFY(!updates.isEmpty());
        QCOMPARE(updates.first().itemsDone, 0);
        QCOMPARE(updates.first().bytesDone, 0);
        quint32 itemsDone = 0;
        quint64 bytesDone = 0;
        bool chunk = false;
        for (const auto &p : updates) {
            QCOMPARE(p.itemsTotal, files);
            QCOMPARE(p.bytesTotal, bytes);
            QVERIFY(itemsDone <= p.itemsDone && p.itemsDone <= files);
            QVERIFY(bytesDone <= p.bytesDone && p.bytesDone <= bytes);
            itemsDone = p.itemsDone;
            bytesDone = p.bytesDone;
            chunk |= p.currentItem == media && bytesDone > 0 && bytesDone < quint64(song.size());
        }
        QVERIFY(chunk);
        QCOMPARE(itemsDone, files);
        QCOMPARE(bytesDone, bytes);
        QVERIFY(updates.last().currentItem.isEmpty());
    };
    const auto bytes = song.size() + 2 + capture.size();
    assertPhase(u"copy"_s, 4, bytes);
    assertPhase(u"verify"_s, 4, bytes);
    QCOMPARE(phases[u"copy"_s].last().bytesRead, quint64(song.size() + 2));
    phases.clear();
    QCOMPARE(verifyInitialBackup(backup, {}, nullptr, report), QString());
    QCOMPARE(phases.keys(), (QStringList{u"list"_s, u"verify"_s}));
    assertPhase(u"verify"_s, 4, bytes);
}

void BackupTest::corruptBackupCannotBeRestored() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    QVERIFY(putFile(mount, db, "old"));
    const QDir backup(temp.filePath(u"backup"_s));
    QCOMPARE(createInitialBackup(mount.path(), backup.path()), QString{});
    QVERIFY(putFile(backup, db, "bad")); // Same byte count, different digest.
    QVERIFY(!verifyBackup(backup.path()).isEmpty());
    QVERIFY(putFile(mount, db, "live"));
    QVERIFY(!restoreBackup(backup.path(), mount.path()).isEmpty());
    QCOMPARE(readFile(mount, db), QByteArray("live"));
}

void BackupTest::verifiesManifestSidecar() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    const QDir backup(temp.filePath(u"backup"_s));
    const auto sidecar = u"iput-state.json"_s;
    const auto manifest = u"manifest.json"_s;
    QVERIFY(putFile(mount, db, "database"));
    QCOMPARE(createInitialBackup(mount.path(), backup.path(), "raw"), QString{});
    const auto addSidecar = [&](const QByteArray &bytes) {
        auto saved = QJsonDocument::fromJson(readFile(backup, manifest)).object();
        auto entries = saved.value(u"entries"_s).toObject();
        entries.insert(sidecar,
                       QString::fromLatin1(
                           QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()));
        saved.insert(u"entries"_s, entries);
        return putFile(backup, sidecar, bytes) &&
               putFile(backup, manifest, QJsonDocument(saved).toJson());
    };
    const QByteArray valid = R"({"format":1,"deviceState":{},"lastSync":{},"mounts":{}})";
    QVERIFY(addSidecar(valid));
    QCOMPARE(verifyBackup(backup.path()), QString{});
    QCOMPARE(verifyInitialBackup(backup.path()), QString{});
    QCOMPARE(restoreBackup(backup.path(), mount.path()), QString{});
    QVERIFY(!mount.exists(sidecar));
    QVERIFY(putFile(backup, sidecar, valid + ' '));
    QVERIFY(!verifyBackup(backup.path()).isEmpty());
    for (
        const QByteArray invalid :
        {QByteArray("not JSON"),
         QByteArray(R"({"format":2,"deviceState":{},"lastSync":{},"mounts":{}})"),
         QByteArray(
             R"({"format":1,"deviceState":{},"lastSync":{"Music/A.mp3":{"dbid":"0","fingerprint":"ff"}},"mounts":{}})")}) {
        QVERIFY(addSidecar(invalid));
        const auto error = u"Backup backup has an unreadable iput-state.json"_s;
        QCOMPARE(verifyBackup(backup.path()), error);
        QCOMPARE(verifyInitialBackup(backup.path()), error);
    }
}

void BackupTest::roundTripsSidecarWithUnsignedTrackId() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    const auto backup = temp.filePath(u"backup"_s);
    const auto track = u"Music/song.mp3"_s;
    const quint64 id = 11598758528483558779ull;
    const BackupState state{
        {{u"LastSync"_s, u"123"_s}}, {{track, {id, "\xab"}}}, {{u"Music"_s, true}}};
    QVERIFY(putFile(mount, db, "old database"));
    QCOMPARE(createSmallBackup(mount.path(), backup, {}, state), QString{});
    QCOMPARE(verifyBackup(backup), QString{});
    QVERIFY(putFile(mount, db, "new database"));
    std::optional<BackupState> restored;
    QCOMPARE(
        restoreBackup(backup, mount.path(), {}, {}, {}, false, BackupScope::Database, &restored),
        QString{});
    QVERIFY(restored);
    QCOMPARE(restored->deviceState, state.deviceState);
    QCOMPARE(restored->lastSync.value(track).dbid, id);
    QCOMPARE(restored->lastSync.value(track).fingerprint, QByteArray("\xab"));
    QCOMPARE(restored->mounts, state.mounts);
    QCOMPARE(readFile(mount, db), QByteArray("old database"));
    QVERIFY(!mount.exists(u"iput-state.json"_s));
}

void BackupTest::refusesPartialCollisionAndNestedBackup() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    QVERIFY(putFile(mount, db, "db"));
    const auto dest = temp.filePath(u"backup"_s);
    QVERIFY(putFile(QDir(dest + u".partial"_s), u"keep"_s, "interrupted"));
    QVERIFY(!createSmallBackup(mount.path(), dest).isEmpty());
    QVERIFY(!QFileInfo::exists(dest));
    QCOMPARE(readFile(QDir(dest + u".partial"_s), u"keep"_s), QByteArray("interrupted"));
    QVERIFY(!createSmallBackup(mount.path(), mount.filePath(u"backup"_s)).isEmpty());
    QVERIFY(!mount.exists(u"backup.partial"_s));
}

void BackupTest::rejectsLinksAndRestorePathConflict() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"ipod"_s));
    QVERIFY(putFile(mount, db, "db"));
    const auto link = mount.filePath(u"iPod_Control/link"_s);
    QVERIFY(QFile::link(mount.filePath(db), link));
    const auto dest = temp.filePath(u"backup"_s);
    QVERIFY(!createInitialBackup(mount.path(), dest).isEmpty());
    QVERIFY(QFile::remove(link));
    QCOMPARE(createInitialBackup(mount.path(), dest), QString{});
    QVERIFY(QFile::remove(mount.filePath(db)));
    QVERIFY(mount.mkdir(db));
    QVERIFY(!restoreBackup(dest, mount.path()).isEmpty());
    QVERIFY(QFileInfo(mount.filePath(db)).isDir());
}

void BackupTest::guardedBackupIsNotPublishedAfterInterruption() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"device"_s));
    QVERIFY(putFile(mount, db, "old database"));
    const auto destination = temp.filePath(u"backup"_s);
    for (const auto &reason : {u"Cancelled"_s, u"Mount changed"_s}) {
        const auto result = createInitialBackup(mount.path(), destination, "raw", [&] {
            return QFileInfo::exists(destination + u".partial/iPod_Control"_s) ? reason : QString();
        });
        QCOMPARE(result, reason);
        QVERIFY(!QFileInfo::exists(destination));
        QVERIFY(QDir(destination + u".partial"_s).removeRecursively());
        QCOMPARE(readFile(mount, db), QByteArray("old database"));
    }
}

void BackupTest::restoreCanCancelBeforeCommit() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"device"_s));
    QVERIFY(putFile(mount, db, "old database"));
    const auto backup = temp.filePath(u"backup"_s);
    QCOMPARE(createInitialBackup(mount.path(), backup), QString{});
    QVERIFY(putFile(mount, db, "current database"));
    QVERIFY(putFile(mount, media, "keep"));
    QCOMPARE(restoreBackup(backup, mount.path(), {}, [] { return u"Cancelled"_s; }),
             u"Cancelled"_s);
    QCOMPARE(readFile(mount, db), QByteArray("current database"));
    QCOMPARE(readFile(mount, media), QByteArray("keep"));
    // A request received after commit began must not interrupt device writes.
    bool committing = false;
    QCOMPARE(restoreBackup(
                 backup, mount.path(), {},
                 [&] {
                     committing = true;
                     return QString();
                 },
                 [&] { return committing ? u"Cancelled"_s : QString(); }),
             QString{});
    QVERIFY(committing);
    QCOMPARE(readFile(mount, db), QByteArray("old database"));
    QVERIFY(!mount.exists(media));
}

void BackupTest::restoreSpaceFollowsCopyOrder_data() {
    QTest::addColumn<int>("oldArtwork");
    QTest::addColumn<int>("newArtwork");
    QTest::addColumn<int>("free");
    QTest::addColumn<bool>("allowed");
    QTest::newRow("unchanged database still needs a temporary copy") << 10 << 10 << 20 << false;
    QTest::newRow("earlier copy releases space for database last") << 100 << 10 << 20 << true;
    QTest::newRow("exact peak fits") << 90 << 10 << 20 << true;
    QTest::newRow("one byte short of peak") << 89 << 10 << 20 << false;
    QTest::newRow("replacement only counts after its own copy") << 100 << 100 << 20 << false;
}

void BackupTest::restoreSpaceFollowsCopyOrder() {
    QFETCH(int, oldArtwork);
    QFETCH(int, newArtwork);
    QFETCH(int, free);
    QFETCH(bool, allowed);
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"device"_s));
    const auto backup = temp.filePath(u"backup"_s);
    const QByteArray database(100, 'd');
    const QByteArray backupArtwork(newArtwork, 'b'), liveArtwork(oldArtwork, 'l');
    QVERIFY(putFile(mount, db, database));
    QVERIFY(putFile(mount, media, QByteArray(200, 'm'))); // Unchanged ordinary entry.
    QVERIFY(putFile(mount, artwork, backupArtwork));
    QCOMPARE(createInitialBackup(mount.path(), backup), QString{});
    QVERIFY(putFile(mount, artwork, liveArtwork));
    bool committing = false;
    const auto result = restoreBackup(
        backup, mount.path(), {},
        [&] {
            committing = true;
            return QString{};
        },
        {}, false, BackupScope::Full, nullptr, [&](const QString &) { return free; });
    QCOMPARE(committing, allowed);
    if (allowed)
        QCOMPARE(result, QString{});
    else
        QVERIFY2(result.startsWith(u"Not enough space to restore"_s), qPrintable(result));
    QCOMPARE(readFile(mount, artwork), allowed ? backupArtwork : liveArtwork);
    QCOMPARE(readFile(mount, db), database);
}

void BackupTest::remountStopsRestoreBeforeDatabaseAndDeletion() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"device"_s));
    QVERIFY(putFile(mount, db, "old database"));
    QVERIFY(putFile(mount, media, "old song"));
    const auto backup = temp.filePath(u"backup"_s);
    QCOMPARE(createInitialBackup(mount.path(), backup), QString{});
    QVERIFY(putFile(mount, db, "current database"));
    QVERIFY(putFile(mount, media, "current song"));
    const auto extra = u"iPod_Control/extra"_s;
    QVERIFY(putFile(mount, extra, "keep"));
    QCOMPARE(restoreBackup(backup, mount.path(),
                           [&] {
                               return readFile(mount, media) == "old song" ? u"Mount changed"_s
                                                                           : QString();
                           }),
             u"Mount changed"_s);
    QCOMPARE(readFile(mount, db), QByteArray("current database"));
    QCOMPARE(readFile(mount, extra), QByteArray("keep"));
}

void BackupTest::remountStopsRestoreBeforeDeletingExtras() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"device"_s));
    QVERIFY(putFile(mount, db, "old database"));
    const auto backup = temp.filePath(u"backup"_s);
    QCOMPARE(createInitialBackup(mount.path(), backup), QString{});
    QVERIFY(putFile(mount, db, "current database"));
    QVERIFY(putFile(mount, media, "keep"));
    QCOMPARE(restoreBackup(backup, mount.path(),
                           [&] {
                               return readFile(mount, db) == "old database" ? u"Mount changed"_s
                                                                            : QString();
                           }),
             u"Mount changed"_s);
    QCOMPARE(readFile(mount, media), QByteArray("keep"));
}

QTEST_GUILESS_MAIN(BackupTest)
#include "tst_backup.moc"
