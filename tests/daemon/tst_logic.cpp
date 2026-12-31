// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic.h"
#include "iput-dbus-contract.h"
#include "presentation.h"
#include "settings.h"
#include "work.h"
#include "job-object.h"
#include "service.h"
#include "daemon-launch.h"
#include "backup/backup.h"
#include "device/gpod_database.h"
#include "device/verify_device.h"
#include "staging/staging_path.h"
#include "media/conversion_cache.h"
#include "../media/ffmpeg_fixture.h"
#include "../support/play-counts.h"
#include "../support/play-history.h"
#include "history/play_history.h"
#include "library/sqlite_store.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QProcess>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <cstdlib>
#include <fcntl.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace Qt::StringLiterals;
using namespace iput::daemon;
using namespace iput::core;

namespace {
QByteArray syntheticMountRoot;
}

extern "C" int __real_statx(int, const char *, int, unsigned, struct statx *);
extern "C" int __wrap_statx(int directory, const char *path, int flags, unsigned mask,
                            struct statx *info) {
    const auto result = __real_statx(directory, path, flags, mask, info);
    if (result == 0 && !syntheticMountRoot.isEmpty()) {
        // Only this test's directory acts as a mount root. Keep the kernel's real mount ID,
        // including when MountHandle addresses it through its open descriptor.
        char *canonical = ::realpath(path, nullptr);
        if (canonical && syntheticMountRoot == canonical)
            info->stx_attributes |= STATX_ATTR_MOUNT_ROOT;
        std::free(canonical);
    }
    return result;
}

namespace {
class SyntheticMountRoot {
public:
    explicit SyntheticMountRoot(const QString &path) {
        syntheticMountRoot = QFile::encodeName(QFileInfo(path).canonicalFilePath());
    }
    ~SyntheticMountRoot() { syntheticMountRoot.clear(); }
};

QDBusMessage waitForOwnLibrary(const QDBusConnection &server) {
    const auto name = u"logic-library-client"_s;
    const auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
    const auto disconnect = qScopeGuard([&] { QDBusConnection::disconnectFromBus(name); });
    return iput::test::waitForLibrary(client, server.baseService());
}

void countRootScans(Service &service, const QDBusConnection &bus, qsizetype &count) {
    // JobAdded carries only the path. Snapshot the properties while the job
    // is still registered, rather than looking up the path after the test waits.
    QObject::connect(
        &service, &Service::JobAdded, &service,
        [bus, &count](const QDBusObjectPath &path) {
            const auto *job = qobject_cast<JobObject *>(bus.objectRegisteredAt(path.path()));
            QVERIFY(job);
            const auto kind = job->property("Kind").toString();
            const auto device = job->property("Device").value<QDBusObjectPath>();
            if (kind == u"scan"_s && device == noObject())
                ++count;
        },
        Qt::DirectConnection);
}

bool writeBytes(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) &&
           file.write(bytes) == bytes.size();
}

// Sees every open and read of the iPod's media files, by any function and any process.
class MediaWatch {
public:
    explicit MediaWatch(const QString &music) : m_fd(inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {
        QDirIterator it(music, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const auto path = it.next();
            m_folders.insert(inotify_add_watch(m_fd, QFile::encodeName(path).constData(),
                                               IN_OPEN | IN_ACCESS | IN_CLOSE),
                             path);
        }
    }
    ~MediaWatch() { ::close(m_fd); }
    MediaWatch(const MediaWatch &) = delete;
    MediaWatch &operator=(const MediaWatch &) = delete;
    bool valid() const { return m_fd >= 0 && !m_folders.isEmpty() && !m_folders.contains(-1); }

    // How often each file was read since the last call. Reads without an open or close of that
    // file between them are one pass.
    QHash<QString, int> passes() {
        QHash<QString, int> result;
        QSet<QString> reading;
        m_opens.clear();
        alignas(inotify_event) char buffer[65536];
        for (ssize_t size; (size = ::read(m_fd, buffer, sizeof(buffer))) > 0;) {
            for (const char *p = buffer; p < buffer + size;) {
                const auto &event = *reinterpret_cast<const inotify_event *>(p);
                p += sizeof(inotify_event) + event.len;
                m_overflow |= bool(event.mask & IN_Q_OVERFLOW);
                if (event.mask & IN_ISDIR || !event.len)
                    continue;
                const auto path = m_folders.value(event.wd) + u'/' + QFile::decodeName(event.name);
                m_opens[path] += bool(event.mask & IN_OPEN);
                if (!(event.mask & IN_ACCESS))
                    reading.remove(path);
                else if (!reading.contains(path)) {
                    reading.insert(path);
                    ++result[path];
                }
            }
        }
        return result;
    }
    bool overflowed() const { return m_overflow; }
    // How often the last call to passes() saw each file opened, read or not.
    QHash<QString, int> opens() const { return m_opens; }

private:
    int m_fd;
    QHash<QString, int> m_opens;
    bool m_overflow = false;
    QHash<int, QString> m_folders;
};

// An iPod in a plain folder whose tracks count every byte read from them. Media readers see only
// what the import copied, so opening an iPod file there is recorded as a stray read.
struct ImportFixture {
    const QTemporaryDir temp;
    const QDir mount{temp.filePath(u"mount"_s)}, staging{temp.filePath(u"staging"_s)};
    const Paths paths{temp.filePath(u"config"_s), temp.filePath(u"data"_s),
                      temp.filePath(u"cache"_s), staging.path()};
    QString guid;
    QMap<quint64, QString> media; // Track ID to the file on the iPod.
    QMap<quint64, QByteArray> hashes;
    QHash<QString, qint64> bytesRead; // By iPod path.
    QStringList strays;
    int probes = 0, localHashes = 0;
    std::function<std::optional<HashedCopy>(const QString &source)> beforeCopy;
    FlushFilesystem flush = flushFilesystem;
    std::function<qint64()> available;
    Operation operation = Operation::Prepare;
    QList<Progress> progress;
    std::optional<ProbeResult> probeFault;
    bool realProbe = false; // ffprobe instead of the reader below.
    int importRules = importRulesVersion;

    bool create(const QList<QByteArray> &tracks) {
        QFile raw(QFINDTESTDATA("../fixtures/SysInfoExtended"));
        if (!mount.mkpath(u"iPod_Control/Device"_s) || !mount.mkpath(u"iPod_Control/Music/F00"_s) ||
            !mount.mkpath(u"iPod_Control/iTunes"_s) || !raw.open(QIODevice::ReadOnly))
            return false;
        const auto identity = raw.readAll();
        guid = parseIdentity(identity).guid;
        GpodDatabase db;
        if (!writeIdentityFiles(mount.path(), identity, parseIdentity(identity, guid)).isEmpty() ||
            !db.open(mount.path(), DatabaseMode::CreateNew, guid).isEmpty())
            return false;
        for (qsizetype i = 0; i < tracks.size(); ++i) {
            TrackInput input;
            input.mediaFile = temp.filePath(u"source-%1.mp3"_s.arg(i));
            input.durationMs = 1000;
            input.tags.title = u"Track %1"_s.arg(i);
            input.tags.kind = MediaKind::Music;
            if (!writeBytes(input.mediaFile, tracks[i]) || !db.addTrack(input).error.isEmpty())
                return false;
        }
        if (!db.write().isEmpty())
            return false;
        for (const auto &track : db.tracks()) {
            // An iPod's files were written long before it is connected.
            QFile file(track.mediaPath);
            if (!file.open(QIODevice::ReadWrite) ||
                !file.setFileTime(QDateTime::currentDateTime().addSecs(-3600),
                                  QFileDevice::FileModificationTime))
                return false;
            media.insert(track.dbid, track.mediaPath);
            hashes.insert(track.dbid, sha256File(track.mediaPath));
        }
        return media.size() == tracks.size();
    }

    // Puts another file in the place of an MP3 track, as an iPod filled by iTunes would have it.
    // The suffix has three letters, so the path in the database keeps its length.
    bool replaceMedia(quint64 id, const QString &source, const QString &suffix) {
        const auto before = media.value(id), name = QFileInfo(before).completeBaseName() + u'.';
        const auto after = QFileInfo(before).dir().filePath(name + suffix);
        const auto utf16 = [](const QString &text) {
            return QByteArray(reinterpret_cast<const char *>(text.utf16()), text.size() * 2);
        };
        QFile database(classicDatabasePath(mount.path())), bytes(source);
        if (suffix.size() != 3 || !database.open(QIODevice::ReadWrite) ||
            !bytes.open(QIODevice::ReadOnly))
            return false;
        auto content = database.readAll();
        const auto old = utf16(name + u"mp3"_s);
        if (content.count(old) != 1)
            return false;
        content.replace(old, utf16(name + suffix));
        QFile file(after);
        if (!database.seek(0) || database.write(content) != content.size() ||
            !QFile::remove(before) || !writeBytes(after, bytes.readAll()) ||
            !file.open(QIODevice::ReadWrite) ||
            !file.setFileTime(QDateTime::currentDateTime().addSecs(-1800),
                              QFileDevice::FileModificationTime))
            return false;
        media.insert(id, after);
        hashes.insert(id, sha256File(after));
        return true;
    }

    bool onIpod(const QString &path) const { return path.startsWith(mount.path() + u'/'); }

    StagingMedia readers() {
        StagingMedia result{
            .readers = {[this](const QString &path) {
                            ++probes;
                            if (probeFault)
                                return *probeFault;
                            if (onIpod(path))
                                strays.append(path);
                            QFile file(path);
                            ProbeResult probe{path, Container::Mp3, file.size(), 1000};
                            const auto start =
                                file.open(QIODevice::ReadOnly) ? file.read(6) : QByteArray{};
                            if (start == "broken")
                                probe.durationMs = 0;
                            if (start == "a wave") // Readable, and nothing for an iPod Classic.
                                probe.container = Container::Other;
                            probe.streamsStated = true;
                            probe.streams.append(ProbeStream{.index = 0,
                                                             .type = StreamType::Audio,
                                                             .codec = u"mp3"_s,
                                                             .bitRate = 128000,
                                                             .channels = 2,
                                                             .sampleRate = 44100,
                                                             .mpegVersion = MpegVersion::V1,
                                                             .mpegLayer = 3});
                            return probe;
                        },
                        [this](const QString &path, Container) -> std::optional<ReadTagsResult> {
                            if (onIpod(path))
                                strays.append(path);
                            return ReadTagsResult{.tags = {.title = u"Fixture"_s}};
                        }}};
        result.fingerprint = [this](int fd, qint64 size, const FingerprintProgress &report) {
            const auto path = QFile::symLinkTarget(u"/proc/self/fd/%1"_s.arg(fd));
            localHashes += !onIpod(path);
            qint64 last = 0;
            return scanFingerprint(fd, size, [&](qint64 total) {
                if (onIpod(path))
                    bytesRead[path] += total - last;
                last = total;
                return report(total);
            });
        };
        if (realProbe)
            result.readers = {.tags = readTags};
        result.importRules = importRules;
        result.flush = flush;
        result.copy = [this](const OpenMediaGeneration &source, const QString &target,
                             const ConsumeChunk &consumed) {
            const auto path = QFile::symLinkTarget(source.descriptorPath());
            if (beforeCopy)
                if (const auto fault = beforeCopy(path))
                    return *fault;
            return copyAndHash(source, target, [&](QByteArrayView chunk) {
                bytesRead[path] += chunk.size();
                return consumed(chunk);
            });
        };
        return result;
    }

    QStringList stagedFiles() const {
        QStringList files;
        QDirIterator it(staging.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext())
            if (const auto path = staging.relativeFilePath(it.next());
                !path.startsWith(u".iput/state.db") && path != u".iput/device.json")
                files.append(path);
        files.sort();
        return files;
    }

    qint64 totalRead() const {
        qint64 total = 0;
        for (const auto bytes : bytesRead)
            total += bytes;
        return total;
    }
};
} // namespace

class LogicTest : public QObject {
    Q_OBJECT
private slots:
    void scsiVolumeGate_data();
    void scsiVolumeGate();
    void volumeProblemsBlockSync_data();
    void volumeProblemsBlockSync();
    void patchObject();
    void stagingTrackTargets();
    void patchOtherTypes();
    void revisions();
    void settingsRoundTrip();
    void oversizedSettingsAreNotReplaced();
    void persistsBootScopedPlugClaims();
    void startsWithDamagedSettings_data();
    void startsWithDamagedSettings();
    void keepsLastGoodAfterFlushFailure();
    void checksRecoveredDeviceMedia();
    void deviceSettings();
    void deviceSetup();
    void linkedSyncEjectSetting();
    void appSettings();
    void stagingRowsCarryPlayIdentity();
    void changes();
    void recognition();
    void configuredRecognition();
    void problems();
    void plannedPlugAction();
    void immediateOpenDecision();
    void ejectAfterSyncDecision();
    void backgroundProgressProperties();
    void devicePlanReusesFingerprints();
    void firstImportReadsEachTrackOnce();
    void importReadsOnlyPossibleCopiesTwice();
    void importAdoptsAnUnrecordedCopy_data();
    void importAdoptsAnUnrecordedCopy();
    void importKeepsLibraryCopies();
    void adoptsOnlyFilesThatAreStillThere_data();
    void adoptsOnlyFilesThatAreStillThere();
    void recordsOnlyNewCopiesThatAreStillThere_data();
    void recordsOnlyNewCopiesThatAreStillThere();
    void importSkipsOnlyTheFailingTrack_data();
    void importSkipsOnlyTheFailingTrack();
    void refusedTracksAreReadOnce_data();
    void refusedTracksAreReadOnce();
    void answersBelongToTheToolThatGaveThem_data();
    void answersBelongToTheToolThatGaveThem();
    void refusedTracksMatchStagedCopies();
    void onlyTheContentIsRefusedForGood_data();
    void onlyTheContentIsRefusedForGood();
    void importStopsWhenTheIpodIsGone();
    void importSurvivesInterruption_data();
    void importSurvivesInterruption();
    void importSavesRecordsInBatches();
    void importIntoAFullDisk_data();
    void importIntoAFullDisk();
    void importStopsWhenStagingFails_data();
    void importStopsWhenStagingFails();
    void recordsFollowTheFilesToTheDisk();
    void backupTrustsOnlyReadsOfThisConnection();
    void estimateCountsOnlyIntactCopies_data();
    void estimateCountsOnlyIntactCopies();
    void importedTracksAreInspectedOnce();
    void firstConnectionReadsEachTrackOnce_data();
    void firstConnectionReadsEachTrackOnce();
    void jobTransitions();
    void jobResultProperties();
    void deviceTransitions();
    void deviceActionFlags_data();
    void deviceActionFlags();
    void independentDeviceReadiness();
    void mergesDeviceProblemCategories();
    void deviceSkipRowsLastUntilJobRunsAgain();
    void setupBlocksSyncOnly();
    void setupImportDecision();
    void setupFinishReason();
    void setupWaitFollowsSetting();
    void prepareRecoveryModes();
    void managedObjects();
    void mountBinding();
    void activationError();
    void initialBackupVerification();
    void restoreJournalRemovalOutcomes();
    void libraryRemovalCanRetryAfterSettingsCommit();
    void libraryFolderVisibleBeforeScan();
    void libraryQueueRules();
    void libraryWorkQueuesDuringScan();
    void cliKindChangeWaitsForScan();
    void folderSettingsQueueDuringScan();
    void problemRowsRecordTheirJob();
    void reconcilesLibraryBeforeFirstSnapshot();
    void saveSurvivesConcurrentScan_data();
    void saveSurvivesConcurrentScan();
    void snapshotBrowseWhileWorkersBlocked();
    void idle();
    void views();
    void libraryGroupStageIds();
    void albumGroupArtwork();
    void stageSelection();
    void playlistSelectionAndRows();
    void playlistSaveSurvivesRefreshFailure();
    void playlistCancellationSkipsReconciliation();
    void emptyStagedPlaylists();
    void targetStates();
    void syncMutationAdmission();
    void stagingDictionaryAndProgress();
    void paths();
    void mixedMembers();
    void typedScope();
    void contentTypeScope();
    void membersContentTypeSelector_data();
    void membersContentTypeSelector();
    void stagingStampTracksExternalEdits();
    void staleLibraryAvailability();
    void cleanupRequestsAndGroups();
    void stagingCleanupAndEditJobs();
    void cancelledStagingRowsAreNotPublished();
    void rewriteCancelledDuringLastItem_data();
    void rewriteCancelledDuringLastItem();
    void localMediaPreview();
    void offlineRemovalSummary();
    void playCountsInvalidateCatalogAndFailedSaveRetries();
    void playCountsContentInvalidatesCatalogWithRestoredTime();
    void interruptedPublicationPreservesPlaysBeforeRollback();
    void foldedCountsWithUnrenamedPlayCountsAreNotObservedTwice_data();
    void foldedCountsWithUnrenamedPlayCountsAreNotObservedTwice();
    void manualRestoresDoNotCountOldPlaysAgain();
    void interruptedRestoreRetryDoesNotCountBackupPlays_data();
    void interruptedRestoreRetryDoesNotCountBackupPlays();
    void restoredCounterSurvivesLaterFailure_data();
    void restoredCounterSurvivesLaterFailure();
    void pendingRestoreObservationDecision();
    void manualRestoreWithPendingFoldDoesNotObserveTwice();
    void cachedCatalogAddsLibraryPlayKeys();
    void publicationInvalidatesSameGenerationCatalog_data();
    void publicationInvalidatesSameGenerationCatalog();
    void renamePreservesPendingChangesAndPlays();
    void renameReconnectsWithTheSameCatalogGeneration_data();
    void renameReconnectsWithTheSameCatalogGeneration();
    void renameRollsBack_data();
    void renameRollsBack();
    void renameNeverUsesTheNameAsBackupConsent();
    void ipodPreferencesReadOncePerConnection();
    void ipodPreferencesFailuresAreOptional();
    void ipodPreferencesKeepLastKnownAndRetry_data();
    void ipodPreferencesKeepLastKnownAndRetry();
    void newIpodHasPreferencesWithoutACatalog();

private:
    // One connection: a new worker plans and, for Prepare, imports.
    static Result connectOnce(ImportFixture &ipod, WorkResult &out, const std::atomic_bool &cancel,
                              std::function<Result()> mounted = {}, const QString &backup = {},
                              const std::function<Result(DeviceWork &)> &then = {});
    static void verifyImported(const ImportFixture &ipod, const QSet<quint64> &expected);
    // Distinct sizes, except that tracks `twin` and `twin` + 1 have the same bytes.
    static QList<QByteArray> manyTracks(qsizetype count, qsizetype twin);
};

Result LogicTest::connectOnce(ImportFixture &ipod, WorkResult &out, const std::atomic_bool &cancel,
                              std::function<Result()> mounted, const QString &backup,
                              const std::function<Result(DeviceWork &)> &then) {
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    work.m_mountCheck = [&](const DeviceRequest &) { return mounted ? mounted() : Result{}; };
    work.m_stagingAvailable = ipod.available;
    if (const auto loaded = work.m_state.load(); !loaded.ok())
        return loaded;
    auto state = work.m_state.value;
    state.insert(u"StagingPath"_s, ipod.staging.path());
    if (const auto saved = work.m_state.save(state); !saved.ok())
        return saved;
    work.m_staging = std::make_unique<StagingFolder>(ipod.staging.path(), ipod.readers());
    if (!work.m_staging->initialize({ipod.guid, {}, {}}))
        return {u"Failed"_s, u"Cannot initialize staging"_s};
    ipod.bytesRead.clear();
    ipod.progress.clear();
    const auto planned =
        work.planMountedDevice({ipod.operation}, out, cancel, true, backup,
                               [&](const Progress &p) { ipod.progress.append(p); });
    return planned.ok() && then ? then(work) : planned;
}

void LogicTest::publicationInvalidatesSameGenerationCatalog_data() {
    QTest::addColumn<bool>("rollback");
    QTest::newRow("publication-second-plan") << false;
    QTest::newRow("rollback-reconnect") << true;
}

void LogicTest::publicationInvalidatesSameGenerationCatalog() {
    QFETCH(bool, rollback);
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const SyntheticMountRoot mountRoot(ipod.mount.path());
    const std::atomic_bool cancel{false};
    WorkResult out;
    bool observed = false;
    const auto result = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) -> Result {
        work.m_mountId = mountId(ipod.mount.path());
        QFile raw(QFINDTESTDATA("../fixtures/SysInfoExtended"));
        if (!raw.open(QIODevice::ReadOnly))
            return {u"Failed"_s, u"Cannot read identity fixture"_s};
        work.m_raw = raw.readAll();
        work.m_identity = parseIdentity(work.m_raw, ipod.guid);
        const auto cached = work.m_staging->readDeviceCatalog(ipod.mount.path());
        if (!cached)
            return {u"Failed"_s, u"Missing original catalog"_s};
        const auto path = classicDatabasePath(ipod.mount.path());
        const auto before = FileGeneration::read(path);
        if (!before)
            return {u"Failed"_s, u"Missing original database"_s};
        const MountHandle mount(ipod.mount.path(), work.m_mountId);
        QString id;
        if (const auto backed = work.backupPublication({Operation::Sync}, mount, cancel, {}, id);
            !backed.ok())
            return backed;
        GpodDatabase db;
        if (const auto error = db.open(mount.path(), DatabaseMode::ReadWrite, ipod.guid);
            !error.isEmpty())
            return {u"Failed"_s, error};
        auto track = db.tracks().first();
        track.tags.title = u"Other 0"_s; // Same encoded length as "Track 0".
        if (const auto changed = db.updateTrack(track.dbid, {track.tags, 1000});
            !changed.error.isEmpty())
            return {u"Failed"_s, changed.error};
        if (const auto error = db.write(); !error.isEmpty())
            return {u"Failed"_s, error};
        db.close();
        const timespec times[]{{0, UTIME_OMIT}, {before->mtimeSeconds, before->mtimeNs}};
        if (::utimensat(AT_FDCWD, QFile::encodeName(path).constData(), times, 0) != 0 ||
            QFileInfo(path).size() != before->size ||
            deviceCatalogGeneration(ipod.mount.path()) != cached->generation)
            return {u"Failed"_s, u"Fixture did not preserve the catalog generation"_s};
        if (rollback) {
            // Remember the now-written catalog, then roll back to different bytes with
            // the same size and mtime. The restore boundary must forget this one too.
            auto changed = *cached;
            changed.dirty = true;
            changed.tracks.first().tags.title = track.tags.title;
            work.m_staging->saveDeviceCatalog(ipod.mount.path(), changed);
            const auto remembered = work.m_staging->readDeviceCatalog(ipod.mount.path());
            if (!remembered || remembered->tracks.first().tags.title != track.tags.title)
                return {u"Failed"_s, u"Rollback fixture did not remember the written catalog"_s};
            if (const auto restored = work.recoverPublication({Operation::Sync}, out, {});
                !restored.ok())
                return restored;
            if (::utimensat(AT_FDCWD, QFile::encodeName(path).constData(), times, 0) != 0 ||
                deviceCatalogGeneration(ipod.mount.path()) != cached->generation)
                return {u"Failed"_s, u"Rollback fixture changed the catalog generation"_s};
        }
        const auto planned = work.planMountedDevice({Operation::Sync}, out, cancel, false, {}, {});
        const auto refreshed = work.m_staging->readDeviceCatalog(ipod.mount.path());
        observed = refreshed &&
                   refreshed->tracks.first().tags.title == (rollback ? u"Track 0"_s : u"Other 0"_s);
        return planned;
    });
    QVERIFY2(result.ok(), qPrintable(result.message));
    QVERIFY2(observed, "The next plan reused the catalog from before the database replacement");
}

void LogicTest::ipodPreferencesReadOncePerConnection() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const auto path = ipod.mount.filePath(u"iPod_Control/Device/Preferences"_s);
    QByteArray bytes(2952, '\0');
    bytes[0xB70] = 6;
    QVERIFY(writeBytes(path, bytes));
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
    DeviceRequest request{Operation::Backups};
    request.live = std::make_shared<std::atomic_bool>(true);
    work.rememberIpodPreferences(request);
    const std::atomic_bool cancel{false};
    auto out = work.run(request, cancel, {});
    QCOMPARE(out.properties.value(u"IpodTimeZone"_s).toString(), u"Los Angeles"_s);
    QCOMPARE(out.properties.value(u"IpodLanguage"_s).toString(), u"English"_s);
    QCOMPARE(QFileInfo(path).size(), bytes.size());
    QCOMPARE(sha256File(path), QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));
    Settings state(ipod.paths.deviceState(ipod.guid), SettingsFile::DeviceState);
    QVERIFY(state.load().ok());
    QCOMPARE(state.value.value(u"IpodTimeZone"_s).toString(), u"Los Angeles"_s);
    QCOMPARE(state.value.value(u"IpodLanguage"_s).toString(), u"English"_s);

    bytes[0xB70] = 1;
    bytes[0xAF8] = 99;
    QVERIFY(writeBytes(path, bytes));
    work.rememberIpodPreferences(request);
    out = work.run(request, cancel, {});
    QCOMPARE(out.properties.value(u"IpodTimeZone"_s).toString(), u"Los Angeles"_s);
    QCOMPARE(out.properties.value(u"IpodLanguage"_s).toString(), u"English"_s);
    request.live = std::make_shared<std::atomic_bool>(true);
    work.rememberIpodPreferences(request);
    out = work.run(request, cancel, {});
    QCOMPARE(out.properties.value(u"IpodTimeZone"_s).toString(), u"California"_s);
    QCOMPARE(out.properties.value(u"IpodLanguage"_s).toString(), QString());
    QVERIFY(QFile::remove(path));
    request.live = std::make_shared<std::atomic_bool>(true);
    work.rememberIpodPreferences(request);
    out = work.run(request, cancel, {});
    QVERIFY(out.result.ok());
    QCOMPARE(out.properties.value(u"IpodTimeZone"_s).toString(), QString());
    QCOMPARE(out.properties.value(u"IpodLanguage"_s).toString(), QString());
    QVERIFY(state.load().ok());
    QCOMPARE(state.value.value(u"IpodTimeZone"_s).toString(), QString());
    QCOMPARE(state.value.value(u"IpodLanguage"_s).toString(), QString());
}

void LogicTest::ipodPreferencesFailuresAreOptional() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const auto preferences = ipod.mount.filePath(u"iPod_Control/Device/Preferences"_s);
    QByteArray bytes(2952, '\0');
    bytes[0xB70] = 6;
    QVERIFY(writeBytes(preferences, bytes));
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
    const auto statePath = ipod.paths.deviceState(ipod.guid);
    QVERIFY(QDir().mkpath(QFileInfo(statePath).absolutePath()));
    QVERIFY(QDir().mkdir(statePath)); // Make the optional persistence fail.
    DeviceRequest request{Operation::Backups};
    request.live = std::make_shared<std::atomic_bool>(true);
    work.rememberIpodPreferences(request);
    QVERIFY(QDir().rmdir(statePath));
    const auto out = work.run(request, std::atomic_bool{false}, {});
    QVERIFY2(out.result.ok(), qPrintable(out.result.message));
    QCOMPARE(out.properties.value(u"IpodTimeZone"_s).toString(), u"Los Angeles"_s);
    QCOMPARE(out.properties.value(u"IpodLanguage"_s).toString(), u"English"_s);
    QCOMPARE(sha256File(preferences), QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));
}

void LogicTest::ipodPreferencesKeepLastKnownAndRetry_data() {
    QTest::addColumn<QString>("fault");
    QTest::newRow("unreadable") << u"unreadable"_s;
    QTest::newRow("link") << u"link"_s;
    QTest::newRow("directory") << u"directory"_s;
    QTest::newRow("post-read-unmounted") << u"mount"_s;
    QTest::newRow("absent") << u"absent"_s;
    QTest::newRow("unsupported") << u"unsupported"_s;
    QTest::newRow("unknown") << u"unknown"_s;
}

void LogicTest::ipodPreferencesKeepLastKnownAndRetry() {
    QFETCH(QString, fault);
    ImportFixture ipod;
    QVERIFY(ipod.create({}));
    const auto path = ipod.mount.filePath(u"iPod_Control/Device/Preferences"_s);
    QByteArray bytes(2952, '\0');
    bytes[0xB70] = 6;
    QVERIFY(writeBytes(path, bytes));
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    bool mounted = true;
    work.m_mountCheck = [&](const DeviceRequest &) {
        return mounted ? Result{} : Result{u"NotConnected"_s, u"Unmounted after read"_s};
    };
    DeviceRequest request{Operation::Backups};
    request.live = std::make_shared<std::atomic_bool>(true);
    work.rememberIpodPreferences(request);
    request.live = std::make_shared<std::atomic_bool>(true);
    const bool empty = fault == u"absent" || fault == u"unsupported" || fault == u"unknown";
    if (fault == u"mount") {
        mounted = false;
        bytes[0xB70] = 1;
        QVERIFY(writeBytes(path, bytes));
    } else if (fault == u"unreadable")
        QVERIFY(QFile::setPermissions(path, {}));
    else if (fault == u"link") {
        QVERIFY(QFile::rename(path, path + u".saved"_s));
        QVERIFY(QFile::link(path + u".saved"_s, path));
    } else if (fault == u"directory" || fault == u"absent") {
        QVERIFY(QFile::remove(path));
        if (fault == u"directory")
            QVERIFY(QDir().mkdir(path));
    } else if (fault == u"unsupported")
        QVERIFY(writeBytes(path, "unsupported layout"));
    else {
        bytes[0xB70] = 0;
        bytes[0xAF8] = 99;
        QVERIFY(writeBytes(path, bytes));
    }
    work.rememberIpodPreferences(request);
    auto out = work.run(request, std::atomic_bool{false}, {});
    QVERIFY(out.result.ok());
    QCOMPARE(out.properties.value(u"IpodTimeZone"_s).toString(),
             empty ? QString() : u"Los Angeles"_s);
    QCOMPARE(out.properties.value(u"IpodLanguage"_s).toString(), empty ? QString() : u"English"_s);
    Settings state(ipod.paths.deviceState(ipod.guid), SettingsFile::DeviceState);
    QVERIFY(state.load().ok());
    QCOMPARE(state.value.value(u"IpodTimeZone"_s).toString(),
             out.properties.value(u"IpodTimeZone"_s).toString());
    QCOMPARE(state.value.value(u"IpodLanguage"_s).toString(),
             out.properties.value(u"IpodLanguage"_s).toString());
    if (fault == u"directory")
        QVERIFY(QDir().rmdir(path));
    else if (fault != u"absent")
        QVERIFY(QFile::remove(path));
    mounted = true;
    bytes[0xB70] = 1;
    bytes[0xAF8] = 0;
    QVERIFY(writeBytes(path, bytes));
    work.rememberIpodPreferences(request); // Same connection retries a failure, not empty facts.
    out = work.run(request, std::atomic_bool{false}, {});
    QCOMPARE(out.properties.value(u"IpodTimeZone"_s).toString(),
             empty ? QString() : u"California"_s);
    QCOMPARE(out.properties.value(u"IpodLanguage"_s).toString(), empty ? QString() : u"English"_s);
}

void LogicTest::newIpodHasPreferencesWithoutACatalog() {
    ImportFixture ipod;
    QVERIFY(ipod.create({}));
    QVERIFY(QFile::remove(classicDatabasePath(ipod.mount.path())));
    const auto path = ipod.mount.filePath(u"iPod_Control/Device/Preferences"_s);
    QByteArray bytes(2952, '\0');
    bytes[0xB70] = 6;
    QVERIFY(writeBytes(path, bytes));
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    work.m_mountCheck = [](const DeviceRequest &) { return Result{}; };
    DeviceRequest request{Operation::Prepare};
    request.live = std::make_shared<std::atomic_bool>(true);
    request.settings = {{u"setupCompleted"_s, false}};
    WorkResult prepared;
    const auto result = work.prepareMountedDevice(request, prepared, std::atomic_bool{false},
                                                  [](const Progress &) {}, {});
    QVERIFY2(result.ok(), qPrintable(result.message));
    QCOMPARE(prepared.databaseState, DeviceDatabaseState::New);
    QVERIFY(prepared.waitingForSetup);
    request.operation = Operation::Backups;
    const auto out = work.run(request, std::atomic_bool{false}, {});
    QCOMPARE(out.properties.value(u"IpodTimeZone"_s).toString(), u"Los Angeles"_s);
    QCOMPARE(out.properties.value(u"IpodLanguage"_s).toString(), u"English"_s);
    QVERIFY(!QFileInfo::exists(classicDatabasePath(ipod.mount.path())));
}

void LogicTest::renameReconnectsWithTheSameCatalogGeneration_data() {
    QTest::addColumn<bool>("rollback");
    QTest::newRow("rename") << false;
    QTest::newRow("rollback") << true;
}

void LogicTest::renameReconnectsWithTheSameCatalogGeneration() {
    QFETCH(bool, rollback);
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const SyntheticMountRoot mountRoot(ipod.mount.path());
    GpodDatabase db;
    QCOMPARE(db.open(ipod.mount.path(), DatabaseMode::ReadWrite, ipod.guid), QString());
    QCOMPARE(db.setDeviceName(u"Blue iPod"_s), QString());
    QCOMPARE(db.write(), QString());
    db.close();
    const auto path = classicDatabasePath(ipod.mount.path());
    const auto before = FileGeneration::read(path);
    QVERIFY(before);
    const auto generation = deviceCatalogGeneration(ipod.mount.path());
    const std::atomic_bool cancel{false};
    WorkResult out;
    bool injected = false;
    const auto renamed = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        work.m_mountId = mountId(ipod.mount.path());
        QFile raw(QFINDTESTDATA("../fixtures/SysInfoExtended"));
        if (!raw.open(QIODevice::ReadOnly))
            return Result{u"Failed"_s, u"Cannot read identity fixture"_s};
        work.m_raw = raw.readAll();
        work.m_identity = parseIdentity(work.m_raw, ipod.guid);
        DeviceRequest request{Operation::RenameIpod};
        request.argument = u"Pink iPod"_s;
        request.settings = {{u"backupPolicy"_s, u"off"_s}};
        return work.renameIpod(request, out, cancel, [&](const Progress &progress) {
            if (!rollback || injected || progress.phase != BackgroundPhase::VerifyDevice)
                return;
            // Cache the just-written name before forcing rollback; restore must forget it.
            GpodDatabase written;
            QCOMPARE(written.open(ipod.mount.path()), QString());
            DeviceCatalog catalog{deviceCatalogGeneration(ipod.mount.path()), written.tracks(),
                                  written.playlists()};
            work.m_staging->saveDeviceCatalog(ipod.mount.path(), catalog);
            QVERIFY(work.m_staging->readDeviceCatalog(ipod.mount.path()));
            injected = true;
            QVERIFY(writeBytes(path, "broken published database"));
        });
    });
    QCOMPARE(renamed.ok(), !rollback);
    QCOMPARE(injected, rollback);
    QCOMPARE(QFileInfo(path).size(), before->size);
    const timespec times[]{{0, UTIME_OMIT}, {before->mtimeSeconds, before->mtimeNs}};
    QCOMPARE(::utimensat(AT_FDCWD, QFile::encodeName(path).constData(), times, 0), 0);
    QCOMPARE(deviceCatalogGeneration(ipod.mount.path()), generation);
    out = {};
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(out.properties.value(u"IpodName"_s).toString(),
             rollback ? u"Blue iPod"_s : u"Pink iPod"_s);
}

void LogicTest::renameNeverUsesTheNameAsBackupConsent() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto before = sha256File(classicDatabasePath(ipod.mount.path()));
    const auto result = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        DeviceRequest request{Operation::RenameIpod};
        request.argument = u"sync-now"_s;
        request.settings = {{u"backupPolicy"_s, u"connect"_s}};
        return work.renameIpod(request, out, cancel, [](const Progress &) {});
    });
    QCOMPARE(result.code, u"NeedsFirstSyncChoice"_s);
    QCOMPARE(result.message, u"Back up this iPod first, then rename it."_s);
    QCOMPARE(sha256File(classicDatabasePath(ipod.mount.path())), before);
    Settings state(ipod.paths.deviceState(ipod.guid), SettingsFile::DeviceState);
    QVERIFY(state.load().ok());
    QVERIFY(!state.value.contains(u"FirstSyncDecision"_s));
    QVERIFY(!state.value.contains(u"PendingPublication"_s));
}

void LogicTest::renamePreservesPendingChangesAndPlays() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track", "another test track"}));
    const SyntheticMountRoot mountRoot(ipod.mount.path());
    QVERIFY(mountId(ipod.mount.path()));
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    GpodDatabase original;
    QCOMPARE(original.open(ipod.mount.path()), QString());
    // Play Counts entries follow database order, not sorted (random) track IDs.
    const auto dbid = original.tracks().first().dbid;
    original.close();
    StagingFolder staging(ipod.staging.path());
    const LastSyncRecord record{{ipod.stagedFiles().first(), {dbid, "old fingerprint"}}};
    QVERIFY(staging.writeLastSync(record));
    QVERIFY(writeBytes(ipod.staging.filePath(u"Music/Pending.mp3"_s), "pending track"));
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{3, 2, 1700000000, 1699999990, 60}}));
    std::optional<LastSyncRecord> beforeRename;
    bool hadPendingChanges = false;
    const auto renamed = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        work.m_mountId = mountId(ipod.mount.path());
        QFile raw(QFINDTESTDATA("../fixtures/SysInfoExtended"));
        if (!raw.open(QIODevice::ReadOnly))
            return Result{u"Failed"_s, u"Cannot read identity fixture"_s};
        work.m_raw = raw.readAll();
        work.m_identity = parseIdentity(work.m_raw, ipod.guid);
        auto state = work.m_state.value;
        state.insert(u"LastSync"_s, u"12345"_s);
        if (const auto saved = work.m_state.save(state); !saved.ok())
            return saved;
        // Connection planning may import another device-only song. Compare the record
        // at the rename boundary, not the seed from before that normal import.
        beforeRename = work.m_staging->readLastSync();
        if (!beforeRename)
            return Result{u"Failed"_s, u"Cannot read the pre-rename record"_s};
        const auto before = work.m_plan;
        hadPendingChanges =
            !before.adds.isEmpty() || !before.updates.isEmpty() || !before.removes.isEmpty();
        DeviceRequest request{Operation::RenameIpod};
        request.argument = u" Blue iPod "_s;
        request.settings = {{u"backupPolicy"_s, u"off"_s}};
        const auto result = work.renameIpod(request, out, cancel, [](const Progress &) {});
        if (work.m_plan.adds != before.adds || work.m_plan.updates != before.updates ||
            work.m_plan.removes != before.removes ||
            work.m_state.value.value(u"LastSync"_s).toString() != u"12345")
            return Result{u"Failed"_s, u"Rename changed the pending sync"_s};
        if (!result.ok())
            return result;
        const auto hash = sha256File(classicDatabasePath(ipod.mount.path()));
        const auto backups = QDir(ipod.paths.backups(ipod.guid)).entryList(QDir::Dirs);
        const auto again = work.renameIpod(request, out, cancel, [](const Progress &) {});
        if (sha256File(classicDatabasePath(ipod.mount.path())) != hash ||
            QDir(ipod.paths.backups(ipod.guid)).entryList(QDir::Dirs) != backups)
            return Result{u"Failed"_s, u"Matching name wrote the iPod or made another backup"_s};
        return again;
    });
    QVERIFY2(renamed.ok(), qPrintable(renamed.message));
    QVERIFY(hadPendingChanges);
    const auto after = staging.readLastSync();
    QVERIFY(after && beforeRename);
    QCOMPARE(after->keys(), beforeRename->keys());
    for (auto it = beforeRename->cbegin(); it != beforeRename->cend(); ++it) {
        QCOMPARE(after->value(it.key()).dbid, it->dbid);
        QCOMPARE(after->value(it.key()).fingerprint, it->fingerprint);
    }
    QVERIFY(QFileInfo::exists(ipod.staging.filePath(u"Music/Pending.mp3"_s)));
    GpodDatabase db;
    QCOMPARE(db.open(ipod.mount.path()), QString());
    QCOMPARE(deviceName(db.playlists()), u"Blue iPod"_s);
    QCOMPARE(db.tracks().size(), ipod.media.size());
    for (const auto &track : db.tracks())
        QCOMPARE(sha256File(track.mediaPath), ipod.hashes.value(track.dbid));
    db.close();
    const auto history = QDir(ipod.paths.data).filePath(u"plays.db"_s);
    QCOMPARE(iput::test::playValue(history, ipod.guid, dbid), 3);
    QCOMPARE(iput::test::playValue(history, ipod.guid, dbid, "skips"), 2);
    out = {};
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(out.properties.value(u"IpodName"_s).toString(), u"Blue iPod"_s);
    QCOMPARE(iput::test::playValue(history, ipod.guid, dbid), 3);
    Settings state(ipod.paths.deviceState(ipod.guid), SettingsFile::DeviceState);
    QVERIFY(state.load().ok());
    QCOMPARE(state.value.value(u"IpodName"_s).toString(), u"Blue iPod"_s);
    QCOMPARE(state.value.value(u"LastSync"_s).toString(), u"12345"_s);
    QVERIFY(!state.value.contains(u"PendingPublication"_s));
}

void LogicTest::renameRollsBack_data() {
    QTest::addColumn<QString>("boundary");
    QTest::newRow("after-journal") << u"identity"_s;
    QTest::newRow("after-write") << u"verify"_s;
    QTest::newRow("journal-flush") << u"journal-flush"_s;
    QTest::newRow("finish-replace") << u"finish-replace"_s;
    QTest::newRow("finish-flush") << u"finish-flush"_s;
}

void LogicTest::renameRollsBack() {
    QFETCH(QString, boundary);
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const SyntheticMountRoot mountRoot(ipod.mount.path());
    QVERIFY(mountId(ipod.mount.path()));
    std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    const auto dbPath = classicDatabasePath(ipod.mount.path());
    const auto before = sha256File(dbPath);
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{3}}));
    bool injected = false;
    bool rollbackWithDurableJournal = false;
    const auto result = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        work.m_state = Settings(
            ipod.paths.deviceState(ipod.guid), SettingsFile::DeviceState, [&](const QString &) {
                Settings stored(ipod.paths.deviceState(ipod.guid), SettingsFile::DeviceState);
                if (!stored.load().ok())
                    return Result{u"Failed"_s, u"Cannot inspect state"_s};
                const bool journal = stored.value.contains(u"PendingPublication"_s);
                if (!injected && ((boundary == u"journal-flush" && journal) ||
                                  (boundary == u"finish-flush" && !journal))) {
                    injected = true;
                    return Result{u"Failed"_s, u"Injected directory flush failure"_s};
                }
                return Result{};
            });
        if (const auto loaded = work.m_state.load(); !loaded.ok())
            return loaded;
        const auto stateDirectory = QFileInfo(ipod.paths.deviceState(ipod.guid)).absolutePath();
        const auto permissions = QFile::permissions(stateDirectory);
        const auto restorePermissions =
            qScopeGuard([&] { QFile::setPermissions(stateDirectory, permissions); });
        if (boundary == u"finish-replace") {
            // Avoid an earlier name save: the replacement failure belongs to finishing
            // publication, after the database has already been written and verified.
            auto state = work.m_state.value;
            state.insert(u"IpodName"_s, u"New iPod"_s);
            if (const auto saved = work.m_state.save(state); !saved.ok())
                return saved;
        }
        work.m_mountId = mountId(ipod.mount.path());
        QFile raw(QFINDTESTDATA("../fixtures/SysInfoExtended"));
        if (!raw.open(QIODevice::ReadOnly))
            return Result{u"Failed"_s, u"Cannot read identity fixture"_s};
        work.m_raw = raw.readAll();
        work.m_identity = parseIdentity(work.m_raw, ipod.guid);
        DeviceRequest request{Operation::RenameIpod};
        request.argument = u"New iPod"_s;
        request.settings = {{u"backupPolicy"_s, u"off"_s}};
        return work.renameIpod(request, out, cancel, [&](const Progress &progress) {
            if (injected && boundary == u"finish-replace" &&
                progress.phase != BackgroundPhase::VerifyDevice) {
                QVERIFY(QFile::setPermissions(stateDirectory, permissions));
                Settings stored(ipod.paths.deviceState(ipod.guid), SettingsFile::DeviceState);
                QVERIFY(stored.load().ok());
                QVERIFY(stored.value.contains(u"PendingPublication"_s));
                QVERIFY(work.m_state.value.contains(u"PendingPublication"_s));
                rollbackWithDurableJournal = true;
            }
            if (injected || !work.m_state.value.contains(u"PendingPublication"_s))
                return;
            if (boundary == u"identity" && progress.phase == BackgroundPhase::PrepareSync) {
                injected = true;
                cancel = true;
            } else if (boundary == u"verify" && progress.phase == BackgroundPhase::VerifyDevice) {
                injected = true;
                QVERIFY(writeBytes(dbPath, "broken published database"));
            } else if (boundary == u"finish-replace" &&
                       progress.phase == BackgroundPhase::VerifyDevice) {
                injected = true;
                QVERIFY(QFile::setPermissions(stateDirectory,
                                              QFileDevice::ReadOwner | QFileDevice::ExeOwner));
            }
        });
    });
    QVERIFY(injected);
    QVERIFY(!result.ok());
    if (boundary.endsWith(u"-flush"))
        QCOMPARE(result.message, u"Injected directory flush failure"_s);
    QCOMPARE(rollbackWithDurableJournal, boundary == u"finish-replace");
    const bool keptPublication = boundary == u"finish-flush";
    QCOMPARE(sha256File(dbPath) == before, !keptPublication);
    Settings state(ipod.paths.deviceState(ipod.guid), SettingsFile::DeviceState);
    QVERIFY(state.load().ok());
    QVERIFY(!state.value.contains(u"PendingPublication"_s));
    if (keptPublication) {
        QCOMPARE(out.properties.value(u"IpodName"_s).toString(), u"New iPod"_s);
        QCOMPARE(state.value.value(u"IpodName"_s).toString(), u"New iPod"_s);
        GpodDatabase db;
        QCOMPARE(db.open(ipod.mount.path()), QString());
        QCOMPARE(deviceName(db.playlists()), u"New iPod"_s);
    }
    cancel = false;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    if (keptPublication)
        QCOMPARE(out.properties.value(u"IpodName"_s).toString(), u"New iPod"_s);
    QCOMPARE(iput::test::playValue(QDir(ipod.paths.data).filePath(u"plays.db"_s), ipod.guid,
                                   ipod.media.firstKey()),
             3);
}

void LogicTest::playCountsInvalidateCatalogAndFailedSaveRetries() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QVERIFY(out.playsChanged);
    out = {};
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QVERIFY(!out.playsChanged);
    const auto dbid = ipod.media.firstKey();
    const PlayHistory history(QDir(ipod.paths.data).filePath(u"plays.db"_s));
    QVERIFY(history.hasDevice(ipod.guid));
    QCOMPARE(iput::test::historyScalar(history.path(), "SELECT count(*) FROM history"), 0);
    const StagingFolder stage(ipod.staging.path());
    const auto cached = stage.readDeviceCatalog(ipod.mount.path());
    QVERIFY(cached && !cached->plays);
    const auto database = FileGeneration::read(classicDatabasePath(ipod.mount.path()));
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{3, 2, 1700000000, 1699999990, 60}}));
    QCOMPARE(FileGeneration::read(classicDatabasePath(ipod.mount.path())), database);
    QVERIFY(!stage.readDeviceCatalog(ipod.mount.path()));
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 3);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "skips"), 2);
    QVERIFY(stage.readDeviceCatalog(ipod.mount.path()));
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 3);
    {
        const detail::SqliteStore db(history.path());
        QVERIFY(db.exec("CREATE TRIGGER fail_save BEFORE INSERT ON device_tracks "
                        "BEGIN SELECT RAISE(ABORT,'injected history failure'); END"));
    }
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{5, 2, 1700001000, 1699999990, 60},
                                                            {}})); // Different size, same iTunesDB.
    // The history write fails, but planning and the actual libgpod sync still finish.
    bool synced = false;
    const auto syncResult = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        GpodDatabase db;
        SyncOperations ops;
        ops.guard = [] { return Result{}; };
        ops.backup = [&] {
            const auto error =
                createSmallBackup(ipod.mount.path(), ipod.temp.filePath(u"backup"_s));
            return error.isEmpty() ? Result{} : Result{u"Failed"_s, error};
        };
        ops.identity = [] { return Result{}; };
        ops.commitPublication = [] { return Result{}; };
        ops.progress = [](uint) {};
        ops.removeFiles = [](const QSet<QString> &, qsizetype) { return Result{}; };
        ops.verify = [&](qsizetype count) {
            return verifyDevice(ipod.mount.path(), count).ok()
                       ? Result{}
                       : Result{u"Failed"_s, u"Invalid written database"_s};
        };
        ops.record = [&](const LastSyncRecord &record) {
            StagingFolder records(ipod.staging.path());
            return records.writeLastSync(record) ? Result{}
                                                 : Result{u"Failed"_s, u"Cannot save last sync"_s};
        };
        const auto result = executeSync(db, ipod.mount.path(), ipod.guid, work.m_plan,
                                        work.m_snapshot, work.m_previous, {}, ops);
        synced = result.ok();
        return result;
    });
    QVERIFY2(syncResult.ok(), qPrintable(syncResult.message));
    QVERIFY(synced);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 3);
    QVERIFY(!stage.readDeviceCatalog(ipod.mount.path())); // Failed save was not cached.
    {
        const detail::SqliteStore db(history.path());
        QVERIFY(db.exec("DROP TRIGGER fail_save"));
    }
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 5);
    QVERIFY(stage.readDeviceCatalog(ipod.mount.path()));
    // Losing the local history must bypass an otherwise valid cache.
    QVERIFY(QFile::remove(history.path()));
    QVERIFY(stage.readDeviceCatalog(ipod.mount.path()));
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 5);
}

void LogicTest::playCountsContentInvalidatesCatalogWithRestoredTime() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{2}}));
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    const StagingFolder stage(ipod.staging.path());
    const auto cached = stage.readDeviceCatalog(ipod.mount.path());
    QVERIFY(cached && !cached->plays);
    const auto counts = classicPlayCountsPath(ipod.mount.path());
    const auto before = FileGeneration::read(counts);
    const auto database = FileGeneration::read(classicDatabasePath(ipod.mount.path()));
    QVERIFY(before && database);
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{5}}));
    const timespec times[]{{0, UTIME_OMIT}, {before->mtimeSeconds, before->mtimeNs}};
    QCOMPARE(::utimensat(AT_FDCWD, QFile::encodeName(counts).constData(), times, 0), 0);
    const auto after = FileGeneration::read(counts);
    QVERIFY(after);
    QCOMPARE(after->size, before->size);
    QCOMPARE(after->mtimeSeconds, before->mtimeSeconds);
    QCOMPARE(after->mtimeNs, before->mtimeNs);
    QCOMPARE(MountedFileGeneration::find(ipod.mount.path(), counts),
             MountedFileGeneration::of(ipod.mount.path(), counts, *before));
    QCOMPARE(FileGeneration::read(classicDatabasePath(ipod.mount.path())), database);
    QVERIFY(!stage.readDeviceCatalog(ipod.mount.path()));
    out = {};
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    const PlayHistory history(QDir(ipod.paths.data).filePath(u"plays.db"_s));
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, ipod.media.firstKey()), 5);
    QVERIFY(out.playsChanged);
    out = {};
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QVERIFY(!out.playsChanged);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, ipod.media.firstKey()), 5);
}

void LogicTest::interruptedPublicationPreservesPlaysBeforeRollback() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    const auto dbid = ipod.media.firstKey();
    const auto backup = u"20261229T230701500"_s;
    const auto path = QDir(ipod.paths.backups(ipod.guid)).filePath(backup);
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    QCOMPARE(createSmallBackup(ipod.mount.path(), path), QString{});
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{5, 0, 1700000000, 0, 60}}));
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    QVERIFY(work.m_state.load().ok());
    work.m_staging = std::make_unique<StagingFolder>(ipod.staging.path(), ipod.readers());
    out = {};
    const bool observeBefore = shouldObserveBeforeRollback(classicPlayCountsPath(ipod.mount.path()),
                                                           classicPlayCountsPath(path));
    QVERIFY(observeBefore);
    work.m_state.value.insert(u"PendingPublication"_s, QJsonObject{{u"snapshot"_s, backup}});
    const auto restored = work.restoreWithPlays(
        out,
        [&] {
            const auto error =
                restoreBackup(path, ipod.mount.path(), {}, {}, {}, false, BackupScope::Database);
            return error;
        },
        [&] {
            return flushFilesystem(ipod.mount.path()) ? QString{}
                                                      : u"Cannot flush restored test device"_s;
        },
        PlayObservationMode::Count);
    QVERIFY2(restored.isEmpty(), qPrintable(restored));
    const PlayHistory history(QDir(ipod.paths.data).filePath(u"plays.db"_s));
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 5);
    QVERIFY(out.playsChanged);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "counter_plays"), 0);
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{2, 0, 1700001000, 0, 60}}));
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 7);
    out = {};
    const auto refused = work.restoreWithPlays(out, [] { return u"refused"_s; });
    QCOMPARE(refused, u"refused"_s);
    QVERIFY(!out.playsChanged);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 7);
}

void LogicTest::foldedCountsWithUnrenamedPlayCountsAreNotObservedTwice_data() {
    QTest::addColumn<bool>("saved");
    QTest::newRow("previously-saved") << true;
    QTest::newRow("not-saved-before-interruption") << false;
}

void LogicTest::foldedCountsWithUnrenamedPlayCountsAreNotObservedTwice() {
    QFETCH(bool, saved);
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    GpodDatabase database;
    // Seed the old database with ten plays, then listen five more times.
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{10}}));
    QCOMPARE(database.open(ipod.mount.path(), DatabaseMode::ReadWrite, ipod.guid), QString{});
    QCOMPARE(database.write(), QString{});
    database.close();
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    const auto dbid = ipod.media.firstKey();
    const PlayHistory history(QDir(ipod.paths.data).filePath(u"plays.db"_s));
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 10);
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{5, 0, 1700000000, 0, 60}}));
    if (saved)
        QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), saved ? 15 : 10);
    const auto path = QDir(ipod.paths.backups(ipod.guid)).filePath(u"20261229T230701500"_s);
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    QCOMPARE(createSmallBackup(ipod.mount.path(), path), QString{});
    QCOMPARE(database.open(ipod.mount.path(), DatabaseMode::ReadWrite, ipod.guid), QString{});
    QCOMPARE(database.write(), QString{});
    database.close();
    // Recreate the interruption after iTunesDB publication but before Play Counts rename.
    const auto counts = classicPlayCountsPath(ipod.mount.path());
    QVERIFY(QFile::copy(classicPlayCountsPath(path), counts));
    QCOMPARE(database.open(ipod.mount.path()), QString{});
    QCOMPARE(database.tracks().first().plays.plays, 20u);
    database.close();
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    QVERIFY(work.m_state.load().ok());
    work.m_staging = std::make_unique<StagingFolder>(ipod.staging.path(), ipod.readers());
    work.m_state.value.insert(u"PendingPublication"_s,
                              QJsonObject{{u"snapshot"_s, QFileInfo(path).fileName()}});
    out = {};
    const bool observeBefore = shouldObserveBeforeRollback(classicPlayCountsPath(ipod.mount.path()),
                                                           classicPlayCountsPath(path));
    QVERIFY(!observeBefore);
    const auto restored = work.restoreWithPlays(
        out,
        [&] {
            const auto error =
                restoreBackup(path, ipod.mount.path(), {}, {}, {}, false, BackupScope::Database);
            return error;
        },
        [&] {
            return flushFilesystem(ipod.mount.path()) ? QString{}
                                                      : u"Cannot flush restored test device"_s;
        },
        PlayObservationMode::Count);
    QVERIFY2(restored.isEmpty(), qPrintable(restored));
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 15);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "counter_plays"), 15);
    QCOMPARE(iput::test::historyScalar(history.path(), "SELECT count(*) FROM history"), 2);
    QCOMPARE(out.playsChanged, !saved);
}

void LogicTest::manualRestoresDoNotCountOldPlaysAgain() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const auto ten = ipod.temp.filePath(u"ten"_s), four = ipod.temp.filePath(u"four"_s);
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{10, 2, 1700000000, 0, 60}}));
    QCOMPARE(createSmallBackup(ipod.mount.path(), ten), QString{});
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{4, 1, 1600000000, 0, 20}}));
    QCOMPARE(createSmallBackup(ipod.mount.path(), four), QString{});
    // Put the ten-play state back before either user-requested Restore.
    QCOMPARE(restoreBackup(ten, ipod.mount.path(), {}, {}, {}, false, BackupScope::Database),
             QString{});
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    QVERIFY(work.m_state.load().ok());
    work.m_staging = std::make_unique<StagingFolder>(ipod.staging.path(), ipod.readers());
    const PlayHistory history(QDir(ipod.paths.data).filePath(u"plays.db"_s));
    const auto dbid = ipod.media.firstKey();
    for (const auto &path : {four, ten}) {
        QCOMPARE(work.restoreWithPlays(out,
                                       [&] {
                                           return restoreBackup(path, ipod.mount.path(), {}, {}, {},
                                                                false, BackupScope::Database);
                                       }),
                 QString{});
        QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 10);
        QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "skips"), 2);
        QCOMPARE(iput::test::historyScalar(history.path(), "SELECT count(*) FROM history"), 1);
    }
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "counter_plays"), 10);
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{13, 3, 1700001000, 0, 60}}));
    // A later listening session has a later FAT timestamp, not this test's same 2 s tick.
    QFile counts(classicPlayCountsPath(ipod.mount.path()));
    QVERIFY(counts.open(QIODevice::ReadWrite));
    QVERIFY(counts.setFileTime(QDateTime::currentDateTime().addSecs(10),
                               QFileDevice::FileModificationTime));
    counts.close();
    QVERIFY(!StagingFolder(ipod.staging.path()).readDeviceCatalog(ipod.mount.path()));
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 13);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "skips"), 3);
}

void LogicTest::interruptedRestoreRetryDoesNotCountBackupPlays_data() {
    QTest::addColumn<bool>("listenedBetweenTries");
    QTest::newRow("backup-counters-only") << false;
    QTest::newRow("listening-between-tries-is-not-counted") << true;
}

void LogicTest::interruptedRestoreRetryDoesNotCountBackupPlays() {
    QFETCH(bool, listenedBetweenTries);
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const auto old = ipod.temp.filePath(u"four"_s), ten = ipod.temp.filePath(u"ten"_s);
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{4}}));
    QCOMPARE(createSmallBackup(ipod.mount.path(), old), QString{});
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{10}}));
    QCOMPARE(createSmallBackup(ipod.mount.path(), ten), QString{});
    QCOMPARE(restoreBackup(old, ipod.mount.path(), {}, {}, {}, false, BackupScope::Database),
             QString{});
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    const PlayHistory history(QDir(ipod.paths.data).filePath(u"plays.db"_s));
    const auto dbid = ipod.media.firstKey();
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 4);
    DeviceWork first(ipod.paths, ipod.guid);
    first.m_mount = ipod.mount.path();
    QVERIFY(first.m_state.load().ok());
    first.m_staging = std::make_unique<StagingFolder>(ipod.staging.path(), ipod.readers());
    const auto stopped = first.restoreWithPlays(out, [&] {
        auto state = first.m_state.value;
        state.insert(u"PendingRestore"_s, QJsonObject{{u"backup"_s, u"20261229T230701500"_s},
                                                      {u"scope"_s, u"database"_s}});
        const auto saved = first.m_state.saveDurable(state);
        if (!saved.ok())
            return saved.message;
        const auto error =
            restoreBackup(ten, ipod.mount.path(), {}, {}, {}, false, BackupScope::Database);
        return error.isEmpty() ? u"interrupted after database copy"_s : error;
    });
    QCOMPARE(stopped, u"interrupted after database copy"_s);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 4);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "counter_plays"), 4);
    GpodDatabase database;
    QCOMPARE(database.open(ipod.mount.path()), QString{});
    QCOMPARE(database.tracks().first().plays.plays, 10u);
    database.close();
    if (listenedBetweenTries)
        QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{12}}));
    DeviceWork retry(ipod.paths, ipod.guid);
    retry.m_mount = ipod.mount.path();
    QVERIFY(retry.m_state.load().ok());
    QVERIFY(retry.m_state.value.contains(u"PendingRestore"_s));
    retry.m_staging = std::make_unique<StagingFolder>(ipod.staging.path(), ipod.readers());
    out = {};
    QCOMPARE(retry.restoreWithPlays(out,
                                    [&] {
                                        return restoreBackup(ten, ipod.mount.path(), {}, {}, {},
                                                             false, BackupScope::Database);
                                    }),
             QString{});
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 4);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "counter_plays"), 10);
    QCOMPARE(iput::test::historyScalar(history.path(), "SELECT count(*) FROM history"), 1);
    QVERIFY(!out.playsChanged);
    auto state = retry.m_state.value;
    state.remove(u"PendingRestore"_s);
    QVERIFY(retry.m_state.saveDurable(state).ok());
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{11}}));
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 5);
    QCOMPARE(iput::test::historyScalar(history.path(), "SELECT count(*) FROM history"), 2);
}

void LogicTest::restoredCounterSurvivesLaterFailure_data() {
    QTest::addColumn<bool>("rollback");
    QTest::newRow("manual-restore-flush") << false;
    QTest::newRow("rollback-cleanup") << true;
}

void LogicTest::restoredCounterSurvivesLaterFailure() {
    QFETCH(bool, rollback);
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const auto backup = ipod.temp.filePath(u"ten"_s);
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{10}}));
    QCOMPARE(createSmallBackup(ipod.mount.path(), backup), QString{});
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{15}}));
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    QVERIFY(work.m_state.load().ok());
    work.m_staging = std::make_unique<StagingFolder>(ipod.staging.path(), ipod.readers());
    const PlayHistory history(QDir(ipod.paths.data).filePath(u"plays.db"_s));
    const auto dbid = ipod.media.firstKey();
    qint64 baselineAtFinish = -1;
    const auto error = work.restoreWithPlays(
        out,
        [&] {
            return restoreBackup(backup, ipod.mount.path(), {}, {}, {}, false,
                                 BackupScope::Database);
        },
        [&] {
            baselineAtFinish =
                iput::test::playValue(history.path(), ipod.guid, dbid, "counter_plays");
            return u"injected cleanup/flush failure"_s;
        },
        rollback ? PlayObservationMode::Count : PlayObservationMode::RestoreBaseline);
    QCOMPARE(error, u"injected cleanup/flush failure"_s);
    QCOMPARE(baselineAtFinish, 10);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "counter_plays"), 10);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 15);
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{13}}));
    QFile counts(classicPlayCountsPath(ipod.mount.path()));
    QVERIFY(counts.open(QIODevice::ReadWrite));
    QVERIFY(counts.setFileTime(QDateTime::currentDateTime().addSecs(10),
                               QFileDevice::FileModificationTime));
    counts.close();
    QVERIFY(!StagingFolder(ipod.staging.path()).readDeviceCatalog(ipod.mount.path()));
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 18);
}

void LogicTest::pendingRestoreObservationDecision() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    QVERIFY(work.shouldObserveBeforeRestore());
    work.m_state.value.insert(u"PendingRestore"_s, QJsonObject{});
    QVERIFY(!work.shouldObserveBeforeRestore());
    work.m_state.value.insert(u"PendingRestore"_s, QJsonObject{{u"verified"_s, false}});
    QVERIFY(!work.shouldObserveBeforeRestore());
    work.m_state.value.insert(u"PendingRestore"_s, QJsonObject{{u"verified"_s, true}});
    QVERIFY(work.shouldObserveBeforeRestore());
    work.m_state.value.remove(u"PendingRestore"_s);
    for (const auto &id : {QString{}, u"../../invalid"_s, u"20261229T230701500-initial"_s}) {
        work.m_state.value.insert(u"PendingPublication"_s, QJsonObject{{u"snapshot"_s, id}});
        QVERIFY(!work.shouldObserveBeforeRestore());
    }
    const auto id = u"20261229T230701500"_s;
    const auto path = QDir(ipod.paths.backups(ipod.guid)).filePath(id);
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{5}}));
    QCOMPARE(createSmallBackup(ipod.mount.path(), path), QString{});
    work.m_state.value.insert(u"PendingPublication"_s, QJsonObject{{u"snapshot"_s, id}});
    QVERIFY(!work.shouldObserveBeforeRestore());
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{6}}));
    QVERIFY(work.shouldObserveBeforeRestore());
    QVERIFY(QFile::remove(classicPlayCountsPath(ipod.mount.path())));
    QVERIFY(work.shouldObserveBeforeRestore());
    work.m_state.value.insert(u"PendingRestore"_s, QJsonObject{{u"verified"_s, false}});
    QVERIFY(!work.shouldObserveBeforeRestore()); // Takes precedence over publication handling.
}

void LogicTest::manualRestoreWithPendingFoldDoesNotObserveTwice() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    const auto selected = ipod.temp.filePath(u"selected"_s);
    QCOMPARE(createSmallBackup(ipod.mount.path(), selected), QString{});
    GpodDatabase database;
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{10}}));
    QCOMPARE(database.open(ipod.mount.path(), DatabaseMode::ReadWrite, ipod.guid), QString{});
    QCOMPARE(database.write(), QString{});
    database.close();
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{5}}));
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    const auto id = u"20261229T230701500"_s;
    const auto publication = QDir(ipod.paths.backups(ipod.guid)).filePath(id);
    QVERIFY(QDir().mkpath(QFileInfo(publication).absolutePath()));
    QCOMPARE(createSmallBackup(ipod.mount.path(), publication), QString{});
    QCOMPARE(database.open(ipod.mount.path(), DatabaseMode::ReadWrite, ipod.guid), QString{});
    QCOMPARE(database.write(), QString{});
    database.close();
    QVERIFY(
        QFile::copy(classicPlayCountsPath(publication), classicPlayCountsPath(ipod.mount.path())));
    DeviceWork work(ipod.paths, ipod.guid);
    work.m_mount = ipod.mount.path();
    QVERIFY(work.m_state.load().ok());
    work.m_state.value.insert(u"PendingPublication"_s, QJsonObject{{u"snapshot"_s, id}});
    work.m_staging = std::make_unique<StagingFolder>(ipod.staging.path(), ipod.readers());
    QCOMPARE(work.restoreWithPlays(out,
                                   [&] {
                                       return restoreBackup(selected, ipod.mount.path(), {}, {}, {},
                                                            false, BackupScope::Database);
                                   }),
             QString{});
    const PlayHistory history(QDir(ipod.paths.data).filePath(u"plays.db"_s));
    const auto dbid = ipod.media.firstKey();
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid), 15);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, dbid, "counter_plays"), 0);
    QCOMPARE(iput::test::historyScalar(history.path(), "SELECT count(*) FROM history"), 1);
}

void LogicTest::cachedCatalogAddsLibraryPlayKeys() {
    ImportFixture ipod;
    QVERIFY(ipod.create({"a test track"}));
    QVERIFY(iput::test::writePlayCounts(ipod.mount.path(), {{3}}));
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    const StagingFolder stage(ipod.staging.path());
    const auto catalog = stage.readDeviceCatalog(ipod.mount.path());
    QVERIFY(catalog && !catalog->plays);
    const auto record = stage.readLastSync();
    QVERIFY(record && record->size() == 1);
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.load().ok());
    auto value = state.value;
    value.insert(u"LibraryLinks"_s,
                 QJsonObject{{u"saved-id"_s, QJsonObject{{u"path"_s, record->firstKey()}}}});
    QVERIFY(state.save(value).ok());
    out = {};
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    const PlayHistory history(QDir(ipod.paths.data).filePath(u"plays.db"_s));
    QCOMPARE(iput::test::historyScalar(
                 history.path(),
                 "SELECT count(*) FROM song_keys WHERE kind='library' AND key='saved-id'"),
             1);
    QVERIFY(out.playsChanged);
    QCOMPARE(iput::test::playValue(history.path(), ipod.guid, ipod.media.firstKey()), 3);
    QCOMPARE(iput::test::historyScalar(history.path(), "SELECT count(*) FROM history"), 1);
    out = {};
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QVERIFY(!out.playsChanged);
}

// Every expected track is recorded once, under a file with its bytes, and nothing else is there.
void LogicTest::verifyImported(const ImportFixture &ipod, const QSet<quint64> &expected) {
    const auto record = StagingFolder(ipod.staging.path()).readLastSync();
    QVERIFY(record);
    QSet<quint64> found;
    for (auto it = record->cbegin(); it != record->cend(); ++it) {
        QVERIFY2(!found.contains(it->dbid), qPrintable(it.key()));
        found.insert(it->dbid);
        QCOMPARE(it->fingerprint, ipod.hashes.value(it->dbid));
        QCOMPARE(sha256File(ipod.staging.filePath(it.key())), it->fingerprint);
    }
    QCOMPARE(found, expected);
    QCOMPARE(ipod.stagedFiles(), QStringList(record->keys()));
}

void LogicTest::scsiVolumeGate_data() {
    QTest::addColumn<QByteArray>("fields");
    QTest::addColumn<QString>("code");
    QTest::newRow("corrupt") << QByteArray("<key>CorruptDataPartition</key><true/>")
                             << u"DeviceVolumeCorrupt"_s;
    QTest::newRow("wrong-format") << QByteArray("<key>VolumeFormat</key><string>HFS+</string>")
                                  << u"DeviceVolumeWrongFormat"_s;
    QTest::newRow("healthy") << QByteArray("<key>VolumeFormat</key><string>FAT32</string>")
                             << QString{};
    QTest::newRow("not-reported") << QByteArray{} << QString{};
}

void LogicTest::volumeProblemsBlockSync_data() {
    QTest::addColumn<QString>("code");
    QTest::newRow("corrupt") << u"DeviceVolumeCorrupt"_s;
    QTest::newRow("wrong-format") << u"DeviceVolumeWrongFormat"_s;
}

void LogicTest::volumeProblemsBlockSync() {
    QFETCH(QString, code);
    QVERIFY(isBlockingProblem(code));
}

void LogicTest::scsiVolumeGate() {
    QFETCH(QByteArray, fields);
    QFETCH(QString, code);
    const QTemporaryDir root;
    const Paths paths{root.path(), root.path(), root.path(), root.path()};
    const auto guid = u"000A27000000F00D"_s;
    DeviceWork worker(paths, guid);
    const auto raw = "<plist><dict><key>FireWireGUID</key><string>" + guid.toLatin1() +
                     "</string><key>SerialNumber</key><string>FAKE00009ZU</string>" + fields +
                     "</dict></plist>";
    DeviceRequest request{Operation::Prepare};
    request.disk.node = u"/dev/supplied-report"_s;
    QString suppliedNode;
    worker.m_readSysInfoExtended = [&](const QString &node) {
        suppliedNode = node;
        return SysInfoReadResult{raw, {}};
    };
    QString error = u"old-error"_s;
    const auto result = worker.readScsiIdentity(request, error);
    QCOMPARE(suppliedNode, request.disk.node);
    QCOMPARE(result.code, code);
    QCOMPARE(result.ok(), code.isEmpty());
    if (!code.isEmpty()) {
        QCOMPARE(result.message, deviceReasonText(code));
        QVERIFY(isBlockingProblem(code));
    }
    QVERIFY(error.isEmpty());
    QCOMPARE(worker.m_raw, raw);
    QVERIFY(worker.m_identity.hasFireWireGuid());
    QCOMPARE(worker.m_identity.serial, u"FAKE00009ZU"_s);

    worker.m_readSysInfoExtended = [](const QString &) {
        return SysInfoReadResult{{}, u"SCSI unavailable"_s};
    };
    QVERIFY(worker.readScsiIdentity(request, error).ok());
    QCOMPARE(error, u"SCSI unavailable"_s);
    QVERIFY(worker.m_raw.isEmpty());
    QVERIFY(!worker.m_identity.hasFireWireGuid());
}

void LogicTest::stagingTrackTargets() {
    const StagingTrackTarget add{.add = true}, update{.update = true}, same{.unchanged = true};
    QCOMPARE(stagingTrackState(true, false, add, false), u"added"_s);
    QCOMPARE(stagingTrackState(false, false, add, false), u"needs-conversion"_s);
    QCOMPARE(stagingTrackState(false, true, add, true), u"will-be-added"_s);
    QCOMPARE(stagingTrackState(false, true, update, true), u"will-be-updated"_s);
    QCOMPARE(stagingTrackState(false, true, same, true), u"not-in-library"_s);
    QCOMPARE(stagingTrackState(false, true, same, false), u"none"_s);
    QVERIFY(stagingTrackSynced(true, false, add));
    QVERIFY(stagingTrackSynced(false, true, same));
    QVERIFY(!stagingTrackSynced(false, false, same));
    QVERIFY(!stagingTrackSynced(false, true, update));
}

void LogicTest::restoreJournalRemovalOutcomes() {
    const auto path = u"/device-state.json"_s;
    const auto success = restoreJournalRemovalResult({}, path);
    QVERIFY(success.ok());
    QVERIFY(success.message.isEmpty());
    const auto replace = restoreJournalRemovalResult(
        {{u"Failed"_s, u"Cannot replace"_s}, DurableSaveFailure::Replace}, path);
    QVERIFY(!replace.ok());
    QCOMPARE(replace.message, u"Cannot replace"_s);
    QTest::ignoreMessage(QtWarningMsg, "/device-state.json Cannot flush");
    const auto flush = restoreJournalRemovalResult(
        {{u"Failed"_s, u"Cannot flush"_s}, DurableSaveFailure::Flush}, path);
    QVERIFY(flush.ok());
    QCOMPARE(
        flush.message,
        u" iPut could not confirm the last save to disk; it will check again when the iPod reconnects."_s);
}

void LogicTest::cancelledStagingRowsAreNotPublished() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DeviceWork worker({dir.path(), dir.path(), dir.path(), dir.path()}, u"000A27000000F00D"_s);
    DeviceWork::StagingScan scanned;
    scanned.playlists.emplace();
    WorkResult output;
    const std::atomic_bool cancel{true};
    QCOMPARE(worker.readStaging(output, scanned, {&cancel}).code, u"Cancelled"_s);
    QVERIFY(!output.stagingChanged);
    QVERIFY(output.tracks.isEmpty());
}

void LogicTest::playlistSaveSurvivesRefreshFailure() {
    QTemporaryDir root;
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{root.filePath(u"config"_s), root.filePath(u"data"_s),
                      root.filePath(u"cache"_s), root.filePath(u"stage"_s)};
    const auto staging = root.filePath(u"stage"_s);
    QVERIFY(StagingFolder(staging).initialize({guid, {}, {}}));
    QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, staging}}).ok());
    DeviceWork worker(paths, guid);
    const std::atomic_bool cancel{false};
    QVERIFY(worker.run({Operation::Refresh}, cancel, [](const auto &) {}).result.ok());
    DeviceRequest request{Operation::SavePlaylist};
    request.argument = uR"({"id":"","revision":"","name":"Committed"})"_s;
    request.beginSyncPublication = [&] {
        const auto database = QDir(staging).filePath(u".iput/state.db"_s);
        return QFile::remove(database) && QDir().mkdir(database);
    };
    const auto result = worker.run(request, cancel, [](const auto &) {});
    QVERIFY(QFileInfo::exists(QDir(staging).filePath(u"Playlists/Committed.m3u8"_s)));
    QVERIFY2(result.result.ok(), qPrintable(result.result.message));
    QVERIFY(!result.publicationNotice.isEmpty());
    QVERIFY(!result.stagingChanged);
    QVERIFY(result.stagingInvalidated);
    QVERIFY(result.problems.staging && !result.problems.staging->isEmpty());
}

void LogicTest::playlistCancellationSkipsReconciliation() {
    QTemporaryDir root;
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{root.filePath(u"config"_s), root.filePath(u"data"_s),
                      root.filePath(u"cache"_s), root.filePath(u"stage"_s)};
    const auto staging = root.filePath(u"stage"_s);
    QVERIFY(StagingFolder(staging).initialize({guid, {}, {}}));
    QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, staging}}).ok());
    DeviceWork worker(paths, guid);
    std::atomic_bool cancel{false};
    QVERIFY(worker.run({Operation::Refresh}, cancel, [](const auto &) {}).result.ok());
    DeviceRequest request{Operation::SavePlaylist};
    request.argument = uR"({"id":"","revision":"","name":"Cancelled"})"_s;
    request.beginSyncPublication = [&] {
        cancel = true;
        return false;
    };
    QList<BackgroundPhase> phases;
    const auto result =
        worker.run(request, cancel, [&](const auto &progress) { phases.append(progress.phase); });
    QCOMPARE(result.result.code, u"Cancelled"_s);
    QVERIFY(!QFileInfo::exists(QDir(staging).filePath(u"Playlists/Cancelled.m3u8"_s)));
    QVERIFY(!phases.contains(BackgroundPhase::ScanStaging));
    QVERIFY(!result.stagingChanged);
}

void LogicTest::rewriteCancelledDuringLastItem_data() {
    QTest::addColumn<bool>("edit");
    QTest::newRow("Edit") << true;
    QTest::newRow("CleanUp") << false;
}

void LogicTest::rewriteCancelledDuringLastItem() {
    QFETCH(bool, edit);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{dir.path(), dir.path(), dir.path(), dir.path()};
    const auto staging = dir.filePath(u"stage"_s);
    QVERIFY(StagingFolder(staging).initialize({guid, {}, {}}));
    QVERIFY(QDir(staging).mkdir(u"Music"_s));
    const auto path = u"Music/Song.mp3"_s;
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s,
                                 QDir(staging).filePath(path)},
                                error),
             error.constData());
    QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, staging}}).ok());
    DeviceWork worker(paths, guid);
    DeviceRequest request{edit ? Operation::Edit : Operation::CleanUp};
    request.argument = u"all"_s;
    if (edit) {
        request.ids.append(path);
        request.edit = parseEditFields({{u"title"_s, u"Changed"_s}});
    }
    std::atomic_bool cancel{false};
    const auto output = worker.run(request, cancel, [&](const Progress &) { cancel = true; });
    QVERIFY(cancel.load());
    QCOMPARE(output.result.code, u"Cancelled"_s);
}

void LogicTest::localMediaPreview() {
    const QTemporaryDir scratch;
    QVERIFY(scratch.isValid());
    const QDir library(scratch.filePath(u"library"_s));
    const QDir staging(scratch.filePath(u"staging"_s));
    QVERIFY(library.mkpath(u"."_s));
    QVERIFY(staging.mkpath(u"Music Videos"_s));
    const auto songPath = library.filePath(u"preview.mp3"_s);
    const auto videoPath = staging.filePath(u"Music Videos/preview.mp4"_s);
    QByteArray error;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.3"_s, songPath}, error),
        error.constData());
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"color=s=160x90:d=0.3"_s, u"-c:v"_s,
                                 u"libx264"_s, videoPath},
                                error),
             error.constData());

    const Paths paths{scratch.filePath(u"config"_s), scratch.filePath(u"data"_s),
                      scratch.filePath(u"cache"_s), staging.path()};
    const std::atomic_bool cancel{false};
    const auto ignore = [](const Progress &) {};
    const QJsonObject settings{
        {u"libraryFolders"_s, QJsonArray{QJsonObject{{u"path"_s, library.path()},
                                                     {u"videoKind"_s, u"music-videos"_s}}}}};
    auto indexed = refreshLibrary(paths, settings, true, cancel, ignore);
    QVERIFY2(indexed.result.ok(), qPrintable(indexed.result.message));
    QCOMPARE(indexed.tracks.size(), 1);
    const auto libraryRow = presentRow(indexed.tracks.first(), RowSurface::Library);
    QCOMPARE(libraryRow.value(u"previewPath"_s).toString(), songPath);
    QCOMPARE(libraryRow.value(u"canPreview"_s), QVariant(true));
    QVERIFY(libraryRow.value(u"videoResolution"_s).toString().isEmpty());

    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(StagingFolder(staging.path()).initialize({guid, {}, {}}));
    Settings state(paths.deviceState(guid));
    QVERIFY(state.save({{u"StagingPath"_s, staging.path()}}).ok());
    DeviceWork worker(paths, guid);
    auto staged = worker.run({Operation::Refresh}, cancel, ignore);
    QVERIFY2(staged.result.ok(), qPrintable(staged.result.message));
    QCOMPARE(staged.tracks.size(), 1);
    const auto video = presentRow(staged.tracks.first(), RowSurface::Staging);
    QCOMPARE(video.value(u"previewPath"_s).toString(), videoPath);
    QCOMPARE(video.value(u"canPreview"_s), QVariant(true));
    QCOMPARE(video.value(u"videoResolution"_s).toString(), u"160x90"_s);

    auto blocked = trackRow(u"device"_s, TrackTags{.kind = MediaKind::MusicVideo}, 1, 1);
    setPreviewMedia(blocked, videoPath, staging.path());
    QVERIFY(!blocked.contains(u"previewPath"_s));
    for (const auto &status : {u"offline"_s, u"will-be-removed"_s}) {
        auto hidden = video;
        hidden[u"state"_s] = status;
        const auto row = presentRow(hidden, RowSurface::Staging);
        QVERIFY(!row.value(u"canPreview"_s).toBool());
        QVERIFY(row.value(u"previewPath"_s).toString().isEmpty());
    }
    for (const auto &kind : {u"album"_s, u"artist"_s, u"playlist"_s, u"folder"_s}) {
        const auto row =
            presentRow({{u"kind"_s, kind}, {u"previewPath"_s, songPath}}, RowSurface::Library);
        QVERIFY(!row.value(u"canPreview"_s).toBool());
        QVERIFY(row.value(u"previewPath"_s).toString().isEmpty());
    }
    QVERIFY(QFile::remove(songPath));
    QCOMPARE(presentRow(indexed.tracks.first(), RowSurface::Library), libraryRow);
    const auto refreshed = refreshLibrary(paths, settings, false, cancel, ignore);
    QVERIFY2(refreshed.result.ok(), qPrintable(refreshed.result.message));
    QCOMPARE(refreshed.tracks.size(), 1);
    const auto missing = presentRow(refreshed.tracks.first(), RowSurface::Library);
    QCOMPARE(missing.value(u"canPreview"_s), QVariant(false));
    QVERIFY(missing.value(u"previewPath"_s).toString().isEmpty());
}

void LogicTest::immediateOpenDecision() {
    QVERIFY(shouldOpenAppImmediately(PlugAction::OpenIPut, true, false));
    QVERIFY(!shouldOpenAppImmediately(PlugAction::OpenIPut, false, false));
    QVERIFY(!shouldOpenAppImmediately(PlugAction::OpenIPut, true, true));
    QVERIFY(!shouldOpenAppImmediately(PlugAction::DoNothing, true, false));
    QVERIFY(!shouldOpenAppImmediately(PlugAction::SyncAndEject, true, false));
    QVERIFY(!checkDeviceSession({}, {}, true).graphical);
}

void LogicTest::backgroundProgressProperties() {
    const QDBusConnection bus(u"background-job"_s);
    JobObject job(bus, 1, u"backup"_s, noObject(), [] {}, nullptr);
    job.start();
    job.update(initialBackgroundProgress(Operation::Prepare));
    QCOMPARE(job.property("ProgressText").toString(), u"Mounting iPod..."_s);
    job.update(backupJobProgress({u"copy"_s, 1, 4, 4000, 8000, u"iPod_Control/song.mp3"_s}));
    QCOMPARE(job.property("Progress").toDouble(), 0.5);
    QCOMPARE(job.property("BytesDone").toULongLong(), 4000);
    QCOMPARE(job.property("BytesTotal").toULongLong(), 8000);
    QCOMPARE(job.property("CurrentItem").toString(), u"song.mp3"_s);
    QCOMPARE(job.property("ProgressText").toString(),
             u"Backing up iPod (1 of 4) (4 KB of 8 KB): song.mp3 -- do not unplug"_s);
    job.update(backupJobProgress({u"verify"_s, 3, 4, 4999, 8000, u"ArtworkDB"_s}));
    QCOMPARE(job.property("Progress").toDouble(), 0.75);
    QCOMPARE(job.property("ProgressText").toString(),
             u"Verifying backup (3 of 4) (5 KB of 8 KB): ArtworkDB..."_s);
    job.update(stagingJobProgress({2, 5, u"clip.m4v"_s}));
    QCOMPARE(job.property("ItemsDone").toUInt(), 2);
    QCOMPARE(job.property("ItemsTotal").toUInt(), 5);
    QCOMPARE(job.property("BytesTotal").toULongLong(), 0);
    QCOMPARE(job.property("ProgressText").toString(),
             u"Checking staging files: clip.m4v (2 of 5)..."_s);
    job.finish({});
    QVERIFY(job.property("ProgressText").toString().startsWith(u"done"_s));
}

void LogicTest::devicePlanReusesFingerprints() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir mount(temp.filePath(u"mount"_s));
    QVERIFY(mount.mkpath(u"iPod_Control/Device"_s));
    QVERIFY(mount.mkpath(u"iPod_Control/Music/F00"_s));
    QVERIFY(mount.mkpath(u"iPod_Control/iTunes"_s));
    QFile raw(QFINDTESTDATA("../fixtures/SysInfoExtended"));
    QVERIFY(raw.open(QIODevice::ReadOnly));
    const auto rawIdentity = raw.readAll();
    const auto guid = parseIdentity(rawIdentity).guid;
    QVERIFY(!guid.isEmpty());
    QCOMPARE(writeIdentityFiles(mount.path(), rawIdentity, parseIdentity(rawIdentity, guid)),
             QString{});
    QFile source(temp.filePath(u"fixture.mp3"_s));
    QVERIFY(source.open(QIODevice::WriteOnly));
    QCOMPARE(source.write("placeholder media"), 17);
    source.close();
    GpodDatabase db;
    QCOMPARE(db.open(mount.path(), DatabaseMode::CreateNew, guid), QString{});
    TrackInput input;
    input.mediaFile = source.fileName();
    input.durationMs = 1000;
    input.tags.title = u"Fixture track"_s;
    input.tags.kind = MediaKind::Music;
    const auto added = db.addTrack(input);
    QCOMPARE(added.error, QString{});
    QCOMPARE(db.write(), QString{});
    const auto media = db.tracks().first();
    db.close();

    const Paths paths{temp.filePath(u"config"_s), temp.filePath(u"data"_s),
                      temp.filePath(u"cache"_s), temp.filePath(u"staging"_s)};
    const QDir staging(paths.staging);
    QVERIFY(staging.mkpath(u"Music"_s));
    const auto stagedPath = staging.filePath(u"Music/staged.mp3"_s);
    QVERIFY(QFile::copy(source.fileName(), stagedPath));
    QStringList hashed;
    qint64 bytesRead = 0;
    int inspected = 0;
    QVariantMap observed;
    bool factsBeforeRead = true;
    const StagingMedia readers{
        .readers = {[&](const QString &path) {
                        ++inspected;
                        QFile file(path);
                        if (!file.open(QIODevice::ReadOnly) || file.read(1).isEmpty())
                            return ProbeResult{};
                        ++bytesRead;
                        ProbeResult probe{path, Container::Mp3, file.size(), 1000};
                        probe.streams.append(
                            ProbeStream{.type = StreamType::Audio, .codec = u"mp3"_s});
                        return probe;
                    },
                    [&](const QString &path, Container) -> std::optional<ReadTagsResult> {
                        QFile file(path);
                        if (!file.open(QIODevice::ReadOnly) || file.read(1).isEmpty())
                            return std::nullopt;
                        ++bytesRead;
                        return ReadTagsResult{.tags = {.title = u"Staged fixture"_s}};
                    }},
        .fingerprint = [&](int fd, qint64 size, const FingerprintProgress &report) {
            factsBeforeRead &= observed.contains(u"FreeBytes"_s) &&
                               observed.value(u"MusicBytes"_s).toULongLong() == 17 &&
                               observed.value(u"VideoBytes"_s).toULongLong() == 0 &&
                               observed.value(u"TrackCount"_s).toUInt() == 1;
            hashed.append(QFile::symLinkTarget(u"/proc/self/fd/%1"_s.arg(fd)));
            qint64 last = 0;
            return scanFingerprint(fd, size, [&](qint64 total) {
                bytesRead += total - last;
                last = total;
                return report(total);
            });
        }};
    const QByteArray original = sha256File(media.mediaPath);
    std::atomic_bool cancel{false};
    double readRate = 0;
    for (int run = 0; run < 4; ++run) {
        if (run == 2) {
            QFile edited(media.mediaPath);
            QVERIFY(edited.open(QIODevice::ReadWrite));
            QCOMPARE(edited.write("!"), 1); // The same size, so it could still be the staged copy.
            QVERIFY(edited.flush());
            QVERIFY(edited.setFileTime(QDateTime::currentDateTime().addSecs(10),
                                       QFileDevice::FileModificationTime));
        }
        if (run == 3) {
            QFile database(classicDatabasePath(mount.path()));
            QVERIFY(database.open(QIODevice::ReadWrite));
            QVERIFY(database.setFileTime(QDateTime::currentDateTime().addSecs(5),
                                         QFileDevice::FileModificationTime));
        }
        DeviceWork work(paths, guid);
        work.m_mount = mount.path();
        QVERIFY(work.m_state
                    .save({{u"StagingPath"_s, staging.path()}, {u"ReadBytesPerSecond"_s, readRate}})
                    .ok());
        work.m_staging = std::make_unique<StagingFolder>(staging.path(), readers);
        QVERIFY(work.m_staging->initialize({guid, {}, {}}));
        const auto cached = work.m_staging->readDeviceCatalog(mount.path());
        QCOMPARE(cached.has_value(), run == 1 || run == 2);
        if (cached)
            QCOMPARE(cached->dirty, run == 2);
        WorkResult out;
        const QDBusConnection bus(u"device-check-progress"_s);
        JobObject job(bus, 1, u"refresh"_s, noObject(), [] {}, nullptr);
        job.start();
        QStringList texts;
        qsizetype stagingDone = -1, checking = -1;
        bool finishedBytes = false;
        const auto result = work.planMountedDevice(
            {Operation::Refresh}, out, cancel, false, {}, [&](const Progress &p) {
                job.update(p);
                observed.insert(p.observedProperties);
                if (p.phase == BackgroundPhase::ScanStaging && p.done == p.total &&
                    p.current.isEmpty()) {
                    stagingDone = texts.size();
                    QCOMPARE(p.bytesRead, run == 0 ? 17u : 0u);
                }
                if (p.phase == BackgroundPhase::CheckDevice && checking < 0)
                    checking = texts.size();
                texts.append(job.property("ProgressText").toString());
                if (p.phase == BackgroundPhase::CheckDevice && p.done == p.total) {
                    QCOMPARE(job.property("Progress").toDouble(), 1.0);
                    QCOMPARE(job.property("BytesDone").toULongLong(), 17ULL);
                    finishedBytes = true;
                }
            });
        QVERIFY2(result.ok(), qPrintable(result.message));
        const auto measured = loadFirstSyncRates(work.m_state.value).readBytesPerSecond;
        QVERIFY(measured > 0);
        // A cached reconnect must not replace the sample, not even when the database was read again.
        if (run == 1 || run == 3)
            QCOMPARE(measured, readRate);
        readRate = measured;
        QVERIFY(stagingDone >= 0 && checking > stagingDone);
        QVERIFY(texts.value(stagingDone).startsWith(u"Checking staging files (1 of 1)"_s));
        QCOMPARE(texts.value(checking), u"Checking iPod tracks (0 of 1)..."_s);
        QCOMPARE(texts.value(stagingDone + 1), u"Preparing sync plan..."_s);
        QVERIFY(texts.indexOf(u"Preparing sync plan..."_s, checking) > checking);
        QVERIFY(finishedBytes);
        QVERIFY(factsBeforeRead);
        QCOMPARE(work.m_tracks.value(media.dbid).fingerprint,
                 run >= 2 ? sha256File(media.mediaPath) : original);
        if (run == 0)
            QCOMPARE(hashed, (QStringList{stagedPath, media.mediaPath}));
        else if (run == 1 || run == 3)
            QVERIFY(hashed.isEmpty());
        else
            QCOMPARE(hashed, QStringList{media.mediaPath});
        hashed.clear();
        QCOMPARE(bytesRead, run == 0 ? 36 : run == 2 ? 17 : 0);
        QCOMPARE(inspected, 1);
        bytesRead = 0;
        observed.clear();
    }
}

void LogicTest::firstImportReadsEachTrackOnce() {
    ImportFixture ipod;
    // Two tracks have the same size and two the same bytes; neither is a reason to read again.
    const QByteArray large(2 * 1024 * 1024 + 3, 'a');
    QVERIFY(
        ipod.create({large, QByteArray(5000, 'b'), QByteArray(5000, 'c'), QByteArray(5000, 'c')}));
    MediaWatch watch(ipod.mount.filePath(u"iPod_Control/Music"_s));
    QVERIFY(watch.valid());
    const std::atomic_bool cancel{false};
    WorkResult first;
    const auto imported = connectOnce(ipod, first, cancel);
    QVERIFY2(imported.ok(), qPrintable(imported.message));
    QCOMPARE(first.importedCount, 4u);
    const auto passes = watch.passes();
    for (const auto &path : std::as_const(ipod.media))
        QCOMPARE(passes.value(path), 1);
    for (const auto &path : std::as_const(ipod.media))
        QCOMPARE(ipod.bytesRead.value(path), QFileInfo(path).size());
    QCOMPARE(ipod.strays, QStringList{});
    const auto ids = ipod.media.keys();
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
    if (QTest::currentTestFailed())
        return;

    const auto total = quint64(ipod.totalRead());
    Progress last;
    for (const auto &event : std::as_const(ipod.progress)) {
        QVERIFY(event.phase != BackgroundPhase::CheckDevice); // Nothing staged to compare with.
        if (event.phase == BackgroundPhase::ImportDevice)
            last = event;
    }
    QCOMPARE(last.done, 4u);
    QCOMPARE(last.bytes, total);
    QCOMPARE(last.totalBytes, total);
    QCOMPARE(last.bytesRead, total);
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.load().ok());
    QVERIFY(state.value.value(u"InitialImport"_s).toBool());
    QVERIFY(loadFirstSyncRates(state.value).readBytesPerSecond > 0);

    WorkResult second;
    const auto repeated = connectOnce(ipod, second, cancel);
    QVERIFY2(repeated.ok(), qPrintable(repeated.message));
    QCOMPARE(second.importedCount, 0u);
    QVERIFY(watch.passes().isEmpty());
    QCOMPARE(ipod.totalRead(), 0);
    QCOMPARE(second.properties.value(u"PendingAdds"_s).toUInt(), 0u);
    QCOMPARE(second.properties.value(u"PendingUpdates"_s).toUInt(), 0u);
    QCOMPARE(second.properties.value(u"PendingRemoves"_s).toUInt(), 0u);
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
}

void LogicTest::importReadsOnlyPossibleCopiesTwice() {
    ImportFixture ipod;
    QVERIFY(ipod.create({QByteArray(3000, 'a'), QByteArray(4000, 'b'), QByteArray(5000, 'c')}));
    // Staged earlier by the user: the bytes of one track, and another file of a track's size.
    const auto same = u"Music/same.mp3"_s, other = u"Music/other.mp3"_s;
    QVERIFY(writeBytes(ipod.staging.filePath(same), QByteArray(3000, 'a')));
    QVERIFY(writeBytes(ipod.staging.filePath(other), QByteArray(4000, 'x')));
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto result = connectOnce(ipod, out, cancel);
    QVERIFY2(result.ok(), qPrintable(result.message));
    QCOMPARE(out.importedCount, 2u);
    QHash<qint64, qint64> readBySize;
    for (auto it = ipod.bytesRead.cbegin(); it != ipod.bytesRead.cend(); ++it)
        readBySize.insert(QFileInfo(it.key()).size(), it.value());
    // Matched by hash alone, hashed and then imported, and imported without a hash.
    QCOMPARE(readBySize, (QHash<qint64, qint64>{{3000, 3000}, {4000, 8000}, {5000, 5000}}));
    QCOMPARE(ipod.strays, QStringList{});
    QCOMPARE(ipod.stagedFiles().size(), 4);
    QCOMPARE(sha256File(ipod.staging.filePath(other)),
             QCryptographicHash::hash(QByteArray(4000, 'x'), QCryptographicHash::Sha256));
    QCOMPARE(out.properties.value(u"PendingAdds"_s).toUInt(), 1u); // Only the user's own file.

    WorkResult again;
    QVERIFY(connectOnce(ipod, again, cancel).ok());
    QCOMPARE(again.importedCount, 0u);
    QCOMPARE(ipod.totalRead(), 0);
    QCOMPARE(ipod.stagedFiles().size(), 4);
}

void LogicTest::importAdoptsAnUnrecordedCopy_data() {
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("ready to sync") << QByteArray(3000, 'a');
    QTest::newRow("not ready to sync") << "broken" + QByteArray(3000, 'a');
}

// What a kill between publishing a file and recording it leaves behind.
void LogicTest::importAdoptsAnUnrecordedCopy() {
    QFETCH(QByteArray, bytes);
    ImportFixture ipod;
    QVERIFY(ipod.create({bytes, QByteArray(4000, 'b')}));
    QVERIFY(writeBytes(ipod.staging.filePath(u"Music/published.mp3"_s), bytes));
    const std::atomic_bool cancel{false};
    for (int run = 0; run < 2; ++run) {
        WorkResult out;
        const auto result = connectOnce(ipod, out, cancel);
        QVERIFY2(result.ok(), qPrintable(result.message));
        QCOMPARE(out.imports.skipped.size(), 0);
        QCOMPARE(ipod.stagedFiles().size(), 2);
        QCOMPARE(ipod.totalRead(), run == 0 ? bytes.size() + 4000 : 0);
    }
    QCOMPARE(sha256File(ipod.staging.filePath(u"Music/published.mp3"_s)),
             QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));
}

// A staged copy made from a Library file, converted or not, belongs to that file. An iPod track with
// the same bytes must not turn it into an imported one, and it must not be imported beside it.
void LogicTest::importKeepsLibraryCopies() {
    ImportFixture ipod;
    const QByteArray bytes(3000, 'a');
    QVERIFY(ipod.create({bytes, QByteArray(4000, 'b')}));
    const auto path = u"Music/converted.mp3"_s;
    QVERIFY(writeBytes(ipod.staging.filePath(path), bytes));
    const QJsonObject links{
        {u"library-id"_s,
         QJsonObject{{u"path"_s, path},
                     {u"fingerprint"_s,
                      QString::fromLatin1(
                          QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex())},
                     {u"recipe"_s, audioConversionRecipeId(MusicAudioFormat::Mp3)}}}};
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.save({{u"LibraryLinks"_s, links}}).ok());
    const std::atomic_bool cancel{false};
    for (int run = 0; run < 2; ++run) {
        WorkResult out;
        const auto result = connectOnce(ipod, out, cancel);
        QVERIFY2(result.ok(), qPrintable(result.message));
        QCOMPARE(ipod.stagedFiles().size(), 2);
        QCOMPARE(ipod.totalRead(), run == 0 ? 7000 : 0);
        QVERIFY(state.load().ok());
        QCOMPARE(state.value.value(u"LibraryLinks"_s).toObject(), links);
        QCOMPARE(state.value.value(u"Imported"_s).toArray().size(), 1);
        QVERIFY(!state.value.value(u"Imported"_s).toArray().contains(path));
        const auto record = StagingFolder(ipod.staging.path()).readLastSync();
        QVERIFY(record && record->size() == 1 && !record->contains(path));
        QCOMPARE(out.properties.value(u"PendingAdds"_s).toUInt(), 0u); // It is already there.
    }
}

void LogicTest::adoptsOnlyFilesThatAreStillThere_data() {
    QTest::addColumn<bool>("ready");
    QTest::addColumn<bool>("removed");
    QTest::addColumn<bool>("syncing");
    for (const bool ready : {true, false})
        for (const bool removed : {true, false})
            for (const bool syncing : {false, true})
                QTest::addRow("%s, %s, %s", ready ? "ready" : "not ready",
                              removed ? "removed" : "edited", syncing ? "sync" : "connection")
                    << ready << removed << syncing;
}

// A record for a file that is gone would count as a removal by the user, and a sync would then
// delete the track on the iPod.
void LogicTest::adoptsOnlyFilesThatAreStillThere() {
    QFETCH(bool, ready);
    QFETCH(bool, removed);
    QFETCH(bool, syncing);
    ImportFixture ipod;
    const auto bytes = (ready ? QByteArray{} : QByteArray("broken")) + QByteArray(3000, 'a');
    QVERIFY(ipod.create({bytes, QByteArray(4000, 'b')}));
    const auto path = u"Music/published.mp3"_s;
    const auto file = ipod.staging.filePath(path);
    QVERIFY(writeBytes(file, bytes));
    const auto adopted =
        ipod.hashes.key(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));
    QVERIFY(adopted);
    // The last moment before the record is saved, after the scan has seen the file.
    bool changed = false;
    ipod.flush = [&](const QString &directory) {
        if (!std::exchange(changed, true) &&
            !(removed ? QFile::remove(file) : writeBytes(file, QByteArray(3500, 'n'))))
            return false;
        return flushFilesystem(directory);
    };
    if (syncing)
        ipod.operation = Operation::Sync;
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto result = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        // A sync records what the plan calls unchanged.
        return work.m_plan.unchanged.contains(path) || work.m_plan.removes.contains(adopted)
                   ? Result{u"Failed"_s, u"The plan still trusts the file"_s}
                   : Result{};
    });
    QVERIFY(changed);
    QVERIFY2(result.ok(), qPrintable(result.message));
    const auto recorded = [&](quint64 id) {
        const auto record = StagingFolder(ipod.staging.path()).readLastSync();
        return record && std::ranges::any_of(*record, [id](const auto &e) { return e.dbid == id; });
    };
    QVERIFY(!recorded(adopted));
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.load().ok());
    QVERIFY(!state.value.value(u"Imported"_s).toArray().contains(path));

    ipod.operation = Operation::Prepare;
    WorkResult next;
    const auto again = connectOnce(ipod, next, cancel);
    QVERIFY2(again.ok(), qPrintable(again.message));
    QCOMPARE(next.properties.value(u"PendingRemoves"_s).toUInt(), 0u);
    if (ready) { // The fixture's probe refuses the other one, so it can't be imported.
        QVERIFY(recorded(adopted));
        QCOMPARE(ipod.stagedFiles().size(), removed ? 2 : 3);
    }
}

void LogicTest::recordsOnlyNewCopiesThatAreStillThere_data() {
    QTest::addColumn<bool>("removed");
    QTest::addColumn<bool>("syncing");
    for (const bool removed : {true, false})
        for (const bool syncing : {false, true})
            QTest::addRow("%s, %s", removed ? "removed" : "edited", syncing ? "sync" : "connection")
                << removed << syncing;
}

// Another program can touch a new copy before its batch is recorded. If the copy is gone, a record
// would make the next sync delete the track on the iPod. If it was edited, no record would leave
// the edited file and the track beside each other.
void LogicTest::recordsOnlyNewCopiesThatAreStillThere() {
    QFETCH(bool, removed);
    QFETCH(bool, syncing);
    ImportFixture ipod;
    QVERIFY(ipod.create(manyTracks(4, 0)));
    QString touched; // Relative to staging.
    QByteArray original;
    ipod.flush = [&](const QString &directory) {
        if (touched.isEmpty()) {
            touched = ipod.stagedFiles().first();
            const auto file = ipod.staging.filePath(touched);
            original = sha256File(file);
            if (!(removed ? QFile::remove(file) : writeBytes(file, QByteArray(7000, 'n'))))
                return false;
        }
        return flushFilesystem(directory);
    };
    if (syncing)
        ipod.operation = Operation::Sync;
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto result = connectOnce(ipod, out, cancel);
    QVERIFY2(result.ok(), qPrintable(result.message));
    const auto victim = ipod.hashes.key(original);
    QVERIFY(victim);
    QCOMPARE(out.properties.value(u"PendingRemoves"_s).toUInt(), 0u);
    QCOMPARE(out.properties.value(u"PendingAdds"_s).toUInt(), 0u);
    QCOMPARE(out.properties.value(u"PendingUpdates"_s).toUInt(), removed ? 0u : 1u);
    const auto record = StagingFolder(ipod.staging.path()).readLastSync();
    QVERIFY(record);
    QCOMPARE(record->contains(touched), !removed);
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.load().ok());
    QCOMPARE(state.value.value(u"Imported"_s).toArray().contains(touched), !removed);

    ipod.operation = Operation::Prepare;
    WorkResult next;
    const auto again = connectOnce(ipod, next, cancel);
    QVERIFY2(again.ok(), qPrintable(again.message));
    QCOMPARE(next.importedCount, removed ? 1u : 0u);
    QCOMPARE(next.properties.value(u"PendingRemoves"_s).toUInt(), 0u);
    QCOMPARE(ipod.stagedFiles().size(), 4);
    if (removed) {
        const auto ids = ipod.media.keys();
        verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
    }
}

void LogicTest::importSkipsOnlyTheFailingTrack_data() {
    QTest::addColumn<QString>("fault");
    QTest::addColumn<QString>("kind");
    QTest::newRow("disappears") << u"remove"_s << u"fingerprint-unreadable"_s;
    QTest::newRow("cannot be read") << u"read"_s << u"fingerprint-unreadable"_s;
    QTest::newRow("changes before its copy") << u"change"_s << u"fingerprint-changed"_s;
    QTest::newRow("changes during its copy") << u"grow"_s << u"fingerprint-changed"_s;
}

void LogicTest::importSkipsOnlyTheFailingTrack() {
    QFETCH(QString, fault);
    QFETCH(QString, kind);
    ImportFixture ipod;
    QVERIFY(ipod.create({QByteArray(3000, 'a'), QByteArray(4000, 'b'), QByteArray(5000, 'c')}));
    const auto ids = ipod.media.keys();
    const auto victim = ids.at(1);
    const auto path = ipod.media.value(victim);
    const auto original = [&] {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    }();
    ipod.beforeCopy = [&](const QString &source) -> std::optional<HashedCopy> {
        if (source == ipod.media.value(ids.first())) {
            if (fault == u"remove")
                QFile::remove(path);
            else if (fault == u"change")
                writeBytes(path, original + "more");
        } else if (source == path) {
            if (fault == u"read")
                return HashedCopy{CopyFailure::Read, {}};
            if (fault == u"grow") // The file was opened; it no longer matches when the copy ends.
                writeBytes(path, original + "more");
        }
        return std::nullopt;
    };
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto result = connectOnce(ipod, out, cancel);
    QVERIFY2(result.ok(), qPrintable(result.message));
    QCOMPARE(out.importedCount, 2u);
    QCOMPARE(out.imports.skipped.size(), 1);
    QCOMPARE(out.imports.skipped.first().id, QString::number(victim));
    QCOMPARE(out.imports.skipped.first().reasonKind, kind);
    QCOMPARE(out.imports.skipped.first().reason, importFailureReason(kind));
    verifyImported(ipod, {ids.first(), ids.last()});
    if (QTest::currentTestFailed())
        return;

    // Once it can be read again, the next connection imports just that track.
    ipod.beforeCopy = {};
    QVERIFY(writeBytes(path, original));
    WorkResult next;
    QVERIFY(connectOnce(ipod, next, cancel).ok());
    QCOMPARE(next.importedCount, 1u);
    QCOMPARE(ipod.totalRead(), original.size());
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
}

void LogicTest::refusedTracksAreReadOnce_data() {
    QTest::addColumn<QString>("then"); // What is different at the third connection.
    QTest::newRow("nothing changes") << QString{};
    QTest::newRow("another file") << u"file"_s;
    QTest::newRow("another ffprobe") << u"tool"_s;
    QTest::newRow("other rules") << u"rules"_s;
}

// The iPod plays Apple Lossless, protected, AIFF and WAV files, but iPut can't import them.
void LogicTest::refusedTracksAreReadOnce() {
    QFETCH(QString, then);
    const QTemporaryDir tools;
    const auto path = qgetenv("PATH");
    const auto restorePath = qScopeGuard([&] { qputenv("PATH", path); });
    const auto installProbe = [&](const QByteArray &comment) {
        const auto tool = tools.filePath(u"ffprobe"_s);
        const auto real =
            QStandardPaths::findExecutable(u"ffprobe"_s, QString::fromLocal8Bit(path).split(u':'));
        return writeBytes(tool, "#!/bin/sh\n# " + comment + "\nexec '" + real.toLocal8Bit() +
                                    "' \"$@\"\n") &&
               QFile::setPermissions(tool, QFile::ReadOwner | QFile::ExeOwner | QFile::WriteOwner);
    };
    QVERIFY(installProbe("first"));
    qputenv("PATH", tools.path().toLocal8Bit() + ':' + path);

    ImportFixture ipod;
    ipod.realProbe = true;
    QVERIFY(ipod.create(manyTracks(5, 0)));
    struct Format {
        QString suffix;
        QStringList codec;
        QString reason;
    };
    const auto codec = u"unsupported-codec"_s, container = u"unsupported-container"_s;
    const QList<Format> formats{
        {u"m4a"_s, {u"-c:a"_s, u"alac"_s, u"-f"_s, u"ipod"_s}, codec},
        {u"m4p"_s, {u"-c:a"_s, u"aac"_s, u"-f"_s, u"ipod"_s}, codec},
        {u"aif"_s, {u"-c:a"_s, u"pcm_s16be"_s, u"-f"_s, u"aiff"_s}, container},
        {u"wav"_s, {u"-c:a"_s, u"pcm_s16le"_s, u"-f"_s, u"wav"_s}, container},
        {u"mp3"_s, {u"-c:a"_s, u"libmp3lame"_s, u"-f"_s, u"mp3"_s}, {}},
    };
    QMap<quint64, QString> refused; // Track ID to the reason.
    quint64 playable = 0;
    QByteArray error;
    const auto encode = [&](const Format &format, int frequency) {
        const auto file = ipod.temp.filePath(u"encoded."_s + format.suffix);
        QFile::remove(file);
        const auto tone = u"sine=frequency=%1:duration=1"_s.arg(frequency);
        return iput::test::ffmpeg(QStringList{u"-f"_s, u"lavfi"_s, u"-i"_s, tone} + format.codec +
                                      QStringList{file},
                                  error)
                   ? file
                   : QString{};
    };
    const auto ids = ipod.media.keys();
    for (qsizetype i = 0; i < ids.size(); ++i) {
        const auto &format = formats.at(i);
        const auto file = encode(format, 300 + 50 * int(i));
        QVERIFY2(!file.isEmpty(), error.constData());
        QVERIFY(ipod.replaceMedia(ids.at(i), file, format.suffix));
        if (format.reason.isEmpty())
            playable = ids.at(i);
        else
            refused.insert(ids.at(i), format.reason);
    }

    MediaWatch watch(ipod.mount.filePath(u"iPod_Control/Music"_s));
    QVERIFY(watch.valid());
    const std::atomic_bool cancel{false};
    const auto skipped = [](const WorkResult &out) {
        QMap<quint64, QString> reasons;
        for (const auto &skip : out.imports.skipped)
            reasons.insert(skip.id.toULongLong(), skip.reasonKind);
        return reasons;
    };
    // Connects and says how often each track was read.
    const auto connected = [&](WorkResult &out) {
        const auto result = connectOnce(ipod, out, cancel);
        auto passes = result.ok() ? watch.passes() : QHash<QString, int>{{result.message, -1}};
        QMap<quint64, int> reads;
        for (auto pass = passes.cbegin(); pass != passes.cend(); ++pass)
            reads.insert(ipod.media.key(pass.key()), pass.value());
        return reads;
    };
    QMap<quint64, int> once;
    for (const auto id : ids)
        once.insert(id, 1);
    WorkResult first;
    QCOMPARE(connected(first), once);
    QCOMPARE(first.importedCount, 1u);
    QCOMPARE(skipped(first), refused);

    WorkResult second;
    QCOMPARE(connected(second), (QMap<quint64, int>{}));
    QCOMPARE(second.importedCount, 0u);
    QCOMPARE(skipped(second), refused);
    for (qsizetype i = 0; i < refused.size(); ++i)
        QCOMPARE(second.imports.skipped.at(i).reason, first.imports.skipped.at(i).reason);
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.load().ok());
    QCOMPARE(loadImportSkips(state.value).size(), refused.size());
    QVERIFY(state.value.value(u"InitialImport"_s).toBool());
    verifyImported(ipod, {playable});
    if (QTest::currentTestFailed())
        return;

    auto expected = refused;
    QMap<quint64, int> read;
    QSet<quint64> imported{playable};
    if (then == u"file") { // The user's Apple Lossless track is now an AAC one, at the same path.
        const auto id = refused.firstKey();
        const auto file = encode({u"m4a"_s, {u"-c:a"_s, u"aac"_s, u"-f"_s, u"ipod"_s}, {}}, 900);
        QVERIFY2(!file.isEmpty(), error.constData());
        QFile bytes(file);
        QVERIFY(bytes.open(QIODevice::ReadOnly));
        QVERIFY(writeBytes(ipod.media.value(id), bytes.readAll()));
        ipod.hashes.insert(id, sha256File(file));
        watch.passes(); // Not the test's own.
        expected.remove(id);
        read.insert(id, 1);
        imported.insert(id);
    } else if (!then.isEmpty()) {
        if (then == u"tool")
            QVERIFY(installProbe("updated"));
        else
            ++ipod.importRules;
        for (const auto id : refused.keys())
            read.insert(id, 1);
    }
    for (int run = 0; run < 2; ++run) {
        WorkResult next;
        QCOMPARE(connected(next), run == 0 ? read : (QMap<quint64, int>{}));
        QCOMPARE(skipped(next), expected);
        verifyImported(ipod, imported);
        if (QTest::currentTestFailed())
            return;
    }
    QVERIFY(!watch.overflowed());
}

void LogicTest::answersBelongToTheToolThatGaveThem_data() {
    QTest::addColumn<bool>("usable");
    QTest::newRow("refused") << false;
    QTest::newRow("imported") << true;
}

// ffprobe can be updated while an import runs. What the old one said is not the answer of the new.
void LogicTest::answersBelongToTheToolThatGaveThem() {
    QFETCH(bool, usable);
    const QTemporaryDir tools;
    const auto path = qgetenv("PATH");
    const auto restorePath = qScopeGuard([&] { qputenv("PATH", path); });
    const auto real =
        QStandardPaths::findExecutable(u"ffprobe"_s, QString::fromLocal8Bit(path).split(u':'));
    const auto install = [&](const QString &name, const QByteArray &first) {
        const auto tool = tools.filePath(name);
        return writeBytes(tool,
                          "#!/bin/sh\n" + first + "\nexec '" + real.toLocal8Bit() + "' \"$@\"\n") &&
               QFile::setPermissions(tool, QFile::ReadOwner | QFile::ExeOwner | QFile::WriteOwner);
    };
    const auto asked = tools.filePath(u"asked"_s);
    // The first one is replaced while it looks at the track.
    QVERIFY(install(u"next"_s, "echo x >>'" + asked.toLocal8Bit() + '\''));
    QVERIFY(install(u"ffprobe"_s, "mv '" + tools.filePath(u"next"_s).toLocal8Bit() + "' '" +
                                      tools.filePath(u"ffprobe"_s).toLocal8Bit() + '\''));
    qputenv("PATH", tools.path().toLocal8Bit() + ':' + path);

    ImportFixture ipod;
    ipod.realProbe = true;
    QVERIFY(ipod.create({QByteArray(3000, 'a')}));
    const auto suffix = usable ? u"mp3"_s : u"wav"_s;
    const auto wave = ipod.temp.filePath(u"tone."_s + suffix);
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=1"_s, wave}, error),
             error.constData());
    QVERIFY(ipod.replaceMedia(ipod.media.firstKey(), wave, suffix));
    const auto size = QFileInfo(ipod.media.first()).size();
    const std::atomic_bool cancel{false};
    if (usable) { // The import's own look at the file doesn't count for the new one.
        WorkResult out;
        QVERIFY(connectOnce(ipod, out, cancel).ok());
        QCOMPARE(out.importedCount, 1u);
        QVERIFY(QFile::exists(asked));
        return;
    }
    for (const auto read : {size, size, qint64(0)}) { // Read again once, by the new one.
        WorkResult out;
        const auto result = connectOnce(ipod, out, cancel);
        QVERIFY2(result.ok(), qPrintable(result.message));
        QCOMPARE(out.imports.skipped.size(), 1);
        QCOMPARE(out.imports.skipped.first().reasonKind, u"unsupported-container"_s);
        QCOMPARE(ipod.totalRead(), read);
    }
    QVERIFY(!QFile::exists(tools.filePath(u"next"_s)));
}

// The remembered hash still finds the user's own copy of such a track, without reading the iPod.
void LogicTest::refusedTracksMatchStagedCopies() {
    ImportFixture ipod;
    const auto bytes = "a wave" + QByteArray(3000, 'a');
    QVERIFY(ipod.create({bytes, QByteArray(4000, 'b')}));
    const auto refused =
        ipod.hashes.key(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256));
    const std::atomic_bool cancel{false};
    WorkResult out;
    QVERIFY(connectOnce(ipod, out, cancel).ok());
    QCOMPARE(out.imports.skipped.size(), 1);
    const auto recorded = [&] {
        const auto record = StagingFolder(ipod.staging.path()).readLastSync();
        return record &&
               std::ranges::any_of(*record, [&](const auto &e) { return e.dbid == refused; });
    };
    // Another file of the same size is not that track.
    const auto path = ipod.staging.filePath(u"Music/own.mp3"_s);
    QVERIFY(writeBytes(path, "a wave" + QByteArray(3000, 'x')));
    MediaWatch watch(ipod.mount.filePath(u"iPod_Control/Music"_s));
    QVERIFY(watch.valid());
    WorkResult other;
    QVERIFY(connectOnce(ipod, other, cancel).ok());
    QCOMPARE(ipod.totalRead(), 0);
    QVERIFY(watch.passes().isEmpty());
    // The check of the track list opens every file; nothing else opens this one.
    const auto opens = watch.opens();
    QCOMPARE(opens.size(), 2);
    QCOMPARE(opens.value(ipod.media.first()), opens.value(ipod.media.last()));
    QCOMPARE(other.imports.skipped.size(), 1);
    QVERIFY(!recorded());
    QVERIFY(writeBytes(path, bytes));
    WorkResult same;
    QVERIFY(connectOnce(ipod, same, cancel).ok());
    QCOMPARE(ipod.totalRead(), 0);
    QCOMPARE(same.imports.skipped.size(), 0);
    QCOMPARE(same.importedCount, 1u); // Taken over, not copied once more.
    QVERIFY(recorded());
    QCOMPARE(ipod.stagedFiles().size(), 2);
    QCOMPARE(sha256File(path), ipod.hashes.value(refused));
}

void LogicTest::onlyTheContentIsRefusedForGood_data() {
    QTest::addColumn<QString>("fault");
    QTest::newRow("ffprobe fails") << u"probe"_s;
    QTest::newRow("ffprobe is incomplete") << u"incomplete"_s;
    QTest::newRow("no duration") << u"duration"_s;
    QTest::newRow("boxes of a usable song can't be read") << u"boxes"_s;
    QTest::newRow("cannot be read") << u"read"_s;
    QTest::newRow("disk is full") << u"full"_s;
    QTest::newRow("changes") << u"change"_s;
    QTest::newRow("cancelled") << u"cancel"_s;
    QTest::newRow("written just now") << u"unsettled"_s;
}

// Everything else may be over at the next connection, so the track is read again.
void LogicTest::onlyTheContentIsRefusedForGood() {
    QFETCH(QString, fault);
    ImportFixture ipod;
    QVERIFY(ipod.create({"a wave" + QByteArray(3000, 'a')}));
    const auto id = ipod.media.firstKey();
    const auto track = ipod.media.first();
    if (fault == u"unsettled") {
        QFile file(track);
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime));
    }
    std::atomic_bool cancel{false};
    ipod.beforeCopy = [&](const QString &) -> std::optional<HashedCopy> {
        if (fault == u"read")
            return HashedCopy{CopyFailure::Read, {}};
        if (fault == u"full")
            return HashedCopy{CopyFailure::NoSpace, {}};
        if (fault == u"change")
            return HashedCopy{CopyFailure::Changed, {}};
        cancel = fault == u"cancel";
        return std::nullopt;
    };
    ProbeResult song{{}, Container::Mp4, 1, 1};
    song.streams.append(ProbeStream{.index = 0,
                                    .type = StreamType::Audio,
                                    .codec = u"aac"_s,
                                    .profile = u"LC"_s,
                                    .bitRate = 128000,
                                    .channels = 2,
                                    .sampleRate = 44100});
    song.streamsStated = true;
    if (fault == u"probe")
        ipod.probeFault = ProbeResult{};
    else if (fault == u"incomplete")
        ipod.probeFault = ProbeResult{{}, Container::Other, 1, 1};
    else if (fault == u"duration")
        ipod.probeFault = ProbeResult{{}, Container::Mp3, 1, 0, {}, song.streams, true};
    else if (fault == u"boxes")
        ipod.probeFault = song; // Nothing is known about its layout.
    WorkResult out;
    QCOMPARE(connectOnce(ipod, out, cancel).ok(), fault != u"cancel");
    QCOMPARE(out.importedCount, 0u);
    const auto known = [&] {
        const auto source = MountedFileGeneration::find(ipod.mount.path(), track);
        DatabaseTrack row;
        row.dbid = id;
        row.tags.kind = MediaKind::Music;
        return StagingFolder(ipod.staging.path(), ipod.readers())
            .knownRefusals({row}, {{id, *source}});
    };
    QCOMPARE(known().size(), 0);

    // The next connection reads it, and only then knows.
    cancel = false;
    ipod.beforeCopy = {};
    ipod.probeFault = {};
    if (fault == u"unsettled")
        return;
    WorkResult next;
    QVERIFY(connectOnce(ipod, next, cancel).ok());
    QCOMPARE(ipod.totalRead(), QFileInfo(track).size());
    QCOMPARE(next.imports.skipped.first().reasonKind, u"unsupported-container"_s);
    QCOMPARE(known().value(id).reason, u"unsupported-container"_s);
    QCOMPARE(known().value(id).fingerprint, ipod.hashes.value(id));
}

void LogicTest::importStopsWhenTheIpodIsGone() {
    ImportFixture ipod;
    QVERIFY(ipod.create({QByteArray(3000, 'a'), QByteArray(4000, 'b'), QByteArray(5000, 'c')}));
    const auto ids = ipod.media.keys();
    bool present = true;
    ipod.beforeCopy = [&](const QString &source) -> std::optional<HashedCopy> {
        if (source != ipod.media.value(ids.at(1)))
            return std::nullopt;
        present = false;
        return HashedCopy{CopyFailure::Read, {}};
    };
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto unplugged = connectOnce(ipod, out, cancel, [&] {
        return present ? Result{} : Result{u"NotConnected"_s, u"Unplugged"_s};
    });
    // The missing tracks are not problems of the tracks, and the import is not complete.
    QCOMPARE(unplugged.code, u"NotConnected"_s);
    QCOMPARE(out.imports.skipped.size(), 0);
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.load().ok());
    QVERIFY(!state.value.value(u"InitialImport"_s).toBool());

    ipod.beforeCopy = {};
    WorkResult next;
    QVERIFY(connectOnce(ipod, next, cancel).ok());
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
}

QList<QByteArray> LogicTest::manyTracks(qsizetype count, qsizetype twin) {
    QList<QByteArray> tracks;
    for (qsizetype i = 0; i < count; ++i)
        tracks.append(QByteArray(100 + (i == twin + 1 ? twin : i), char('a' + twin % 26)));
    return tracks;
}

void LogicTest::importSurvivesInterruption_data() {
    QTest::addColumn<int>("finished");
    QTest::addColumn<QString>("how");
    QTest::addColumn<bool>("later");
    for (const bool later : {false, true})
        for (const int finished : {1, 49, 50, 51})
            for (const auto &how : {u"killed"_s, u"unplugged"_s, u"cancelled"_s})
                QTest::addRow("%s import %s after %d", later ? "later" : "first", qPrintable(how),
                              finished)
                    << finished << how << later;
}

void LogicTest::importSurvivesInterruption() {
    QFETCH(int, finished);
    QFETCH(QString, how);
    QFETCH(bool, later); // The first import was complete; another program added tracks since.
    ImportFixture ipod;
    QVERIFY(ipod.create(manyTracks(55, 0)));
    // Let the interruption fall between two tracks with the same bytes: one is published, and only
    // its hash can tell that the other one is still missing.
    auto ids = ipod.media.keys();
    const auto rewrite = [&](quint64 id, const QByteArray &bytes) {
        ipod.hashes[id] = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
        return writeBytes(ipod.media.value(id), bytes);
    };
    for (qsizetype i = 0; i < ids.size(); ++i)
        QVERIFY(rewrite(ids[i], QByteArray(200 + (i == finished ? finished - 1 : i), 'm')));
    if (later)
        QVERIFY(
            Settings(ipod.paths.deviceState(ipod.guid)).save({{u"InitialImport"_s, true}}).ok());
    struct Killed {};
    int copies = 0;
    bool present = true;
    std::atomic_bool cancel{false};
    ipod.beforeCopy = [&](const QString &) -> std::optional<HashedCopy> {
        if (++copies <= finished)
            return std::nullopt;
        if (how == u"killed")
            throw Killed{}; // Nothing after this point runs, as in a killed process.
        if (how == u"cancelled") {
            cancel = true;
            return HashedCopy{CopyFailure::Cancelled, {}};
        }
        present = false;
        return HashedCopy{CopyFailure::Read, {}};
    };
    WorkResult out;
    try {
        const auto stopped = connectOnce(ipod, out, cancel, [&] {
            return present ? Result{} : Result{u"NotConnected"_s, u"Unplugged"_s};
        });
        QCOMPARE(stopped.code, how == u"cancelled" ? u"Cancelled"_s : u"NotConnected"_s);
    } catch (const Killed &) {
        QCOMPARE(how, u"killed"_s);
    }
    QCOMPARE(ipod.stagedFiles().size(), finished);
    const auto record = StagingFolder(ipod.staging.path()).readLastSync();
    QVERIFY(record);
    QCOMPARE(record->size(), how == u"killed" ? finished / 50 * 50 : finished);
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.load().ok());
    QCOMPARE(state.value.value(u"InitialImport"_s).toBool(), later);

    ipod.beforeCopy = {};
    cancel = false;
    WorkResult next;
    const auto resumed = connectOnce(ipod, next, cancel);
    QVERIFY2(resumed.ok(), qPrintable(resumed.message));
    QCOMPARE(next.imports.skipped.size(), 0);
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
    if (QTest::currentTestFailed())
        return;
    QVERIFY(state.load().ok());
    QCOMPARE(state.value.value(u"Imported"_s).toArray().size(), ids.size());

    WorkResult last;
    QVERIFY(connectOnce(ipod, last, cancel).ok());
    QCOMPARE(ipod.totalRead(), 0);
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
}

void LogicTest::importSavesRecordsInBatches() {
    ImportFixture ipod;
    constexpr int count = 1000;
    QVERIFY(ipod.create(manyTracks(count, 7)));
    // Watch the files from outside: each save replaces the state file and changes the record.
    const auto stateFile = ipod.paths.deviceState(ipod.guid);
    int stateSaves = 0;
    QSet<qsizetype> records;
    std::optional<FileGeneration> seen;
    const StagingFolder observer(ipod.staging.path());
    ipod.beforeCopy = [&](const QString &) -> std::optional<HashedCopy> {
        const auto now = FileGeneration::read(stateFile);
        stateSaves += seen && now != seen;
        seen = now;
        if (const auto record = observer.readLastSync())
            records.insert(record->size());
        return std::nullopt;
    };
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto result = connectOnce(ipod, out, cancel);
    QVERIFY2(result.ok(), qPrintable(result.message));
    QCOMPARE(out.importedCount, uint(count));
    QCOMPARE(records.size(), count / 50); // 0, 50, ... 950 before the last batch.
    QCOMPARE(stateSaves, count / 50 - 1);
    const auto ids = ipod.media.keys();
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
}

void LogicTest::importIntoAFullDisk_data() {
    QTest::addColumn<bool>("foreseen");
    QTest::newRow("does not fit") << true;
    QTest::newRow("fills up in spite of the check") << false;
}

// One track that doesn't fit must not keep the others out, and is not read for nothing.
void LogicTest::importIntoAFullDisk() {
    QFETCH(bool, foreseen);
    ImportFixture ipod;
    QVERIFY(ipod.create({QByteArray(3000, 'a'), QByteArray(90000, 'b'), QByteArray(4000, 'c'),
                         QByteArray(80000, 'd'), QByteArray(5000, 'e')}));
    const auto large = [&](const QString &path) { return QFileInfo(path).size() > 50000; };
    if (foreseen)
        ipod.available = [] { return stagingReserveBytes + 50000; };
    else
        ipod.beforeCopy = [&](const QString &path) {
            return large(path) ? std::optional(HashedCopy{CopyFailure::NoSpace, {}}) : std::nullopt;
        };
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto result = connectOnce(ipod, out, cancel);
    QVERIFY2(result.ok(), qPrintable(result.message));
    QCOMPARE(out.importedCount, 3u);
    QCOMPARE(out.imports.skipped.size(), 2);
    QSet<quint64> small;
    for (auto track = ipod.media.cbegin(); track != ipod.media.cend(); ++track) {
        if (!large(track.value()))
            small.insert(track.key());
        QCOMPARE(ipod.bytesRead.value(track.value()),
                 large(track.value()) ? 0 : QFileInfo(track.value()).size());
    }
    verifyImported(ipod, small);
    if (QTest::currentTestFailed())
        return;
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.load().ok());
    QVERIFY(state.value.value(u"InitialImport"_s).toBool()); // Sync and backup are not blocked.
    const auto saved = loadImportSkips(state.value);
    QCOMPARE(saved.size(), 2);
    for (const auto &skip : std::as_const(out.imports.skipped)) {
        QCOMPARE(skip.reasonKind, stagingFullKey());
        QVERIFY2(skip.reason.contains(ipod.staging.path()) && skip.reason.contains(u"disk is full"),
                 qPrintable(skip.reason));
        QCOMPARE(saved.value(skip.id.toULongLong()).reason, skip.reason);
    }

    ipod.available = {};
    ipod.beforeCopy = {};
    WorkResult next;
    QVERIFY(connectOnce(ipod, next, cancel).ok());
    QCOMPARE(next.importedCount, 2u);
    const auto ids = ipod.media.keys();
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
    QVERIFY(state.load().ok());
    QVERIFY(loadImportSkips(state.value).isEmpty());
}

void LogicTest::importStopsWhenStagingFails_data() {
    QTest::addColumn<bool>("syncing");
    QTest::newRow("connection") << false;
    QTest::newRow("sync") << true;
}

void LogicTest::importStopsWhenStagingFails() {
    QFETCH(bool, syncing);
    ImportFixture ipod;
    QVERIFY(ipod.create(manyTracks(10, 0)));
    int copies = 0;
    ipod.beforeCopy = [&](const QString &) -> std::optional<HashedCopy> {
        if (++copies <= 3)
            return std::nullopt;
        return HashedCopy{CopyFailure::Write, {}};
    };
    if (syncing)
        ipod.operation = Operation::Sync;
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto result = connectOnce(ipod, out, cancel);
    QCOMPARE(copies, 4); // The other tracks were not read in vain.
    QCOMPARE(StagingFolder(ipod.staging.path()).readLastSync()->size(), 3);
    if (syncing) {
        QVERIFY2(result.ok(), qPrintable(result.message));
        QCOMPARE(out.imports.skipped.size(), 7); // The sync goes on, and names what it left out.
    } else {
        QCOMPARE(result.code, u"Failed"_s);
        QVERIFY2(result.message.contains(ipod.staging.path()), qPrintable(result.message));
        QCOMPARE(out.imports.skipped.size(), 0);
        Settings state(ipod.paths.deviceState(ipod.guid));
        QVERIFY(state.load().ok());
        QVERIFY(!state.value.value(u"InitialImport"_s).toBool());
    }
    ipod.beforeCopy = {};
    ipod.operation = Operation::Prepare;
    WorkResult next;
    QVERIFY(connectOnce(ipod, next, cancel).ok());
    QCOMPARE(next.importedCount, 7u);
    const auto ids = ipod.media.keys();
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
}

// After a power loss a record without its file would look like a removal by the user, and the next
// sync would delete the track on the iPod.
void LogicTest::recordsFollowTheFilesToTheDisk() {
    ImportFixture ipod;
    constexpr int count = 60;
    QVERIFY(ipod.create(manyTracks(count, 7)));
    const StagingFolder observer(ipod.staging.path());
    const auto known = [&] {
        // A cached hash is found without reading.
        auto media = ipod.readers();
        int hashed = 0;
        media.fingerprint = [&](int, qint64, const FingerprintProgress &) {
            ++hashed;
            return QByteArray{};
        };
        const auto paths = ipod.media.values();
        const auto cached = StagingFolder(ipod.staging.path(), media)
                                .scanDeviceFingerprints(ipod.mount.path(), paths, {}, {});
        return cached ? int(cached->size()) : -1;
    };
    const auto annotated = [&] {
        Settings state(ipod.paths.deviceState(ipod.guid));
        return state.load().ok() ? int(state.value.value(u"Imported"_s).toArray().size()) : -1;
    };
    QList<QList<int>> atFlush; // Published, cached, annotated and recorded tracks.
    int failAt = 2;
    ipod.flush = [&](const QString &directory) {
        atFlush.append({int(ipod.stagedFiles().size()), known(), annotated(),
                        int(observer.readLastSync()->size())});
        return atFlush.size() != failAt && flushFilesystem(directory);
    };
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto failed = connectOnce(ipod, out, cancel);
    QCOMPARE(atFlush, (QList<QList<int>>{{50, 0, 0, 0}, {60, 50, 50, 50}}));
    // The second batch never reached the disk for certain: nothing may say that it did.
    QCOMPARE(failed.code, u"Failed"_s);
    QVERIFY2(failed.message.contains(ipod.staging.path()), qPrintable(failed.message));
    QCOMPARE(known(), 50);
    QCOMPARE(annotated(), 50);
    QCOMPARE(observer.readLastSync()->size(), 50);
    Settings state(ipod.paths.deviceState(ipod.guid));
    QVERIFY(state.load().ok());
    QVERIFY(!state.value.value(u"InitialImport"_s).toBool());

    // What was found again is flushed before it is recorded, too.
    failAt = 0;
    atFlush.clear();
    WorkResult next;
    QVERIFY(connectOnce(ipod, next, cancel).ok());
    QCOMPARE(atFlush.size(), 1);
    QCOMPARE(atFlush.first().first(), count);
    QCOMPARE(atFlush.first().last(), 50);
    const auto ids = ipod.media.keys();
    verifyImported(ipod, QSet<quint64>(ids.cbegin(), ids.cend()));
}

// Another program can change a track without changing its size and time. Only a track that iPut
// read since this iPod was connected and mounted may come from its staged copy.
void LogicTest::backupTrustsOnlyReadsOfThisConnection() {
    ImportFixture ipod;
    QVERIFY(ipod.create(manyTracks(3, 0)));
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto found = [&](DeviceWork &work, const DeviceRequest &request) {
        const auto stored = work.storedDeviceCopies(request);
        int count = 0;
        for (const auto &path : std::as_const(ipod.media)) {
            const auto file = MountedFileGeneration::find(ipod.mount.path(), path);
            count += stored && file && stored(*file) ? 1 : 0;
        }
        return count;
    };
    const auto connected = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        DeviceRequest request{Operation::Backup};
        if (found(work, request) != 3)
            return Result{u"Failed"_s, u"The import's own reads are not used"_s};
        request.live = std::make_shared<std::atomic_bool>(true);
        if (found(work, request) != 0)
            return Result{u"Failed"_s, u"Trusted after a reconnect"_s};
        work.m_mountId = 7;
        if (found(work, {Operation::Backup}) != 0)
            return Result{u"Failed"_s, u"Trusted after another mount"_s};
        return Result{};
    });
    QVERIFY2(connected.ok(), qPrintable(connected.message));
    // A later connection reads the iPod, although its hashes are still cached.
    WorkResult next;
    QString destination;
    const auto changed = ipod.media.first();
    const auto later = connectOnce(ipod, next, cancel, {}, {}, [&](DeviceWork &work) {
        const auto time = QFileInfo(changed).lastModified();
        QFile file(changed);
        if (found(work, {Operation::Backup}) != 0 || !file.open(QIODevice::ReadWrite) ||
            file.write("NEW") != 3 || !file.flush() ||
            !file.setFileTime(time, QFileDevice::FileModificationTime))
            return Result{u"Failed"_s, u"Cannot prepare the changed track"_s};
        file.close();
        return work.backupMount(ipod.mount.path(), {Operation::Backup}, cancel, true, &destination,
                                {}, work.storedDeviceCopies({Operation::Backup}));
    });
    QVERIFY2(later.ok(), qPrintable(later.message));
    QCOMPARE(sha256File(QDir(destination).filePath(ipod.mount.relativeFilePath(changed))),
             sha256File(changed));
}

void LogicTest::estimateCountsOnlyIntactCopies_data() {
    QTest::addColumn<QString>("staged");
    QTest::newRow("untouched") << QString{};
    QTest::newRow("edited") << u"edited"_s;
    QTest::newRow("deleted") << u"deleted"_s;
    QTest::newRow("replaced, same size") << u"replaced"_s;
}

// The time for a backup is shorter only by the copies that it can still use.
void LogicTest::estimateCountsOnlyIntactCopies() {
    QFETCH(QString, staged);
    ImportFixture ipod;
    QVERIFY(ipod.create(
        {QByteArray(3000, 'a'), QByteArray(4000, 'b'), "broken" + QByteArray(5000, 'c')}));
    const std::atomic_bool cancel{false};
    WorkResult out;
    quint64 before = 0, after = 0;
    const auto result = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        before = work.storedCopyBytes({Operation::Prepare});
        for (const auto &relative : ipod.stagedFiles()) {
            const auto path = ipod.staging.filePath(relative);
            if (staged.isEmpty() || QFileInfo(path).size() != 3000)
                continue;
            if (staged == u"deleted" ? !QFile::remove(path)
                : staged == u"edited"
                    ? !writeBytes(path, "edited")
                    : !(QFile::remove(path) && writeBytes(path, QByteArray(3000, 'n'))))
                return Result{u"Failed"_s, u"Cannot change the staged file"_s};
        }
        after = work.storedCopyBytes({Operation::Prepare});
        return Result{};
    });
    QVERIFY2(result.ok(), qPrintable(result.message));
    QCOMPARE(before, 7000ULL); // The refused track has no copy.
    QCOMPARE(after, staged.isEmpty() ? 7000ULL : 4000ULL);
}

void LogicTest::importedTracksAreInspectedOnce() {
    ImportFixture ipod;
    QVERIFY(ipod.create(manyTracks(6, 1)));
    // The album folder already exists, so the staging watcher reports each new file by name.
    const auto album = QFileInfo(stagingPathFor({.title = u"Track 0"_s}, MediaKind::Music)).path();
    QVERIFY(ipod.staging.mkpath(album));
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto result = connectOnce(ipod, out, cancel);
    QVERIFY2(result.ok(), qPrintable(result.message));
    QCOMPARE(out.importedCount, 6u);
    QCOMPARE(QFileInfo(ipod.stagedFiles().first()).path(), album);
    QCOMPARE(ipod.probes, 6);
    QCOMPARE(ipod.localHashes, 0);
}

void LogicTest::stagingRowsCarryPlayIdentity() {
    ImportFixture ipod;
    QVERIFY(ipod.create(manyTracks(2, 1)));
    const std::atomic_bool cancel{false};
    WorkResult out;
    const auto result = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        for (const auto &row : out.tracks) {
            const auto id = row.value(u"id"_s).toString();
            if (row.value(u"dbid"_s).toULongLong() != work.m_previous.value(id).dbid)
                return Result{u"Failed"_s, u"Connected row lost dbid"_s};
        }
        const auto path = work.m_previous.firstKey();
        const auto dbid = work.m_previous.value(path).dbid;
        work.m_snapshot.remove(path);
        work.m_plan.removes = {dbid};
        DeviceWork::StagingScan scan;
        scan.playlists.emplace();
        WorkResult removed;
        removed.problems.plan.emplace();
        const auto read = work.readStaging(removed, scan);
        if (!read.ok())
            return read;
        const auto hasIdentity = [&](const Rows &rows) {
            return std::any_of(rows.cbegin(), rows.cend(), [&](const auto &row) {
                return row.value(u"id"_s) == path && row.value(u"dbid"_s).toULongLong() == dbid &&
                       row.value(u"state"_s) == u"will-be-removed"_s;
            });
        };
        if (!hasIdentity(removed.tracks) || !removed.offlineStaging ||
            !hasIdentity(removed.offlineStaging->tracks))
            return Result{u"Failed"_s, u"Removal/offline row lost dbid"_s};
        return Result{};
    });
    QVERIFY2(result.ok(), qPrintable(result.message));
    QVERIFY(!out.tracks.isEmpty());
}

void LogicTest::firstConnectionReadsEachTrackOnce_data() {
    QTest::addColumn<QString>("staged"); // What happens to one staged file before the backup.
    QTest::addColumn<int>("twin"); // Whose: a track of its own, or one of two with the same bytes.
    QTest::newRow("untouched") << QString{} << 0;
    QTest::newRow("iPod file rewritten while it was read") << u"unsettled"_s << 0;
    // Losing the staged copy of one twin must not cost a second read of the other one.
    for (const auto &staged : {u"edited"_s, u"deleted"_s}) {
        QTest::addRow("%s", qPrintable(staged)) << staged << 0;
        QTest::addRow("%s, first twin", qPrintable(staged)) << staged << 1;
        QTest::addRow("%s, second twin", qPrintable(staged)) << staged << 2;
    }
}

void LogicTest::firstConnectionReadsEachTrackOnce() {
    QFETCH(QString, staged);
    ImportFixture ipod;
    QFETCH(int, twin);
    QVERIFY(ipod.create(manyTracks(12, 4)));
    QList<quint64> alone, twins;
    for (auto hash = ipod.hashes.cbegin(); hash != ipod.hashes.cend(); ++hash)
        (ipod.hashes.keys(hash.value()).size() == 1 ? alone : twins).append(hash.key());
    QCOMPARE(twins.size(), 2);
    const auto victim = twin ? twins.at(twin - 1) : alone.first();
    if (staged == u"unsettled") {
        QFile file(ipod.media.value(victim));
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime));
    }
    qint64 controlBytes = 0;
    QDirIterator it(ipod.mount.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext())
        controlBytes += QFileInfo(it.next()).size();
    for (const auto &path : std::as_const(ipod.media))
        controlBytes -= QFileInfo(path).size();

    MediaWatch watch(ipod.mount.filePath(u"iPod_Control/Music"_s));
    QVERIFY(watch.valid());
    const std::atomic_bool cancel{false};
    WorkResult out;
    QString destination;
    quint64 backupRead = 0;
    uint estimated = 0;
    const auto result = connectOnce(ipod, out, cancel, {}, {}, [&](DeviceWork &work) {
        estimated = out.firstSyncEstimate ? out.firstSyncEstimate->backupSeconds : 0;
        if (!staged.isEmpty() && staged != u"unsettled") {
            for (auto entry = work.m_previous.cbegin(); entry != work.m_previous.cend(); ++entry) {
                const auto path = ipod.staging.filePath(entry.key());
                if (entry->dbid == victim &&
                    !(staged == u"deleted" ? QFile::remove(path) : writeBytes(path, "edited")))
                    return Result{u"Failed"_s, u"Cannot change the staged file"_s};
            }
        }
        return work.backupMount(
            ipod.mount.path(), {Operation::Backup}, cancel, true, &destination,
            [&](const BackupProgress &p) {
                if (p.phase == u"copy")
                    backupRead = p.bytesRead;
            },
            work.storedDeviceCopies({Operation::Backup}));
    });
    QVERIFY2(result.ok(), qPrintable(result.message));
    // Not what the code reports, but what really reached the files.
    const auto passes = watch.passes();
    QVERIFY(!watch.overflowed());
    for (auto track = ipod.media.cbegin(); track != ipod.media.cend(); ++track)
        QCOMPARE(passes.value(track.value()), track.key() == victim && !staged.isEmpty() ? 2 : 1);
    qint64 mediaBytes = 0;
    for (const auto &path : std::as_const(ipod.media))
        mediaBytes += QFileInfo(path).size();
    QCOMPARE(ipod.totalRead(), mediaBytes); // The import: every track once.
    const auto again = staged.isEmpty() ? 0 : QFileInfo(ipod.media.value(victim)).size();
    QCOMPARE(backupRead, quint64(controlBytes + again)); // The backup: no other track.
    QVERIFY(estimated > 0);
    QCOMPARE(verifyBackup(destination), QString{});
    for (auto track = ipod.media.cbegin(); track != ipod.media.cend(); ++track) {
        const auto relative = ipod.mount.relativeFilePath(track.value());
        QCOMPARE(sha256File(QDir(destination).filePath(relative)), ipod.hashes.value(track.key()));
        QVERIFY(QFile::remove(track.value()));
    }
    QCOMPARE(restoreBackup(destination, ipod.mount.path()), QString{});
    for (auto track = ipod.media.cbegin(); track != ipod.media.cend(); ++track)
        QCOMPARE(sha256File(track.value()), ipod.hashes.value(track.key()));
}

void LogicTest::offlineRemovalSummary() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"staging"_s)};
    const QDir root(dir.filePath(u"root"_s));
    StagingFolder staging(root.path());
    QVERIFY(staging.initialize({guid, {}, {}}));
    const auto removedList = u"Playlists/Removed.m3u8"_s;
    const auto keptList = u"Playlists/Kept.m3u8"_s;
    QVERIFY(root.mkpath(u"Playlists"_s));
    QFile list(root.filePath(keptList));
    QVERIFY(list.open(QIODevice::WriteOnly));
    QCOMPARE(list.write("#EXTM3U\n"), 8);
    list.close();
    Settings state(paths.deviceState(guid));
    QVERIFY(
        state
            .save({{u"StagingPath"_s, root.path()},
                   {u"PlaylistIds"_s, QJsonObject{{removedList, u"10"_s}, {keptList, u"11"_s}}}})
            .ok());
    QVERIFY(staging.writeLastSync({{u"Music/missing.mp3"_s, {7, "previous-fingerprint"}}}));
    DeviceWork worker(paths, guid);
    const DeviceRequest request{Operation::Refresh};
    const auto result = worker.run(request, std::atomic_bool{false}, [](const Progress &) {});
    QVERIFY2(result.result.ok(), qPrintable(result.result.message));
    QCOMPARE(result.summaryRemovals, 1u); // The deleted playlist is still counted.
    QCOMPARE(result.properties.value(u"PendingRemoves"_s).toUInt(), 0u);
    QCOMPARE(result.tracks.size(), 1);
    QCOMPARE(result.tracks.first().value(u"state"_s), u"added"_s);
    QCOMPARE(result.tracks.first().value(u"title"_s), u"missing"_s);
    QVERIFY(!presentRow(result.tracks.first()).value(u"canUndo"_s).toBool());
    QVERIFY(result.problems.staging);
    QCOMPARE(result.problems.staging->size(), 1);
    const auto &problem = result.problems.staging->first();
    QCOMPARE(problem.value(u"code"_s), u"UncertainStagingPath"_s);
    QCOMPARE(problem.value(u"path"_s), u"Music"_s);
    QCOMPARE(problem.value(u"reason"_s), u"The Music folder is missing"_s);
    QCOMPARE(problem.value(u"count"_s).toUInt(), 1u);
    const auto listings = presentStagingRows(result.playlists, u"playlists"_s);
    QVERIFY(std::any_of(listings.cbegin(), listings.cend(), [&](const auto &row) {
        return row.value(u"id"_s) == removedList && row.value(u"state"_s) == u"will-be-removed"_s &&
               !row.value(u"canUndo"_s).toBool();
    }));
}

void LogicTest::albumGroupArtwork() {
    TrackTags tags;
    tags.artists = tags.albumArtists = {u"Artist"_s};
    tags.album = u"Album"_s;
    const auto first = trackRow(u"one"_s, tags, 1, 1);
    const auto second = trackRow(u"two"_s, tags, 1, 1, u"/covers/front.jpg"_s);
    const auto third = trackRow(u"three"_s, tags, 1, 1, u"/covers/alternate.jpg"_s);
    for (bool library : {true, false}) {
        const auto cover = [&](const Rows &tracks) {
            return itemView(tracks, {}, {}, u"albums"_s, {}, library)
                .value(0)
                .value(u"artwork"_s)
                .toString();
        };
        QCOMPARE(cover({first, second, third}), u"/covers/front.jpg"_s);
        QVERIFY(cover({first}).isEmpty());
    }
}

void LogicTest::cleanupRequestsAndGroups() {
    QVERIFY(validCleanupRequest(u"all"_s, {}));
    QVERIFY(!validCleanupRequest(u"all"_s, {u"anything"_s}));
    QVERIFY(!validCleanupRequest(u"category"_s, {u"playlists"_s}));
    QVERIFY(!validCleanupRequest(u"items"_s, {}));
    QVERIFY(queuesBehindSync(Operation::CleanUp));
    QVERIFY(queuesBehindSync(Operation::Edit));
    const auto a = u"Music/a.mp3"_s, b = u"Music Videos/b.m4v"_s, c = u"Music/c.mp3"_s;
    const auto playlist = u"Playlists/Example.m3u8"_s;
    TrackTags tags;
    tags.artists = {u"Artist"_s};
    tags.album = u"Album"_s;
    tags.albumArtists = tags.artists;
    auto song = trackRow(a, tags, 123, 5);
    song.insert(u"canCleanUp"_s, true);
    tags.kind = MediaKind::MusicVideo;
    tags.album.clear();
    auto removed = trackRow(c, tags, 123, 5);
    removed.insert(u"state"_s, u"will-be-removed"_s);
    const Rows tracks{song, trackRow(b, tags, 123, 5), removed};
    const Rows lists{{{u"id"_s, playlist}, {u"itemIds"_s, QStringList{a, c, a}}}};
    QCOMPARE(cleanupSelection(tracks, lists, u"all"_s, {}).value(), (QStringList{b, a}));
    QCOMPARE(cleanupSelection(tracks, lists, u"category"_s, {u"albums"_s}).value(), QStringList{a});
    QCOMPARE(cleanupSelection(tracks, lists, u"items"_s, {u"Artist"_s, a, playlist}).value(),
             (QStringList{b, a}));
    QVERIFY(!cleanupSelection(tracks, lists, u"items"_s, {c}));
    QCOMPARE(cleanupSelection(tracks, lists, u"items"_s, {c, b}).value(), QStringList{b});
    StagingMoves moves;
    recordMove(moves, a, a);
    QVERIFY(moves.isEmpty());
    recordMove(moves, a, u"a2"_s); // a is renamed twice,
    recordMove(moves, u"a2"_s, u"a3"_s);
    recordMove(moves, b, {}); // b leaves,
    recordMove(moves, c, b);  // c takes its name,
    recordMove(moves, b, u"c2"_s);
    recordMove(moves, a, u"new"_s); // and a new file came and went under a freed name.
    QCOMPARE(followMoves({a, playlist, b, c}, moves), (QStringList{u"a3"_s, playlist, u"c2"_s}));
    // An undo that brought back one of two files: only the other one is still gone.
    StagingMoves partly{{a, {}}, {b, {}}, {c, u"c2"_s}};
    forgetRestored(partly, {a, c});
    QCOMPARE(partly, (StagingMoves{{b, {}}, {c, u"c2"_s}}));
    const auto albums = itemView(tracks, {}, {}, u"albums"_s, {});
    QCOMPARE(albums.size(), 1);
    QVERIFY(albums.first().value(u"canCleanUp"_s).toBool());
    QVERIFY(!albums.first().value(u"needsFix"_s).toBool());
    song.insert(u"needsFix"_s, true);
    song.insert(u"canFix"_s, true);
    for (const bool library : {false, true}) {
        const auto dirty = itemView({song}, lists, {}, u"albums"_s, {}, library).first();
        QVERIFY(dirty.value(u"needsFix"_s).toBool());
        QVERIFY(dirty.value(library ? u"canFix"_s : u"canCleanUp"_s).toBool());
        const auto dirtyList = itemView({song}, lists, {}, u"playlists"_s, {}, library).first();
        QVERIFY(dirtyList.value(u"needsFix"_s).toBool());
        song.insert(u"needsFix"_s, false);
        const auto clean = itemView({song}, lists, {}, u"albums"_s, {}, library).first();
        QVERIFY(!clean.value(u"needsFix"_s).toBool());
        QVERIFY(clean.value(library ? u"canFix"_s : u"canCleanUp"_s).toBool());
        const auto cleanList = itemView({song}, lists, {}, u"playlists"_s, {}, library).first();
        QVERIFY(!cleanList.value(u"needsFix"_s).toBool());
        QVERIFY(cleanList.value(library ? u"canFix"_s : u"canCleanUp"_s).toBool());
        song.insert(u"needsFix"_s, true);
    }
    QVERIFY(!albums.first().value(u"canEdit"_s).toBool());

    QVERIFY(!parseEditFields({{u"trackNumber"_s, 1}}));
    QVERIFY(!parseEditFields({{u"coverPath"_s, u"relative.jpg"_s}}));
    QVERIFY(!parseEditFields({{u"rememberArtistAlias"_s, true}}));
    const auto edit = parseEditFields(
        {{u"artist"_s, u"Canonical"_s}, {u"rememberArtistAlias"_s, true}, {u"discNumber"_s, 2u}});
    QVERIFY(edit && edit->rememberArtistAlias);
    QCOMPARE(edit->edits.discNumber.value(), 2);
}

void LogicTest::stagingCleanupAndEditJobs() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto guid = u"000A27000000F00D"_s;
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"staging"_s)};
    const QDir root(dir.filePath(u"root"_s));
    StagingFolder staging(root.path());
    QVERIFY(staging.initialize({guid, {}, {}}));
    QVERIFY(root.mkpath(u"Music"_s));
    const auto old = u"Music/loose.mp3"_s;
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s,
                                 u"sine=sample_rate=44100:duration=0.3"_s, root.filePath(old)},
                                error),
             error.constData());
    TrackTags tags;
    tags.artists = {u"@Uploader"_s};
    tags.title = u"TITLE GOES HERE!!!"_s;
    QVERIFY(writeTags(root.filePath(old), tags));
    Settings state(paths.deviceState(guid));
    QVERIFY(state.save({{u"StagingPath"_s, root.path()}, {u"Imported"_s, QJsonArray{old}}}).ok());
    QVERIFY(staging.writeLastSync({{old, {7, "previous-fingerprint"}}}));
    DeviceWork worker(paths, guid);
    const std::atomic_bool cancel{false};
    const auto ignore = [](const Progress &) {};
    DeviceRequest request{Operation::Refresh};
    auto result = worker.run(request, cancel, ignore);
    QVERIFY2(result.result.ok(), qPrintable(result.result.message));
    QCOMPARE(result.properties.value(u"NeedsInfoCount"_s).toUInt(), 1u);
    QVERIFY(result.properties.value(u"CanCleanUp"_s).toBool());
    QVERIFY(result.tracks.first().value(u"needsInfoReason"_s).toString().contains(u"channel"));
    QVERIFY(result.tracks.first().value(u"needsFix"_s).toBool());

    request.operation = Operation::CleanUp;
    request.argument = u"category"_s;
    request.ids = {u"songs"_s};
    request.appSettings = {{u"artistAliases"_s, QJsonObject{{u"@uploader"_s, u"Known Artist"_s}}}};
    QStringList shown;
    const auto show = [&shown](const Progress &p) { shown.append(formatBackgroundProgress(p)); };
    result = worker.run(request, cancel, show);
    QVERIFY2(result.result.ok(), qPrintable(result.result.message));
    const auto name = QFileInfo(old).fileName();
    QVERIFY2(shown.contains(u"Fixing metadata (0 of 1): "_s + name), qPrintable(shown.join(u'\n')));
    QVERIFY2(shown.contains(u"Fixing metadata (1 of 1): "_s + name), qPrintable(shown.join(u'\n')));
    QCOMPARE(result.tracks.size(), 1);
    const auto row = result.tracks.first();
    QCOMPARE(row.value(u"title"_s).toString(), u"Title goes here"_s);
    QCOMPARE(row.value(u"needsInfoReason"_s).toString(), u"Missing cover art"_s);
    QCOMPARE(row.value(u"state"_s).toString(), u"will-be-updated"_s);
    QVERIFY(row.value(u"canEdit"_s).toBool());
    QVERIFY(row.value(u"canCleanUp"_s).toBool());
    QVERIFY(!row.value(u"needsFix"_s).toBool());
    QVERIFY(!staging.containsItem(old));
    QCOMPARE(result.stagingMoves, (StagingMoves{{old, row.value(u"id"_s).toString()}}));

    request.operation = Operation::Edit;
    request.ids = {row.value(u"id"_s).toString()};
    request.edit =
        parseEditFields({{u"artist"_s, u"Better Artist"_s}, {u"rememberArtistAlias"_s, true}});
    result = worker.run(request, cancel, ignore);
    QVERIFY2(result.result.ok(), qPrintable(result.result.message));
    QVERIFY(result.rememberedAlias);
    QCOMPARE(result.rememberedAlias->first, u"Known Artist"_s);
    QCOMPARE(result.rememberedAlias->second, u"Better Artist"_s);
    const auto last = staging.readLastSync();
    QVERIFY(last && last->size() == 1);
    QCOMPARE(last->first().dbid, 7);
    QCOMPARE(last->first().fingerprint, "previous-fingerprint");

    Settings app(dir.filePath(u"settings.json"_s));
    QVERIFY(app.save(request.appSettings).ok());
    QVERIFY(rememberArtistAlias(app, result.rememberedAlias->first, result.rememberedAlias->second)
                .ok());
    QVERIFY(app.load().ok());
    QCOMPARE(artistAliases(app.value).value(u"known artist"_s), u"Better Artist"_s);
    QCOMPARE(artistAliases(app.value).value(u"@uploader"_s), u"Known Artist"_s);
    QVERIFY(!validAppSettings({{u"artistAliases"_s, QJsonObject{{u"Artist"_s, 1}}}}));
    QVERIFY(!validAppSettings(
        {{u"artistAliases"_s, QJsonObject{{u"Artist"_s, u"A"_s}, {u"artist"_s, u"B"_s}}}}));
}

void LogicTest::playlistSelectionAndRows() {
    LibrarySnapshot snapshot;
    LibraryItem a, b;
    a.id = u"a"_s;
    a.path = u"/library/a.mp3"_s;
    a.available = true;
    b.id = u"b"_s;
    b.path = u"/library/b.mp3"_s;
    snapshot.items = {a, b};
    const auto id = u"/library/Favorites.m3u8"_s;
    const auto content = parseM3u8("a.mp3\nb.mp3\nmissing.mp3\na.mp3\n", u"/library"_s);
    snapshot.playlists = {{id, content, true}};
    const auto selection = resolveStageSelection(snapshot, {id, a.id}, false);
    QVERIFY(selection);
    QCOMPARE(selection->items.size(), 1);
    QCOMPARE(selection->items.first().id, a.id);
    QCOMPARE(selection->playlists.value(id).name, u"Favorites"_s);
    QCOMPARE(selection->playlists.value(id).members, (QStringList{a.id, a.id}));
    QVERIFY(!resolveStageSelection(snapshot, {id}, true));
    QVERIFY(!resolveStageSelection(snapshot, {b.id}, false));
    const QMap<QString, QVariantMap> tracks{{a.path,
                                             {{u"id"_s, a.id},
                                              {u"available"_s, true},
                                              {u"sizeBytes"_s, 1000ULL},
                                              {u"durationMs"_s, 9000ULL}}},
                                            {b.path,
                                             {{u"id"_s, b.id},
                                              {u"available"_s, false},
                                              {u"sizeBytes"_s, 2000ULL},
                                              {u"durationMs"_s, 3000ULL}}}};
    const auto lists = playlistRows(snapshot.playlists, tracks, QDir(), true);
    QCOMPARE(lists.first().value(u"itemIds"_s).toStringList(), (QStringList{a.id, b.id, a.id}));
    QCOMPARE(lists.first().value(u"stageMembers"_s).toStringList(), (QStringList{a.id, a.id}));
    QCOMPARE(lists.first().value(u"durationMs"_s).toULongLong(), 21000ULL);
    QCOMPARE(lists.first().value(u"sizeBytes"_s).toULongLong(), 4000ULL);
    QCOMPARE(lists.first().value(u"count"_s).toUInt(), 3u);
    const QJsonObject link{{u"path"_s, u"Music/a.mp3"_s}, {u"fingerprint"_s, u"3031"_s}};
    QCOMPARE(linkedStagingPath(link, "01"), u"Music/a.mp3"_s);
    QVERIFY(linkedStagingPath(link, "02").isEmpty());
}

void LogicTest::emptyStagedPlaylists() {
    const Rows playlists{{{u"id"_s, u"Playlists/Empty.m3u8"_s},
                          {u"kind"_s, u"playlist"_s},
                          {u"title"_s, u"Empty"_s},
                          {u"itemIds"_s, QStringList{}},
                          {u"count"_s, 0u},
                          {u"state"_s, u"will-be-added"_s}}};
    for (const auto &type : {u"music"_s, u"music-videos"_s}) {
        const auto rows = itemView({}, playlists, {}, u"playlists"_s, {{u"contentType"_s, type}});
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().value(u"id"_s).toString(), u"Playlists/Empty.m3u8"_s);
        QCOMPARE(rows.first().value(u"count"_s).toUInt(), 0u);
    }
}

void LogicTest::targetStates() {
    const auto guid = u"000A27000000F00D"_s;
    const QDBusObjectPath path(QString::fromLatin1(iput::dbus::Devices) + guid);
    QCOMPARE(queryDeviceGuid(QVariant::fromValue(path)), guid);
    QCOMPARE(queryDeviceGuid(guid.toLower()), guid);
    QVERIFY(validQuery({{u"device"_s, guid}}, true));
    QVERIFY(!validQuery({{u"device"_s, guid}}));
    QVERIFY(
        !validQuery({{u"device"_s, QVariant::fromValue(QDBusObjectPath(u"/invalid"_s))}}, true));
    const auto state = u"state"_s;
    const Rows library{{{u"id"_s, u"a"_s}, {state, u"none"_s}, {u"album"_s, u"Hits"_s}},
                       {{u"id"_s, u"b"_s}, {state, u"none"_s}, {u"album"_s, u"Hits"_s}},
                       {{u"id"_s, u"c"_s}, {state, u"offline"_s}, {u"available"_s, false}},
                       {{u"id"_s, u"list"_s},
                        {state, u"none"_s},
                        {u"kind"_s, u"playlist"_s},
                        {u"stageMembers"_s, QStringList{u"b"_s, u"a"_s}}}};
    Rows staged{{{u"id"_s, u"1"_s},
                 {u"libraryIds"_s, QStringList{u"a"_s, u"alternate"_s}},
                 {u"synced"_s, true}},
                {{u"id"_s, u"2"_s}, {u"libraryId"_s, u"b"_s}, {u"synced"_s, false}},
                {{u"id"_s, u"3"_s},
                 {u"libraryId"_s, u"list"_s},
                 {u"synced"_s, false},
                 {u"itemIds"_s, QStringList{u"2"_s, u"1"_s}}}};
    const auto device = u"Blue iPod"_s;
    const auto states = withLibraryTarget(library, staged, device);
    QCOMPARE(states.at(0).value(state).toString(), u"on-device"_s);
    QCOMPARE(states.at(0).value(u"deviceName"_s).toString(), device);
    QCOMPARE(states.at(1).value(state).toString(), u"will-be-added"_s);
    QCOMPARE(states.at(2).value(state).toString(), u"offline"_s);
    QCOMPARE(states.at(3).value(state).toString(), u"will-be-added"_s);
    auto alternate = library;
    alternate[0].insert(u"id"_s, u"alternate"_s);
    alternate[3].insert(u"stageMembers"_s, QStringList{u"b"_s, u"alternate"_s});
    QCOMPARE(withLibraryTarget(alternate, staged, device).first().value(state).toString(),
             u"on-device"_s);
    QCOMPARE(withLibraryTarget(alternate, staged, device).last().value(state).toString(),
             u"will-be-added"_s);
    staged[1].insert(state, u"needs-conversion"_s);
    const auto ineligible = withLibraryTarget(library, staged, device);
    QCOMPARE(ineligible.at(1).value(state).toString(), u"none"_s);
    QCOMPARE(ineligible.at(3).value(state).toString(), u"none"_s);
    QCOMPARE(withLibraryTarget(library, {}, u"Other iPod"_s), library);
    QCOMPARE(itemView(states, {}, {}, u"albums"_s, {}, true).first().value(state).toString(),
             u"will-be-added"_s);
    staged[2].insert(u"itemIds"_s, QStringList{u"1"_s, u"2"_s});
    QCOMPARE(withLibraryTarget(library, staged, device).at(3).value(state).toString(), u"none"_s);
    staged[1].insert(state, u"converting"_s);
    staged[1].insert(u"progress"_s, 0.5);
    QCOMPARE(withLibraryTarget(library, staged, device).at(1).value(state).toString(),
             u"converting"_s);
    const auto live = withSyncRows(library, u"a"_s, {u"b"_s});
    QCOMPARE(live.first().value(state).toString(), u"copying"_s);
    QCOMPARE(live.at(1).value(state).toString(), u"added"_s);
    QCOMPARE(live.at(2).value(state).toString(), u"offline"_s);
}

void LogicTest::syncMutationAdmission() {
    using enum Operation;
    for (const auto operation : {Stage, StagePaths, Unstage, Save})
        QVERIFY(queuesBehindSync(operation));
    for (const auto operation :
         {Prepare, Refresh, Undo, Sync, Eject, Backup, Restore, Backups, CheckSession})
        QVERIFY(!queuesBehindSync(operation));
}

void LogicTest::configuredRecognition() {
    const auto contents = u"# USB identity\nvendor=FEED\nproduct=5678\nserial=Case-sensitive\n"
                          u"identity=device-files\n"_s;
    const auto configured = parseDeviceRule(contents);
    QVERIFY(configured);
    const auto unrestricted = parseDeviceRule(u"vendor=feed\nproduct=5678\n"_s);
    QVERIFY(unrestricted);
    QCOMPARE(unrestricted->source, IdentitySource::Scsi);
    QVERIFY(!parseDeviceRule(contents + u"identity=scsi\n"_s));
    QVERIFY(!parseDeviceRule(u"vendor=feed\nproduct=wrong\n"_s));
    QVERIFY(!parseDeviceRule(u"vendor=feed\nproduct=5678\nidentity=typo\n"_s));
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    QFile file(temp.filePath(u"custom.conf"_s));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QCOMPARE(file.write(contents.toUtf8()), contents.size());
    file.close();
    const auto rules = loadDeviceRules(temp.path());
    QCOMPARE(rules.size(), 1);

    QVariantMap drive{{u"ConnectionBus"_s, u"usb"_s},
                      {u"UsbVendor"_s, u"feed"_s},
                      {u"UsbProduct"_s, u"5678"_s},
                      {u"UsbSerial"_s, u"Case-sensitive"_s}};
    QVERIFY(!recognizeDevice(drive, {}, {}));
    const auto recognized = recognizeDevice(drive, {}, rules);
    QVERIFY(recognized);
    QCOMPARE(recognized->source, IdentitySource::DeviceFiles);
    QVERIFY(recognized->guid.isEmpty());
    QVERIFY(!recognizeDevice(drive, {}, {*configured, *unrestricted}));
    drive.insert(u"UsbSerial"_s, u"case-sensitive"_s);
    QVERIFY(!recognizeDevice(drive, {}, rules));
    QVERIFY(recognizeDevice(drive, {}, {*unrestricted}));
    drive.insert(u"ConnectionBus"_s, u"ata"_s);
    QVERIFY(!recognizeDevice(drive, {}, {*unrestricted}));
}

void LogicTest::patchObject() {
    const QJsonObject start{{u"name"_s, u"old"_s},
                            {u"replaced"_s, 1},
                            {u"deleted"_s, 2},
                            {u"nested"_s, QJsonObject{{u"keep"_s, true}, {u"remove"_s, 0}}}};
    const QJsonObject patch{
        {u"replaced"_s, QJsonArray{2}},
        {u"deleted"_s, QJsonValue::Null},
        {u"nested"_s, QJsonObject{{u"remove"_s, QJsonValue::Null}, {u"new"_s, 3}}}};
    const QJsonObject expected{{u"name"_s, u"old"_s},
                               {u"replaced"_s, QJsonArray{2}},
                               {u"nested"_s, QJsonObject{{u"keep"_s, true}, {u"new"_s, 3}}}};
    QCOMPARE(mergePatch(start, patch).toObject(), expected);
}

void LogicTest::deviceActionFlags_data() {
    QTest::addColumn<int>("state");
    QTest::addColumn<bool>("attached");
    QTest::addColumn<bool>("mounted");
    QTest::addColumn<bool>("verified");
    QTest::addColumn<bool>("busy");
    QTest::addColumn<bool>("cancellableSync");
    QTest::addColumn<bool>("sync");
    QTest::addColumn<bool>("eject");
    using S = DeviceState;
    QTest::newRow("ready") << int(S::Ready) << true << true << true << false << false << true
                           << true;
    QTest::newRow("detached") << int(S::Disconnected) << false << false << true << false << false
                              << false << false;
    QTest::newRow("lost-attachment")
        << int(S::Ready) << false << true << true << false << false << false << false;
    QTest::newRow("unmounted") << int(S::Connected) << true << false << true << false << false
                               << false << true;
    QTest::newRow("no-backup") << int(S::Ready) << true << true << false << false << false << false
                               << true;
    QTest::newRow("first-backup") << int(S::FirstConnect) << true << true << false << true << false
                                  << false << true;
    QTest::newRow("busy") << int(S::Ready) << true << true << true << true << false << false
                          << true;
    QTest::newRow("syncing") << int(S::Syncing) << true << true << true << true << true << false
                             << false;
    QTest::newRow("sync-publishing")
        << int(S::Syncing) << true << true << true << true << false << false << false;
    QTest::newRow("ejecting") << int(S::Ejecting) << true << false << true << true << false << false
                              << false;
    QTest::newRow("safe") << int(S::SafeToUnplug) << true << false << true << false << false
                          << false << false;
    QTest::newRow("retry-after-error")
        << int(S::Problem) << true << true << true << false << false << true << true;
}

void LogicTest::deviceActionFlags() {
    QFETCH(int, state);
    QFETCH(bool, attached);
    QFETCH(bool, mounted);
    QFETCH(bool, verified);
    QFETCH(bool, busy);
    QFETCH(bool, cancellableSync);
    QFETCH(bool, sync);
    QFETCH(bool, eject);
    const auto actions =
        deviceActions(DeviceState(state), attached, {mounted, verified, mounted, mounted, false},
                      busy, cancellableSync, {}, DeviceState(state) == DeviceState::Syncing);
    QCOMPARE(actions.canSync, sync);
    QCOMPARE(actions.canEject, eject);
    QCOMPARE(actions.canStopSync,
             attached && state == int(DeviceState::Syncing) && busy && cancellableSync);
}

void LogicTest::independentDeviceReadiness() {
    const auto brokenDb =
        deviceActions(DeviceState::Problem, true, {true, true, true, false, false}, false, false);
    QVERIFY(!brokenDb.canSync);
    QVERIFY(brokenDb.canRestore && brokenDb.canBackup && brokenDb.canEject);
    QCOMPARE(brokenDb.recoveryAction, u"restore"_s);

    const auto incomplete =
        deviceActions(DeviceState::Problem, true, {true, true, false, true, false}, false, false);
    QVERIFY(!incomplete.canSync && incomplete.canPrepare);
    QCOMPARE(incomplete.recoveryAction, u"retry-prepare"_s);

    const DeviceProblems imports{.imports = {{{u"code"_s, u"ImportSkipped"_s}}}};
    const auto partial =
        deviceActions(DeviceState::Ready, true, {true, true, true, true}, false, false, imports);
    QVERIFY(partial.canSync && partial.canPrepare);
    QCOMPARE(partial.recoveryAction, u"retry-prepare"_s);

    const auto ready =
        deviceActions(DeviceState::Ready, true, {true, true, true, true, false}, false, false);
    QVERIFY(ready.canSync && ready.canBackup && ready.canRestore);
    QVERIFY(ready.recoveryAction.isEmpty());

    const auto noMount = deviceActions(DeviceState::Connected, true, {}, false, false);
    QVERIFY(noMount.canEject && !noMount.canBackup && !noMount.canRestore && !noMount.canSync);
}

void LogicTest::mergesDeviceProblemCategories() {
    const QVariantMap plan{{u"code"_s, u"NeedsConversion"_s}};
    const QVariantMap playlist{{u"code"_s, u"PlaylistEntrySkipped"_s}};
    const QVariantMap staging{{u"code"_s, u"UnreadableStagingItem"_s}};
    const QVariantMap imports{{u"code"_s, u"ImportSkipped"_s}};
    const QVariantMap prepare{{u"code"_s, u"Failed"_s}, {u"detail"_s, u"prepare"_s}};
    const QVariantMap sync{{u"code"_s, u"Failed"_s}, {u"detail"_s, u"sync"_s}};
    const QVariantMap restore{{u"code"_s, u"Failed"_s}, {u"detail"_s, u"restore"_s}};
    DeviceProblems current;
    mergeDeviceProblems(current, {.plan = Rows{plan}, .imports = Rows{imports}});
    mergeDeviceProblems(current, {.failure = JobProblemUpdate{ProblemJob::Restore, {restore}}});
    mergeDeviceProblems(current, {.staging = Rows{staging, playlist},
                                  .failure = JobProblemUpdate{ProblemJob::Prepare, {prepare}}});
    mergeDeviceProblems(current, {.failure = JobProblemUpdate{ProblemJob::Sync, {sync}}});
    mergeDeviceProblems(current, {});
    QCOMPARE(current.rows(), (Rows{plan, staging, playlist, imports, prepare, sync, restore}));
    mergeDeviceProblems(current, {.plan = Rows{},
                                  .staging = Rows{playlist},
                                  .failure = JobProblemUpdate{ProblemJob::Restore, {}}});
    QCOMPARE(current.rows(), (Rows{playlist, imports, prepare, sync}));
    mergeDeviceProblems(current, {.staging = Rows{},
                                  .imports = Rows{},
                                  .failure = JobProblemUpdate{ProblemJob::Prepare, {}}});
    QCOMPARE(current.rows(), Rows{sync});
}

void LogicTest::deviceSkipRowsLastUntilJobRunsAgain() {
    const QVariantMap staged{{u"code"_s, u"StageSkipped"_s}, {u"path"_s, u"/a.mp3"_s}};
    const QVariantMap admitted{{u"code"_s, u"DeviceAdmissionSkipped"_s}, {u"path"_s, u"/b.mp3"_s}};
    const QVariantMap playlist{{u"code"_s, u"PlaylistEntrySkipped"_s}};
    DeviceProblems current;
    mergeDeviceProblems(current, {.staging = Rows{playlist},
                                  .jobSkips = JobSkipUpdate{u"StageSkipped"_s, {staged}}});
    mergeDeviceProblems(current,
                        {.jobSkips = JobSkipUpdate{u"DeviceAdmissionSkipped"_s, {admitted}}});
    QCOMPARE(current.rows(), (Rows{playlist, admitted, staged}));
    // A staging scan or another operation leaves them; the same operation replaces its own.
    mergeDeviceProblems(current, {.staging = Rows{}});
    QCOMPARE(current.rows(), (Rows{admitted, staged}));
    mergeDeviceProblems(current, {.jobSkips = JobSkipUpdate{u"StageSkipped"_s, {}}});
    QCOMPARE(current.rows(), Rows{admitted});

    WorkResult out;
    out.imports.skip(u"42"_s, u"/ipod/import.mp3"_s, u"Import"_s, u"Bad"_s);
    out.stageSkips.skip(u"song:1"_s, u"/music/stage.mp3"_s, u"Stage"_s, u"Gone"_s);
    out.saveSkips.skip(u"Music/save.mp3"_s, u"/stage/save.mp3"_s, u"Save"_s, u"Gone"_s);
    out.syncSkips.skip(u"Music/sync.mp3"_s, u"/stage/sync.mp3"_s, u"Sync"_s, u"Too large"_s);
    out.librarySkips.skip(u"x"_s, u"/library/scan.flac"_s, u"Scan"_s, u"Unsupported"_s);
    QCOMPARE(skippedDevicePaths(out), (QStringList{u"/ipod/import.mp3"_s, u"/music/stage.mp3"_s,
                                                   u"/stage/save.mp3"_s, u"/stage/sync.mp3"_s}));
    const auto sync = jobSkipUpdate(Operation::Sync, out);
    QVERIFY(sync && sync->code == u"DeviceAdmissionSkipped"_s && sync->rows.size() == 1);
    QCOMPARE(sync->rows.first().value(u"path"_s).toString(), u"/stage/sync.mp3"_s);
    QCOMPARE(jobSkipUpdate(Operation::StagePaths, out)->code, u"StageSkipped"_s);
    QCOMPARE(jobSkipUpdate(Operation::Save, out)->rows.size(), 1);
    QVERIFY(jobSkipUpdate(Operation::Stage, WorkResult{})->rows.isEmpty());
    QVERIFY(!jobSkipUpdate(Operation::Prepare, out));
}

void LogicTest::setupBlocksSyncOnly() {
    const DeviceReadiness ready{true, true, true, true};
    auto setup = ready;
    setup.needsSetup = true;
    const auto before = deviceActions(DeviceState::Ready, true, setup, false, false);
    const auto after = deviceActions(DeviceState::Ready, true, ready, false, false);
    QVERIFY(!before.canSync);
    QVERIFY(after.canSync);
    QVERIFY(before.canEject && before.canBackup && before.canRestore && before.canPrepare);
    QCOMPARE(before.recoveryAction, after.recoveryAction);
}

void LogicTest::setupImportDecision() {
    QVERIFY(waitForSetupBeforeImport({}));
    QVERIFY(waitForSetupBeforeImport({{u"setupCompleted"_s, false}}));
    QVERIFY(!waitForSetupBeforeImport({{u"setupCompleted"_s, true}}));
    DeviceReadiness waiting;
    waiting.mountedIdentity = waiting.databaseReadable = waiting.needsSetup =
        waiting.waitingForSetup = true;
    const auto actions = deviceActions(DeviceState::Ready, true, waiting, false, false);
    QVERIFY(actions.canEject);
    QVERIFY(!actions.canSync && !actions.canBackup && !actions.canRestore && !actions.canPrepare);
    QVERIFY(actions.recoveryAction.isEmpty());
    waiting.setupCheckRefused = true;
    QVERIFY(
        deviceActions(DeviceState::Ready, true, waiting, false, false).recoveryAction.isEmpty());
    waiting.needsSetup = false;
    const auto refused = deviceActions(DeviceState::Ready, true, waiting, false, false);
    QVERIFY(refused.canPrepare && refused.canEject);
    QVERIFY(!refused.canSync && !refused.canBackup && !refused.canRestore);
    QCOMPARE(refused.recoveryAction, u"retry-prepare"_s);
    QVERIFY(deviceActions(DeviceState::Ready, true, waiting, true, false).recoveryAction.isEmpty());
    waiting.setupCheckRefused = false;
    QVERIFY(
        deviceActions(DeviceState::Ready, true, waiting, false, false).recoveryAction.isEmpty());
    waiting.waitingForSetup = false;
    waiting.waitingForFirstImport = true;
    waiting.needsSetup = false;
    const auto offered = deviceActions(DeviceState::Ready, true, waiting, false, false);
    QVERIFY(offered.canSync && offered.canEject);
    QVERIFY(!offered.canBackup && !offered.canRestore);
    QVERIFY(offered.recoveryAction.isEmpty());
    waiting.needsSetup = true;
    QVERIFY(!deviceActions(DeviceState::Ready, true, waiting, false, false).canSync);
}

void LogicTest::setupWaitFollowsSetting() {
    for (const bool completed : {false, true}) {
        for (const bool estimate : {false, true}) {
            QCOMPARE(setupWait(false, completed, estimate), SetupWait::None);
            QCOMPARE(setupWait(true, completed, estimate), !completed ? SetupWait::Setup
                                                           : estimate ? SetupWait::Question
                                                                      : SetupWait::Check);
        }
    }
}

void LogicTest::setupFinishReason() {
    const auto checking = u"iPut is still checking this iPod. This takes a few seconds."_s;
    const auto failed = u"iPut couldn't check this iPod yet. See the message above."_s;
    for (const bool known : {false, true}) {
        for (const bool busy : {false, true}) {
            for (const bool empty : {false, true}) {
                QVERIFY(setupFinishBlockedReason(false, known, busy, empty).isEmpty());
                QCOMPARE(setupFinishBlockedReason(true, known, busy, empty),
                         !known ? (busy ? checking : failed)
                                : (empty && busy ? checking : QString()));
            }
        }
    }
}

void LogicTest::prepareRecoveryModes() {
    using enum DeviceState;
    using enum PrepareMode;
    QCOMPARE(prepareMode(Ready, true, true, false), Resume);
    QCOMPARE(prepareMode(Problem, true, true, false), Resume);
    QCOMPARE(prepareMode(Problem, true, false, false), Full);
    QCOMPARE(prepareMode(Ready, true, false, false), Unavailable);
    QCOMPARE(prepareMode(Problem, false, false, false), Unavailable);
    QCOMPARE(prepareMode(Problem, true, false, true), Unavailable);
    QCOMPARE(prepareMode(FirstConnect, true, true, false), Unavailable);
    QVERIFY(hasUnreadableStagingItems({{{u"code"_s, u"UnreadableStagingItem"_s}}}));
    QVERIFY(!hasUnreadableStagingItems({{{u"code"_s, u"ImportSkipped"_s}}}));

    DeviceReadiness mounted{true, true, true, true};
    const DeviceProblems staging{.staging = {{{u"code"_s, u"UnreadableStagingItem"_s}}}};
    const auto readableDb = deviceActions(Ready, true, mounted, false, false, staging);
    QCOMPARE(readableDb.recoveryAction, u"retry-prepare"_s);
    QVERIFY(readableDb.canPrepare && readableDb.canSync);
    mounted.databaseReadable = false;
    QCOMPARE(deviceActions(Problem, true, mounted, false, false, staging).recoveryAction,
             u"restore"_s);
    const auto early = deviceActions(Problem, true, {}, false, false);
    QCOMPARE(early.recoveryAction, u"retry-prepare"_s);
    QVERIFY(early.canPrepare && !early.canSync);
    QVERIFY(deviceActions(Problem, false, {}, false, false).recoveryAction.isEmpty());
    QVERIFY(deviceActions(Problem, true, {}, true, false).recoveryAction.isEmpty());
}

void LogicTest::managedObjects() {
    class Child : public BusObject {
    public:
        Child(const QDBusConnection &bus, const QString &path, const QString &interface)
            : BusObject(bus, path, interface) {}
        using BusObject::publish;
    };
    const QDBusConnection bus(u"nonexistent-test-connection"_s);
    ManagedRoot root(bus);
    const auto interface = QString::fromLatin1(iput::dbus::DeviceInterface);
    Child child(bus, QString::fromLatin1(iput::dbus::Devices) + u"000A270021000001"_s, interface);
    QSignalSpy added(&root, &ManagedRoot::InterfacesAdded);
    QSignalSpy removed(&root, &ManagedRoot::InterfacesRemoved);
    QCOMPARE(QByteArray(QDBusMetaType::typeToSignature(QMetaType::fromType<ManagedObjects>())),
             QByteArray("a{oa{sa{sv}}}"));
    QVERIFY(root.GetManagedObjects().isEmpty());
    child.publish({{u"Name"_s, u"iPod"_s}});
    root.addManaged(&child);
    QCOMPARE(added.size(), 1);
    QCOMPARE(
        root.GetManagedObjects().value(child.path()).value(interface).value(u"Name"_s).toString(),
        u"iPod"_s);
    child.publish({{u"Name"_s, u"Blue iPod"_s}});
    QCOMPARE(
        root.GetManagedObjects().value(child.path()).value(interface).value(u"Name"_s).toString(),
        u"Blue iPod"_s);
    root.removeManaged(&child);
    QCOMPARE(removed.size(), 1);
    QVERIFY(root.GetManagedObjects().isEmpty());
}

void LogicTest::libraryGroupStageIds() {
    const QVariantMap first{{u"id"_s, u"one"_s},
                            {u"artist"_s, u"Artist"_s},
                            {u"albumArtist"_s, u"Artist"_s},
                            {u"album"_s, u"Album"_s},
                            {u"available"_s, true}};
    auto second = first;
    second.insert(u"id"_s, u"two"_s);
    const auto albums = itemView({first, second}, {}, {}, u"albums"_s, {}, true);
    QCOMPARE(albums.size(), 1);
    QCOMPARE(albums.first().value(u"stageIds"_s).toStringList(), (QStringList{u"one"_s, u"two"_s}));
    QCOMPARE(albums.first().value(u"state"_s).toString(), u"none"_s);
    second.insert(u"available"_s, false);
    const auto artists = itemView({first, second}, {}, {}, u"artists"_s, {}, true);
    QCOMPARE(artists.first().value(u"state"_s).toString(), u"offline"_s);
    QVERIFY(!artists.first().contains(u"stageIds"_s));
}

void LogicTest::patchOtherTypes() {
    QCOMPARE(mergePatch(QJsonObject{}, u"scalar"_s).toString(), u"scalar"_s);
    QCOMPARE(mergePatch(QJsonArray{1, 2}, QJsonArray{3}).toArray(), QJsonArray{3});
    QVERIFY(mergePatch(QJsonObject{}, QJsonValue::Null).isNull());
    const QJsonObject patch{{u"a"_s, 1}, {u"b"_s, QJsonValue::Null}};
    const QJsonObject expected{{u"a"_s, 1}};
    QCOMPARE(mergePatch(42, patch).toObject(), expected);
}

void LogicTest::revisions() {
    QVERIFY(revisionMatches(u"revision"_s, u"revision"_s));
    QVERIFY(!revisionMatches(u"stale"_s, u"revision"_s));
    QVERIFY(!revisionMatches({}, {}));
}

void LogicTest::settingsRoundTrip() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto path = temp.filePath(u"settings.json"_s);
    Settings repo(path);
    QVERIFY(repo.load().ok());
    const auto initial = repo.revision;
    QVERIFY(repo.update(initial, uR"({"name":"Classic"})"_s, validDeviceSettings).ok());
    const auto current = repo.revision;
    QVERIFY(current != initial);
    QCOMPARE(repo.update(initial, u"{}"_s, validDeviceSettings).code, u"Conflict"_s);
    QCOMPARE(repo.update(current, u"[]"_s, validDeviceSettings).code, u"InvalidArgument"_s);
    QCOMPARE(repo.update(current, u"{bad"_s, validDeviceSettings).code, u"InvalidArgument"_s);
    QVERIFY(repo.update(current, u"{}"_s, validDeviceSettings).ok());
    QCOMPARE(repo.revision, current);
    Settings reopened(path);
    QVERIFY(reopened.load().ok());
    QCOMPARE(reopened.json(), uR"({"name":"Classic"})"_s);
    QFile edited(path);
    QVERIFY(edited.open(QIODevice::WriteOnly));
    QCOMPARE(edited.write("{broken"), 7);
    edited.close();
    QCOMPARE(repo.update(current, u"{}"_s, validDeviceSettings).code, u"Failed"_s);
    QVERIFY(edited.open(QIODevice::ReadOnly));
    QCOMPARE(edited.readAll(), QByteArray("{broken"));
}

void LogicTest::persistsBootScopedPlugClaims() {
    const QTemporaryDir dir;
    const auto path = dir.filePath(u"plug.json"_s);
    using enum iput::core::PlugAction;
    QVERIFY(!bootIdentity().isEmpty());
    Settings first(path);
    QVERIFY(!claimPlugAction(first, {}, 12, OpenIPut));
    QVERIFY(!claimPlugAction(first, u"one"_s, 0, OpenIPut));
    QVERIFY(claimPlugAction(first, u"one"_s, 12, OpenIPut));
    Settings resumed(path);
    QVERIFY(!claimPlugAction(resumed, u"one"_s, 12, OpenIPut));
    QVERIFY(claimPlugAction(resumed, u"one"_s, 12, SyncAndEject));
    QVERIFY(!claimPlugAction(resumed, u"one"_s, 12, SyncAndEject));
    // Given back, it can be claimed again. Other claims stay.
    QVERIFY(releasePlugAction(resumed, u"one"_s, 12, SyncAndEject));
    QVERIFY(!claimPlugAction(resumed, u"one"_s, 12, OpenIPut));
    QVERIFY(!releasePlugAction(resumed, u"one"_s, 13, OpenIPut));
    QVERIFY(!releasePlugAction(resumed, u"two"_s, 12, OpenIPut));
    QVERIFY(!claimPlugAction(resumed, u"one"_s, 12, OpenIPut));
    QVERIFY(claimPlugAction(resumed, u"one"_s, 12, SyncAndEject));
    QVERIFY(!claimPlugAction(resumed, u"one"_s, 12, SyncAndEject));
    QVERIFY(claimPlugAction(resumed, u"one"_s, 13, OpenIPut));
    QVERIFY(claimPlugAction(resumed, u"two"_s, 13, OpenIPut));
}

void LogicTest::oversizedSettingsAreNotReplaced() {
    const QTemporaryDir dir;
    const auto path = dir.filePath(u"settings.json"_s);
    Settings settings(path, SettingsFile::DevicePreferences);
    const QJsonObject large{{u"name"_s, QString(512 * 1024, u'x')}};
    QCOMPARE(settings.save(large).code, u"TooLarge"_s);
    QVERIFY(!QFile::exists(path));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const auto size = 512 * 1024;
    QVERIFY(file.resize(size));
    file.close();
    QCOMPARE(settings.load().code, u"TooLarge"_s);
    QVERIFY(!settings.save({{u"name"_s, u"would replace"_s}}).ok());
    QCOMPARE(QFileInfo(path).size(), size);
}

void LogicTest::startsWithDamagedSettings_data() {
    QTest::addColumn<QByteArray>("lastGood");
    QTest::newRow("last good") << QByteArray(R"({"appIconStyle":"neon"})");
    QTest::newRow("defaults") << QByteArray{};
}

void LogicTest::startsWithDamagedSettings() {
    QFETCH(QByteArray, lastGood);
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const Paths paths{temp.path(), temp.filePath(u"data"_s), temp.filePath(u"cache"_s),
                      temp.filePath(u"staging"_s)};
    const auto path = temp.filePath(u"settings.json"_s);
    const auto copy = path + u".last-good"_s;
    const QByteArray damaged("{\"libraryFolders\": [");
    const auto writeBytes = [](const QString &filePath, const QByteArray &bytes) {
        QFile file(filePath);
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    QVERIFY(writeBytes(path, damaged));
    if (!lastGood.isEmpty())
        QVERIFY(writeBytes(copy, lastGood));

    auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    qsizetype rootScans = 0;
    Service service(paths, bus);
    countRootScans(service, bus, rootScans);
    QVERIFY(service.start());
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    const auto problem = service.property("SettingsProblem").toString();
    QVERIFY(problem.contains(path));
    QVERIFY(problem.contains(lastGood.isEmpty() ? u"started with default settings"_s
                                                : u"loaded the last good copy"_s));
    const auto preserved = QDir(temp.path()).entryList({u"settings.json.damaged-*"_s}, QDir::Files);
    QCOMPARE(preserved.size(), 1);
    const auto preservedPath = temp.filePath(preserved.first());
    QVERIFY(problem.contains(preservedPath));
    const auto read = [](const QString &filePath) {
        QFile file(filePath);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    QCOMPARE(read(path), damaged);
    QCOMPARE(read(preservedPath), damaged);
    QCOMPARE(read(copy), lastGood);
    QCOMPARE(service.property("AppIconStyle").toString(),
             lastGood.isEmpty() ? u"plastic"_s : u"neon"_s);

    QString revision;
    service.GetSettings(revision);
    QVERIFY(!service.UpdateSettings(revision, uR"({"appIconStyle":"drawing"})"_s).isEmpty());
    QCOMPARE(service.property("SettingsProblem").toString(), QString{});
    QCOMPARE(service.property("AppIconStyle").toString(), u"drawing"_s);
    QVERIFY(read(path) != damaged);
    QCOMPARE(read(path), read(copy));
    QCOMPARE(read(preservedPath), damaged);
    QCOMPARE(waitForOwnLibrary(bus).type(), QDBusMessage::ReplyMessage);
    QCOMPARE(rootScans, 0);
}

void LogicTest::keepsLastGoodAfterFlushFailure() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto path = temp.filePath(u"device.json"_s);
    bool failFlush = false;
    Settings settings(path, SettingsFile::DeviceState, [&](const QString &) -> Result {
        return failFlush ? Result{u"Failed"_s, u"Injected flush failure"_s} : Result{};
    });
    const auto read = [](const QString &filePath) {
        QFile file(filePath);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
    };
    QVERIFY(settings.saveDurable({{u"Serial"_s, u"before"_s}}).ok());
    const auto lastGood = path + u".last-good"_s;
    const auto good = read(lastGood);
    QVERIFY(!good.isEmpty());
    QCOMPARE(good, read(path));
    failFlush = true;
    const auto saved = settings.saveDurable({{u"Serial"_s, u"after"_s}});
    QCOMPARE(saved.failure, DurableSaveFailure::Flush);
    QVERIFY(read(path).contains("after"));
    QVERIFY(settings.load().ok());
    QCOMPARE(read(lastGood), good);
    failFlush = false;
    QVERIFY(settings.saveDurable(settings.value).ok());
    QCOMPARE(read(lastGood), read(path));
}

void LogicTest::checksRecoveredDeviceMedia() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.filePath(u"mount"_s));
    QVERIFY(root.mkpath(u"iPod_Control/Device"_s));
    QVERIFY(root.mkpath(u"iPod_Control/Music/F00"_s));
    QVERIFY(root.mkpath(u"iPod_Control/iTunes"_s));
    QFile raw(QFINDTESTDATA("../fixtures/SysInfoExtended"));
    QVERIFY(raw.open(QIODevice::ReadOnly));
    const auto bytes = raw.readAll();
    const auto guid = parseIdentity(bytes).guid;
    QVERIFY(!guid.isEmpty());
    QCOMPARE(writeIdentityFiles(root.path(), bytes, parseIdentity(bytes, guid)), QString{});
    GpodDatabase db;
    QCOMPARE(db.open(root.path(), DatabaseMode::CreateNew, guid), QString{});
    QFile track(temp.filePath(u"fixture.mp3"_s));
    QVERIFY(track.open(QIODevice::WriteOnly));
    QCOMPARE(track.write("placeholder media"), 17);
    track.close();
    TrackInput input;
    input.mediaFile = track.fileName();
    input.durationMs = 1000;
    input.tags.title = u"Fixture track"_s;
    input.tags.kind = MediaKind::Music;
    const auto added = db.addTrack(input);
    QCOMPARE(added.error, QString{});
    QCOMPARE(db.write(), QString{});
    const auto media = db.tracks().first().mediaPath;
    db.close();
    QVERIFY(recoveredDeviceChecksOut(root.path()));

    QFile partial(media + u".iput-recovery-test.partial"_s);
    QVERIFY(partial.open(QIODevice::WriteOnly));
    partial.close();
    QVERIFY(!recoveredDeviceChecksOut(root.path()));
    QVERIFY(partial.remove());
    QVERIFY(QFile::remove(media));
    QVERIFY(!recoveredDeviceChecksOut(root.path()));
}

void LogicTest::deviceSettings() {
    QVERIFY(validDeviceSettings({{u"plugAction"_s, u"sync-eject"_s},
                                 {u"accent"_s, u"wheel"_s},
                                 {u"bodyColor"_s, u"#a1b2c3"_s},
                                 {u"videoFraming"_s, u"whole"_s}}));
    QVERIFY(!validDeviceSettings({{u"bodyColor"_s, u"red"_s}}));
    QVERIFY(!validDeviceSettings({{u"name"_s, u" "_s}}));
    QVERIFY(!validDeviceSettings({{u"guid"_s, u"000A270001020304"_s}}));
}

void LogicTest::deviceSetup() {
    const auto guid = u"000A270021397D25"_s;
    const auto generated = u"iPod "_s + guid;
    const auto completed = u"setupCompleted"_s;
    const auto step = u"setupStep"_s;
    QCOMPARE(suggestedDeviceName({}, guid), u"My iPod"_s);
    QCOMPARE(suggestedDeviceName(generated, guid), u"My iPod"_s);
    QCOMPARE(suggestedDeviceName(u"Blue iPod"_s, guid), u"Blue iPod"_s);
    QVERIFY(!migrateDeviceSetup({{u"name"_s, generated}}, guid, false).value(completed).toBool());
    QVERIFY(migrateDeviceSetup({{u"name"_s, u"Classic"_s}}, guid, false).value(completed).toBool());
    QVERIFY(migrateDeviceSetup({}, guid, true).value(completed).toBool());
    QVERIFY(!migrateDeviceSetup({{completed, false}}, guid, true).value(completed).toBool());
    QCOMPARE(normalizedDeviceSetup({}).value(step).toInt(-1), 0);
    QCOMPARE(normalizedDeviceSetup({{step, -8}}).value(step).toInt(-1), 0);
    QVERIFY(!validDeviceSettings({{step, 0.5}}));
    QVERIFY(!validDeviceSettings({{step, u"2"_s}}));
    QVERIFY(!validDeviceSettings({{completed, 0}}));

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto path = temp.filePath(u"device.json"_s);
    Settings settings(path);
    QVERIFY(settings.save(normalizedDeviceSetup({})).ok());
    QVERIFY(settings
                .update(settings.revision, uR"({"name":"Classic","setupStep":7})"_s,
                        validDeviceSettings, normalizedDeviceSetup)
                .ok());
    Settings reopened(path);
    QVERIFY(reopened.load().ok());
    const auto draft = deviceSetupProperties(reopened.value, guid);
    QCOMPARE(draft.value(u"NeedsSetup"_s), true);
    QCOMPARE(draft.value(u"SetupStep"_s), 2u);
    QCOMPARE(draft.value(u"SuggestedName"_s), u"Classic"_s);
    QVERIFY(reopened
                .update(reopened.revision, uR"({"setupCompleted":true})"_s, validDeviceSettings,
                        normalizedDeviceSetup)
                .ok());
    QVERIFY(settings.load().ok());
    QCOMPARE(deviceSetupProperties(settings.value, guid).value(u"NeedsSetup"_s), false);
}

void LogicTest::linkedSyncEjectSetting() {
    const auto key = u"linkSyncEject"_s;
    QVERIFY(!syncEjectLinked({}));
    QVERIFY(validDeviceSettings({{key, true}}));
    QVERIFY(validDeviceSettings({{key, false}}));
    QVERIFY(!validDeviceSettings({{key, 1}}));
    QVERIFY(!validDeviceSettings({{key, u"true"_s}}));
    QVERIFY(!validDeviceSettings({{key, QJsonValue::Null}}));

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto path = temp.filePath(u"device.json"_s);
    Settings settings(path);
    QVERIFY(settings.save(normalizedDeviceSetup({})).ok());
    const auto initial = settings.revision;
    QVERIFY(settings
                .update(initial, uR"({"linkSyncEject":true})"_s, validDeviceSettings,
                        normalizedDeviceSetup)
                .ok());
    QVERIFY(settings.revision != initial);
    Settings reopened(path);
    QVERIFY(reopened.load().ok());
    QVERIFY(syncEjectLinked(reopened.value));
    QCOMPARE(reopened.revision, settings.revision);
    const auto linked = reopened.revision;
    QCOMPARE(reopened
                 .update(linked, uR"({"linkSyncEject":"yes"})"_s, validDeviceSettings,
                         normalizedDeviceSetup)
                 .code,
             u"InvalidArgument"_s);
    QCOMPARE(reopened.revision, linked);
    QCOMPARE(reopened
                 .update(initial, uR"({"linkSyncEject":false})"_s, validDeviceSettings,
                         normalizedDeviceSetup)
                 .code,
             u"Conflict"_s);
    QVERIFY(reopened
                .update(linked, uR"({"linkSyncEject":null})"_s, validDeviceSettings,
                        normalizedDeviceSetup)
                .ok());
    QVERIFY(!syncEjectLinked(reopened.value));
    QVERIFY(!reopened.value.contains(key));
}

void LogicTest::appSettings() {
    const auto icon = u"appIconStyle"_s;
    const auto aliases = u"artistAliases"_s;
    QCOMPARE(effectiveAppSettings({}).value(icon).toString(), u"plastic"_s);
    QCOMPARE(effectiveAppSettings({}).value(aliases), QJsonValue(QJsonObject{}));
    for (const auto &style : {u"plastic"_s, u"neon"_s, u"drawing"_s}) {
        const QJsonObject settings{{icon, style}, {u"stagingRoot"_s, u"/staging"_s}};
        QVERIFY(validAppSettings(settings));
        auto expected = settings;
        expected.insert(aliases, QJsonObject{});
        expected.insert(u"librarySort"_s, u"name"_s);
        expected.insert(u"deviceSort"_s, u"name"_s);
        QCOMPARE(effectiveAppSettings(settings), expected);
    }
    QVERIFY(!validAppSettings({{icon, u"dark"_s}}));
    QVERIFY(!validAppSettings({{icon, 5}}));
    QVERIFY(!validAppSettings({{icon, QJsonValue::Null}}));
    const QJsonObject folder{{u"path"_s, u"/music"_s}, {u"videoKind"_s, u"movies"_s}};
    QVERIFY(validAppSettings(
        {{u"libraryFolders"_s, QJsonArray{folder}}, {u"stagingRoot"_s, u"/songs"_s}}));
    QVERIFY(!validAppSettings({{u"libraryFolders"_s, QJsonArray{folder, folder}}}));
    QVERIFY(!validAppSettings({{u"stagingRoot"_s, u"relative"_s}}));
    QVERIFY(!validAppSettings({{u"conversion"_s, QJsonObject{{u"renderNode"_s, 1}}}}));
}

void LogicTest::changes() {
    const QVariantMap before{{u"Name"_s, u"Pod"_s}, {u"Count"_s, 1u}};
    const QVariantMap after{{u"Name"_s, u"Pod"_s}, {u"Count"_s, 2u}};
    const QVariantMap expected{{u"Count"_s, 2u}};
    QCOMPARE(changedProperties(before, after), expected);
    QVERIFY(changedProperties(after, after).isEmpty());
}

void LogicTest::recognition() {
    const QVariantMap drive{{u"ConnectionBus"_s, u"usb"_s},
                            {u"UsbVendor"_s, u"05ac"_s},
                            {u"UsbProduct"_s, u"1261"_s},
                            {u"Serial"_s, u"000a270001020304"_s}};
    const QByteArray link =
        QByteArray("/dev/disk/by-id/usb-Apple_iPod_000a270001020304-0:0") + '\0';
    QCOMPARE(recognizeIpod(drive, {"/dev/sda", link}), u"000A270001020304"_s);
    QVERIFY(recognizeIpod(drive, {"/dev/disk/by-id/usb-Apple_iPod_000a270001020304-0:0-part1"})
                .isEmpty());
    QVERIFY(
        recognizeIpod(drive, {link, "/dev/disk/by-id/usb-Apple_iPod_000A270000000001"}).isEmpty());
    auto other = drive;
    other[u"UsbProduct"_s] = u"1260"_s;
    QVERIFY(recognizeIpod(other, {link}).isEmpty());
    other = drive;
    other[u"UsbVendor"_s] = u"0000"_s;
    QVERIFY(recognizeIpod(other, {link}).isEmpty());
    other = drive;
    other[u"Serial"_s] = u"000A270000000001"_s;
    QVERIFY(recognizeIpod(other, {link}).isEmpty());
    QVERIFY(decodePath(QByteArray("/a\0b", 4)).isEmpty());
    QVERIFY(!validGuid(u"0000000000000000"_s));
}

void LogicTest::problems() {
    using enum SyncProblemKind;
    for (const auto kind :
         {MissingStagingFile, MissingDeviceTrack, MissingDeviceFile, NeedsConversion}) {
        QVERIFY(!isBlockingProblem(kind));
        QVERIFY(!isBlockingProblem(problemCode(kind)));
    }
    QVERIFY(isBlockingProblem(NotEnoughDeviceSpace));
    QVERIFY(isBlockingProblem(problemCode(NotEnoughDeviceSpace)));
    QVERIFY(isBlockingProblem(u"DeviceIdentityMissing"_s));
    SyncPlan plan;
    plan.problems = {{NeedsConversion, u"Music/a.mp3"_s, 0, u"codec"_s},
                     {NeedsConversion, u"Music/b.mp3"_s, 0, {}}};
    const auto rows = problemRows(plan, false);
    QCOMPARE(rows.size(), 2);
    QCOMPARE(rows.last().value(u"count"_s).toUInt(), 2u);
    QCOMPARE(rows.last().value(u"detail"_s).toString(), u"codec"_s);
    QCOMPARE(rows.last().value(u"items"_s).toStringList().size(), 2);
}

void LogicTest::plannedPlugAction() {
    SyncPlan plan;
    plan.problems = {{SyncProblemKind::NeedsConversion, u"bad.mp3"_s, 0, {}},
                     {SyncProblemKind::MissingStagingFile, u"missing.mp3"_s, 0, {}},
                     {SyncProblemKind::MissingDeviceFile, u"lost.mp3"_s, 0, {}}};
    const auto action = PlugAction::SyncAndEject;
    QCOMPARE(plannedPlugBehavior(action, true, problemRows(plan, true), false),
             PlugBehavior::SyncThenEject);
    QCOMPARE(plannedPlugBehavior(action, true, problemRows(plan, false), false),
             PlugBehavior::StayMounted);
    plan.problems.append({SyncProblemKind::NotEnoughDeviceSpace, {}, 0, {}});
    QCOMPARE(plannedPlugBehavior(action, true, problemRows(plan, true), false),
             PlugBehavior::StayMounted);
}

void LogicTest::ejectAfterSyncDecision() {
    // requested, cancelled, succeeded, current attachment
    QVERIFY(ejectsAfterSync(true, false, true, true));
    QVERIFY(!ejectsAfterSync(false, false, true, true));
    QVERIFY(!ejectsAfterSync(true, true, true, true));
    QVERIFY(!ejectsAfterSync(true, false, false, true));
    QVERIFY(!ejectsAfterSync(true, false, true, false));
}

void LogicTest::jobTransitions() {
    using enum JobState;
    QVERIFY(canTransition(Queued, Running));
    QVERIFY(canTransition(Queued, Cancelled));
    QVERIFY(!canTransition(Queued, Done));
    for (const auto terminal : {Done, Failed, Cancelled}) {
        QVERIFY(canTransition(Running, terminal));
        QVERIFY(!canTransition(terminal, Running));
        QVERIFY(!canTransition(terminal, terminal));
    }
    QCOMPARE(jobStateName(Failed), u"failed"_s);
}

void LogicTest::jobResultProperties() {
    int activities = 0;
    JobObject job(
        QDBusConnection(u"iput-unit-test-unconnected"_s), 1, u"sync"_s, noObject(),
        [&] { ++activities; }, nullptr);
    QSignalSpy finished(&job, &JobObject::Finished);
    QCOMPARE(job.property("State").toString(), u"queued"_s);
    job.start();
    job.update({u"track"_s, 1, 2});
    QCOMPARE(job.property("Progress").toDouble(), 0.5);
    job.finish({u"VerifyFailed"_s, u"bad cache"_s});
    QCOMPARE(job.property("State").toString(), u"failed"_s);
    QCOMPARE(job.property("ErrorCode").toString(), u"VerifyFailed"_s);
    QCOMPARE(job.property("Message").toString(), u"bad cache"_s);
    QCOMPARE(finished.size(), 1);
    job.Cancel();
    QCOMPARE(activities, 1);
    QVERIFY(!job.cancel->load());
    job.finish({});
    QCOMPARE(finished.size(), 1);
}

void LogicTest::deviceTransitions() {
    using S = DeviceState;
    using E = DeviceEvent;
    QCOMPARE(deviceTransition(S::Disconnected, E::Prepared), S::Disconnected);
    QCOMPARE(deviceTransition(S::Disconnected, E::Attach), S::Connected);
    QCOMPARE(deviceTransition(S::Connected, E::FirstConnect), S::FirstConnect);
    QCOMPARE(deviceTransition(S::FirstConnect, E::Prepared), S::Ready);
    QCOMPARE(deviceTransition(S::Ready, E::Sync), S::Syncing);
    QCOMPARE(deviceTransition(S::Syncing, E::Fail), S::Problem);
    QCOMPARE(deviceTransition(S::Syncing, E::Prepared), S::Ready);
    QCOMPARE(deviceTransition(S::Syncing, E::Safe), S::Syncing);
    QCOMPARE(deviceTransition(S::Ejecting, E::Safe), S::SafeToUnplug);
    QCOMPARE(deviceTransition(S::SafeToUnplug, E::Eject), S::Ejecting);
    QCOMPARE(deviceTransition(S::Ejecting, E::Detach), S::Disconnected);
    QCOMPARE(deviceTransition(S::Disconnected, E::PoweredOff), S::SafeToUnplug);
    QCOMPARE(deviceStateName(S::SafeToUnplug), u"safe-to-unplug"_s);
}

void LogicTest::mountBinding() {
    const auto guid = u"000A270001020304"_s;
    QVERIFY(sameMountedFilesystem(42, 42, guid, guid));
    QVERIFY(!sameMountedFilesystem(42, 43, guid, guid));
    QVERIFY(!sameMountedFilesystem(42, 0, guid, guid));
    QVERIFY(!sameMountedFilesystem(0, 0, guid, guid));
    QVERIFY(!sameMountedFilesystem(42, 42, guid, u"000A270001020305"_s));
    Disk disk;
    disk.guid = guid;
    auto other = disk;
    QVERIFY(disk.sameAttachment(other));
    other.guid = u"000A270001020305"_s;
    QVERIFY(!disk.sameAttachment(other));

    const auto id = mountId(u"/proc"_s);
    QVERIFY(id != 0);
    QCOMPARE(mountId(u"/proc/self"_s), 0u);
    const MountHandle mount(u"/proc"_s, id);
    QVERIFY(!mount.path().isEmpty());
    QCOMPARE(mountId(mount.path()), id);
    QVERIFY(MountHandle(u"/proc"_s, 0).path().isEmpty());
}

void LogicTest::activationError() {
    const auto guid = u"000A270001020304"_s;
    const auto error = QDBusMessage::createError(u"org.freedesktop.DBus.Error.ServiceUnknown"_s,
                                                 u"App not installed"_s);
    const auto warning = activationFailure(guid, error);
    QVERIFY(warning.contains(guid));
    QVERIFY(warning.contains(error.errorName()));
    QVERIFY(warning.contains(error.errorMessage()));
    QVERIFY(activationFailure(guid, {}).isEmpty());
}

void LogicTest::initialBackupVerification() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto mount = temp.filePath(u"device"_s);
    const auto control = u"iPod_Control/iTunes/"_s;
    QVERIFY(QDir().mkpath(QDir(mount).filePath(control)));
    const auto writeDb = [&](const QString &root, const QByteArray &bytes) {
        QFile file(QDir(root).filePath(control + u"iTunesDB"_s));
        return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
    };
    QVERIFY(writeDb(mount, "original"));
    const auto id = u"20261216T230701500-initial"_s;
    const auto backup = temp.filePath(id);
    QCOMPARE(createInitialBackup(mount, backup, "capture"), QString{});
    QString verified;
    BackupSizes sizes;
    const std::atomic_bool cancel{false};
    QVERIFY(!hasVerifiedInitialBackup(id, verified));
    QVERIFY(initialBackupGate(temp.path(), id, verified, sizes, true, cancel).ok());
    QVERIFY(hasVerifiedInitialBackup(id, verified));
    QVERIFY(writeDb(backup, "corrupt!")); // Same size, different digest.
    QVERIFY(initialBackupGate(temp.path(), id, verified, sizes, false, cancel).ok());
    QVERIFY(writeDb(backup, "smaller"));
    QCOMPARE(initialBackupGate(temp.path(), id, verified, sizes, false, cancel).code,
             u"NeedsInitialBackup"_s);
    QVERIFY(!hasVerifiedInitialBackup(id, verified));
    QVERIFY(writeDb(backup, "original"));
    QVERIFY(initialBackupGate(temp.path(), id, verified, sizes, true, cancel).ok());
    QVERIFY(QFile::remove(QDir(backup).filePath(control + u"iTunesDB"_s)));
    QCOMPARE(initialBackupGate(temp.path(), id, verified, sizes, false, cancel).code,
             u"NeedsInitialBackup"_s);
    QCOMPARE(initialBackupGate(temp.path(), {}, verified, sizes, false, cancel).code,
             u"NeedsInitialBackup"_s);
    const auto smallId = u"20261216T230701501-initial"_s;
    QCOMPARE(createSmallBackup(mount, temp.filePath(smallId)), QString{});
    QCOMPARE(initialBackupGate(temp.path(), smallId, verified, sizes, true, cancel).code,
             u"NeedsInitialBackup"_s);
    QVERIFY(!hasVerifiedInitialBackup(smallId, verified));
}

void LogicTest::libraryRemovalCanRetryAfterSettingsCommit() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const Paths paths{temp.path(), temp.path(), temp.path(), temp.path()};
    const auto folder = temp.filePath(u"offline-library"_s);
    const LibraryIndex index(paths.library());
    QVERIFY(index.scanFolder(folder, FolderKind::All));
    Settings settings(temp.filePath(u"settings.json"_s));
    QVERIFY(settings
                .save({{u"libraryFolders"_s,
                        QJsonArray{QJsonObject{{u"path"_s, folder},
                                               {u"videoKind"_s, u"music-videos"_s}}}}})
                .ok());
    QVERIFY(removeLibraryFolderSetting(settings, folder).ok());
    QVERIFY(settings.value.value(u"libraryFolders"_s).toArray().isEmpty());
    const auto revision = settings.revision;
    const auto savedIndex = temp.filePath(u"saved.db"_s);
    QVERIFY(QFile::rename(paths.library(), savedIndex));
    QVERIFY(QDir().mkdir(paths.library()));
    const std::atomic_bool cancel{false};
    QVERIFY(!reconcileLibraryFolderRemoval(paths, folder, cancel, {}).result.ok());
    QVERIFY(QDir().rmdir(paths.library()));
    QVERIFY(QFile::rename(savedIndex, paths.library()));
    QVERIFY(removeLibraryFolderSetting(settings, folder).ok());
    QCOMPARE(settings.revision, revision);
    const auto removed = reconcileLibraryFolderRemoval(paths, folder, cancel, {});
    QVERIFY(removed.result.ok());
    QVERIFY(removed.folders.isEmpty());
    QVERIFY(reconcileLibraryFolderRemoval(paths, folder, cancel, {}).result.ok());
}

void LogicTest::libraryFolderVisibleBeforeScan() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto music = temp.filePath(u"Music"_s);
    QVERIFY(QDir().mkpath(music));
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s,
                                 QDir(music).filePath(u"Test song.mp3"_s)},
                                error),
             error.constData());
    const Paths paths{temp.filePath(u"config"_s), temp.filePath(u"data"_s),
                      temp.filePath(u"cache"_s), temp.filePath(u"staging"_s)};
    Service service(paths, QDBusConnection::sessionBus());
    QSignalSpy changes(&service, &Service::LibraryChanged);
    QSignalSpy settingsChanged(&service, &Service::SettingsChanged);
    const auto path = service.AddLibraryFolder(music + u'/', u"music"_s);
    QVERIFY(path != noObject());
    QCOMPARE(settingsChanged.count(), 1);
    QCOMPARE(changes.count(), 1);
    const auto folders = service.ListLibrary(u"folders"_s, {});
    QCOMPARE(folders.size(), 1);
    QCOMPARE(folders.front().value(u"path"_s).toString(), music);
    QCOMPARE(folders.front().value(u"detail"_s).toString(), u"Scanning..."_s);
    QCOMPARE(folders.front().value(u"kindLabel"_s).toString(), u"Music"_s);
    Settings stored(paths.config + u"/settings.json"_s);
    QVERIFY(stored.load().ok());
    const auto config = stored.value.value(u"libraryFolders"_s).toArray().at(0).toObject();
    QCOMPARE(config.value(u"path"_s).toString(), music);
    QCOMPARE(configuredFolderKind(config), std::optional{FolderKind::Music});
    auto *job =
        qobject_cast<JobObject *>(QDBusConnection::sessionBus().objectRegisteredAt(path.path()));
    QVERIFY(job);
    QSignalSpy finished(job, &JobObject::Finished);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(finished.front().front().toString(), u"done"_s);
    QCOMPARE(job->property("ItemsDone").toUInt(), 1u);
    QCOMPARE(job->property("ItemsTotal").toUInt(), 1u);
    QCOMPARE(service.ListLibrary(u"songs"_s, {}).size(), 1);
    QCOMPARE(service.ListLibrary(u"folders"_s, {}).front().value(u"detail"_s).toString(),
             u"1 item"_s);
}

void LogicTest::libraryQueueRules() {
    using Kind = LibraryTaskKind;
    const auto folder = u"/music"_s;
    const LibraryTaskKey scanAll{Kind::Scan, {}}, scanFolder{Kind::Scan, folder},
        setFolder{Kind::SetFolder, folder}, removeFolder{Kind::RemoveFolder, folder},
        job{Kind::Job, {}};
    // Rescans join a queued rescan, even behind item jobs.
    QCOMPARE(libraryQueueDecision({scanAll, job}, scanAll, scanAll).join,
             std::optional<qsizetype>(0));
    QVERIFY(!libraryQueueDecision({}, scanAll, scanAll).join);
    QVERIFY(!libraryQueueDecision({scanAll, scanFolder}, {}, scanAll).join);
    // Kind changes collapse into the latest queued change of that folder.
    QCOMPARE(libraryQueueDecision({setFolder}, {}, setFolder).join, std::optional<qsizetype>(0));
    QVERIFY(!libraryQueueDecision({setFolder, removeFolder}, {}, setFolder).join);
    QVERIFY(!libraryQueueDecision({setFolder}, {}, {Kind::SetFolder, u"/other"_s}).join);
    QCOMPARE(libraryQueueDecision({setFolder}, {}, scanFolder).join, std::optional<qsizetype>(0));
    // A kind change stops a running scan of that folder only.
    QVERIFY(libraryQueueDecision({}, scanFolder, setFolder).cancelRunning);
    QVERIFY(libraryQueueDecision({}, setFolder, setFolder).cancelRunning);
    QVERIFY(!libraryQueueDecision({}, scanAll, setFolder).cancelRunning);
    QVERIFY(!libraryQueueDecision({}, job, setFolder).cancelRunning);
    QVERIFY(!libraryQueueDecision({job}, {}, job).join);
    QVERIFY(!libraryQueueDecision({removeFolder}, {}, removeFolder).join);
    // A folder list change touches every folder, so nothing queued before it absorbs later work.
    const LibraryTaskKey folders{Kind::FolderSettings, {}};
    QVERIFY(!libraryQueueDecision({setFolder, folders}, {}, setFolder).join);
    QVERIFY(!libraryQueueDecision({scanAll, folders}, {}, scanAll).join);
    QVERIFY(!libraryQueueDecision({folders}, {}, folders).join);
    QVERIFY(!libraryQueueDecision({}, scanFolder, folders).cancelRunning);

    const QJsonObject settings{
        {u"libraryFolders"_s,
         QJsonArray{QJsonObject{{u"path"_s, folder}, {u"kind"_s, u"music"_s}}}},
        {u"appIconStyle"_s, u"neon"_s}};
    QVERIFY(!patchChangesLibraryFolders(settings, uR"({"appIconStyle":"drawing"})"_s));
    QVERIFY(patchChangesLibraryFolders(settings, uR"({"libraryFolders":[]})"_s));
    QVERIFY(!patchChangesLibraryFolders(
        settings, uR"({"libraryFolders":[{"path":"/music","kind":"music"}]})"_s));
    QVERIFY(!patchChangesLibraryFolders(settings, u"[1]"_s));
    QHash<QString, QString> jobs{{u"/a.flac"_s, u"/job/1"_s}, {u"/gone.flac"_s, u"/job/1"_s}};
    const auto tagged =
        withProblemJobs({{{u"path"_s, u"/a.flac"_s}}, {{u"path"_s, u"/b.flac"_s}}}, jobs);
    QCOMPARE(tagged.at(0).value(u"job"_s).toString(), u"/job/1"_s);
    QVERIFY(!tagged.at(1).contains(u"job"_s));
    QCOMPARE(jobs.keys(), QList<QString>{u"/a.flac"_s});
    const auto cleared = patchedSettings(settings, uR"({"appIconStyle":null})"_s);
    QVERIFY(cleared && !cleared->contains(u"appIconStyle"_s));
    QCOMPARE(cleared->value(u"libraryFolders"_s), settings.value(u"libraryFolders"_s));
}

void LogicTest::libraryWorkQueuesDuringScan() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto music = temp.filePath(u"Music"_s);
    QVERIFY(QDir().mkpath(music));
    QByteArray error;
    // Without ffmpeg's own ID3 frames, the file is editable without losing metadata.
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s,
                                 u"-id3v2_version"_s, u"0"_s, QDir(music).filePath(u"Song.mp3"_s)},
                                error),
             error.constData());
    const Paths paths{temp.filePath(u"config"_s), temp.filePath(u"data"_s),
                      temp.filePath(u"cache"_s), temp.filePath(u"staging"_s)};
    QVERIFY(LibraryIndex(paths.library()).scanFolder(music, FolderKind::Music));
    const auto items = LibraryIndex(paths.library()).items();
    QVERIFY(items && items->size() == 1);
    QSemaphore continuation;
    std::atomic_bool hold{true}, enumerated{false};
    auto bus = QDBusConnection::sessionBus();
    qsizetype scans = 0;
    Service service(paths, bus, {.afterEnumeration = [&] {
                        if (!hold.exchange(false))
                            return;
                        enumerated = true;
                        continuation.acquire();
                    }});
    const auto resume = qScopeGuard([&] { continuation.release(); });
    countRootScans(service, bus, scans);
    const auto jobAt = [&](const QDBusObjectPath &path) {
        return qobject_cast<JobObject *>(bus.objectRegisteredAt(path.path()));
    };
    const auto storedKind = [&] {
        Settings stored(paths.config + u"/settings.json"_s);
        return stored.load().ok()
                   ? configuredFolderKind(
                         stored.value.value(u"libraryFolders"_s).toArray().at(0).toObject())
                   : std::nullopt;
    };

    const auto first = service.AddLibraryFolder(music, u"music"_s);
    QVERIFY(first != noObject());
    QTRY_VERIFY(enumerated.load());
    QList<QString> finished;
    const auto record = [&](const QDBusObjectPath &path, const QString &name) {
        auto *job = jobAt(path);
        QVERIFY(job);
        connect(job, &JobObject::Finished, this,
                [&finished, name](const QString &state) { finished.append(name + u'=' + state); });
    };
    record(first, u"scan"_s);

    // Three kind changes during the scan: none is refused, they collapse to one.
    const auto kinds = QStringList{u"music-videos"_s, u"music"_s, u"all"_s};
    QList<QDBusObjectPath> changes;
    for (const auto &kind : kinds)
        changes.append(service.AddLibraryFolder(music, kind));
    QVERIFY(changes.front() != noObject());
    QVERIFY(changes.front() != first);
    QCOMPARE(changes.count(changes.front()), 3);
    QCOMPARE(jobAt(changes.front())->property("State").toString(), u"queued"_s);
    QCOMPARE(storedKind(), std::optional{FolderKind::Music});
    record(changes.front(), u"kind"_s);

    // A rescan requested twice while queued is one job.
    const auto rescan = service.RescanLibrary();
    QVERIFY(rescan != noObject());
    QCOMPARE(service.RescanLibrary(), rescan);
    record(rescan, u"rescan"_s);

    // Edit waits for the work queued before it.
    const auto edit = service.EditLibraryItem(items->front().id, {{u"title"_s, u"Renamed"_s}});
    QVERIFY(edit != noObject());
    QCOMPARE(jobAt(edit)->property("State").toString(), u"queued"_s);
    record(edit, u"edit"_s);

    continuation.release();
    QTRY_COMPARE(finished.size(), 4);
    QCOMPARE(finished, (QList<QString>{u"scan=cancelled"_s, u"kind=done"_s, u"rescan=done"_s,
                                       u"edit=done"_s}));
    QCOMPARE(scans, 3);
    QCOMPARE(storedKind(), std::optional{FolderKind::All});
    QCOMPARE(service.ListLibrary(u"folders"_s, {}).size(), 1);
    QCOMPARE(service.ListLibrary(u"songs"_s, {}).front().value(u"title"_s).toString(),
             u"Renamed"_s);
}

void LogicTest::cliKindChangeWaitsForScan() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto music = temp.filePath(u"Music"_s);
    QVERIFY(QDir().mkpath(music));
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s,
                                 QDir(music).filePath(u"Song.mp3"_s)},
                                error),
             error.constData());
    const Paths paths{temp.filePath(u"config"_s), temp.filePath(u"data"_s),
                      temp.filePath(u"cache"_s), temp.filePath(u"staging"_s)};
    QVERIFY(LibraryIndex(paths.library()).scanFolder(music, FolderKind::Music));
    QVERIFY(Settings(paths.config + u"/settings.json"_s)
                .save({{u"libraryFolders"_s,
                        QJsonArray{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"music"_s}}}}})
                .ok());
    QSemaphore continuation;
    std::atomic_bool hold{true}, enumerated{false};
    auto bus = QDBusConnection::sessionBus();
    qsizetype scans = 0;
    Service service(paths, bus, {.afterEnumeration = [&] {
                        if (!hold.exchange(false))
                            return;
                        enumerated = true;
                        continuation.acquire();
                    }});
    const auto resume = qScopeGuard([&] { continuation.release(); });
    countRootScans(service, bus, scans);
    QVERIFY(service.start());
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    QCOMPARE(waitForOwnLibrary(bus).type(), QDBusMessage::ReplyMessage);
    QVERIFY(service.RescanLibrary() != noObject());
    QTRY_VERIFY(enumerated.load());
    const auto before = scans;

    QProcess unknown;
    unknown.start(QStringLiteral(IPUT_CLI_BINARY),
                  {u"folders"_s, u"kind"_s, temp.filePath(u"Elsewhere"_s), u"all"_s});
    QSignalSpy refused(&unknown, &QProcess::finished);
    QVERIFY(refused.wait(60000));
    QCOMPARE(unknown.exitCode(), 1);
    QVERIFY(unknown.readAllStandardError().contains("Not a library folder"));
    QCOMPARE(scans, before);

    QProcess cli;
    cli.setProcessChannelMode(QProcess::MergedChannels);
    cli.start(QStringLiteral(IPUT_CLI_BINARY), {u"folders"_s, u"kind"_s, music, u"all"_s});
    QVERIFY(cli.waitForStarted());
    // The change is queued behind the held scan; the CLI keeps waiting on it.
    QTRY_COMPARE(scans, before + 1);
    QCOMPARE(cli.state(), QProcess::Running);
    QSignalSpy exited(&cli, &QProcess::finished);
    continuation.release();
    QVERIFY(exited.wait(60000));
    QVERIFY2(cli.exitStatus() == QProcess::NormalExit && cli.exitCode() == 0,
             cli.readAll().constData());
    Settings stored(paths.config + u"/settings.json"_s);
    QVERIFY(stored.load().ok());
    QCOMPARE(
        configuredFolderKind(stored.value.value(u"libraryFolders"_s).toArray().at(0).toObject()),
        std::optional{FolderKind::All});
}

void LogicTest::folderSettingsQueueDuringScan() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto music = temp.filePath(u"Music"_s), more = temp.filePath(u"More"_s);
    for (const auto &folder : {music, more}) {
        QVERIFY(QDir().mkpath(folder));
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s,
                                     QDir(folder).filePath(u"Song.mp3"_s)},
                                    error),
                 error.constData());
    }
    const Paths paths{temp.filePath(u"config"_s), temp.filePath(u"data"_s),
                      temp.filePath(u"cache"_s), temp.filePath(u"staging"_s)};
    QVERIFY(LibraryIndex(paths.library()).scanFolder(music, FolderKind::Music));
    const QJsonObject first{{u"path"_s, music}, {u"kind"_s, u"music"_s}};
    QVERIFY(Settings(paths.config + u"/settings.json"_s)
                .save({{u"libraryFolders"_s, QJsonArray{first}}})
                .ok());
    QSemaphore continuation;
    std::atomic_bool hold{true}, enumerated{false};
    auto bus = QDBusConnection::sessionBus();
    Service service(paths, bus, {.afterEnumeration = [&] {
                        if (!hold.exchange(false))
                            return;
                        enumerated = true;
                        continuation.acquire();
                    }});
    const auto resume = qScopeGuard([&] { continuation.release(); });
    QVERIFY(service.start());
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    QCOMPARE(waitForOwnLibrary(bus).type(), QDBusMessage::ReplyMessage);
    const auto rescan = service.RescanLibrary();
    QVERIFY(rescan != noObject());
    QTRY_VERIFY(enumerated.load());
    const auto storedFolders = [&] {
        Settings stored(paths.config + u"/settings.json"_s);
        return stored.load().ok() ? stored.value.value(u"libraryFolders"_s).toArray()
                                  : QJsonArray{};
    };

    const auto name = u"folder-settings-client"_s;
    auto client = QDBusConnection::connectToBus(QDBusConnection::SessionBus, name);
    const auto disconnect = qScopeGuard([&] { QDBusConnection::disconnectFromBus(name); });
    const auto call = [&](const QString &method, const QVariantList &arguments = {}) {
        auto message = QDBusMessage::createMethodCall(bus.baseService(), QString(iput::dbus::Root),
                                                      QString(iput::dbus::RootInterface), method);
        message.setArguments(arguments);
        return client.asyncCall(message);
    };
    QString revision;
    service.GetSettings(revision);
    const QJsonObject added{{u"path"_s, more}, {u"kind"_s, u"all"_s}};
    const auto patch = QString::fromUtf8(
        QJsonDocument(QJsonObject{{u"libraryFolders"_s, QJsonArray{first, added}}})
            .toJson(QJsonDocument::Compact));
    QDBusPendingCallWatcher update(call(u"UpdateSettings"_s, {revision, patch}));
    // The bus delivers one client's calls in order: once this answers, the update was received.
    const auto settled = call(u"GetSettings"_s);
    QTRY_VERIFY(settled.isFinished());
    QVERIFY(!settled.isError());
    QVERIFY(!update.isFinished());
    QCOMPARE(storedFolders().size(), 1);

    continuation.release();
    QTRY_VERIFY(update.isFinished());
    QVERIFY2(!update.isError(), qPrintable(update.error().message()));
    QVERIFY(!update.reply().arguments().value(0).toString().isEmpty());
    QCOMPARE(storedFolders(), (QJsonArray{first, added}));
    auto *scan = qobject_cast<JobObject *>(bus.objectRegisteredAt(rescan.path()));
    QVERIFY(scan);
    QCOMPARE(scan->property("State").toString(), u"done"_s);
    QTRY_COMPARE(service.ListLibrary(u"songs"_s, {}).size(), 2);
}

void LogicTest::problemRowsRecordTheirJob() {
    const QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const Paths paths{temp.filePath(u"config"_s), temp.filePath(u"data"_s),
                      temp.filePath(u"cache"_s), temp.filePath(u"staging"_s)};
    Service service(paths, QDBusConnection::sessionBus());
    QMap<QString, QString> skippedBy; // Skipped file -> the scan job that added its folder.
    for (const auto &name : {u"First"_s, u"Second"_s}) {
        const auto folder = temp.filePath(name);
        QVERIFY(QDir().mkpath(folder));
        QByteArray error;
        QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s,
                                     QDir(folder).filePath(u"Song.mp3"_s)},
                                    error),
                 error.constData());
        // FLAC is not supported, so each scan skips its folder's own file.
        const auto skipped = QDir(folder).filePath(name + u".flac"_s);
        QFile file(skipped);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const auto job = service.AddLibraryFolder(folder, u"music"_s);
        QVERIFY(job != noObject());
        auto *object =
            qobject_cast<JobObject *>(QDBusConnection::sessionBus().objectRegisteredAt(job.path()));
        QVERIFY(object);
        QTRY_COMPARE(object->property("State").toString(), u"done"_s);
        QCOMPARE(object->property("SkippedCount").toUInt(), 1u);
        skippedBy.insert(skipped, job.path());
    }
    const auto rows = service.interfaces()
                          .value(QString::fromLatin1(iput::dbus::RootInterface))
                          .value(u"LibraryProblems"_s)
                          .value<Rows>();
    QMap<QString, QString> tagged;
    for (const auto &row : rows)
        tagged.insert(row.value(u"path"_s).toString(), row.value(u"job"_s).toString());
    QCOMPARE(tagged, skippedBy);
}

void LogicTest::reconcilesLibraryBeforeFirstSnapshot() {
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto music = dir.filePath(u"Music"_s);
    const auto staging = music + u"/iPut"_s;
    const auto removed = dir.filePath(u"removed"_s);
    QVERIFY(QDir().mkpath(staging));
    QVERIFY(QDir().mkpath(removed));
    QByteArray error;
    const auto original = music + u"/Original.mp3"_s;
    QVERIFY2(
        iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s, original}, error),
        error.constData());
    QVERIFY(QFile::copy(original, staging + u"/Staged.mp3"_s));
    const auto obsolete = removed + u"/Removed.mp3"_s;
    QVERIFY(QFile::copy(original, obsolete));
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      staging};
    QVERIFY(LibraryIndex(paths.library()).scanFolder(removed, FolderKind::Music));
    QVERIFY(Settings(paths.config + u"/settings.json"_s)
                .save({{u"libraryFolders"_s,
                        QJsonArray{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"music"_s}}}}})
                .ok());
    auto bus = QDBusConnection::sessionBus();
    qsizetype rootScans = 0;
    Service service(paths, bus);
    QList<Rows> snapshots;
    connect(&service, &Service::LibraryChanged, &service,
            [&] { snapshots.append(service.ListLibrary(u"songs"_s, {})); });
    countRootScans(service, bus, rootScans);
    QVERIFY(service.start());
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    QCOMPARE(waitForOwnLibrary(bus).type(), QDBusMessage::ReplyMessage);
    QTRY_COMPARE(service.ListLibrary(u"songs"_s, {}).size(), 1);
    QCOMPARE(rootScans, 1);
    QVERIFY(!snapshots.isEmpty());
    QVERIFY(snapshots.first().isEmpty());
    QCOMPARE(snapshots.last().size(), 1);
    QCOMPARE(snapshots.last().first().value(u"title"_s).toString(), u"Original"_s);
    const auto index = LibraryIndex(paths.library(), {}, {}, true).snapshot();
    QVERIFY(index);
    QVERIFY(!resolveStageSelection(*index, {obsolete}, true));
    QVERIFY(QFile::exists(obsolete));
    QCOMPARE(service.AddLibraryFolder(staging, u"all"_s), noObject());
    QCOMPARE(service.AddLibraryFolder(staging + u"/nested"_s, u"all"_s), noObject());
}

void LogicTest::saveSurvivesConcurrentScan_data() {
    QTest::addColumn<bool>("rejectIndex");
    QTest::newRow("generation kept") << false;
    QTest::newRow("file kept on index failure") << true;
}

void LogicTest::saveSurvivesConcurrentScan() {
    QFETCH(bool, rejectIndex);
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto library = dir.filePath(u"library"_s);
    const auto staging = dir.filePath(u"stage"_s);
    QVERIFY(QDir().mkpath(library));
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      staging};
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(StagingFolder(staging).initialize({guid, {}, {}}));
    QVERIFY(QDir(staging).mkpath(u"Music"_s));
    const auto track = u"Music/Track.mp3"_s;
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s,
                                 QDir(staging).filePath(track)},
                                error),
             error.constData());
    QVERIFY(Settings(paths.deviceSettings(guid)).save({{u"name"_s, u"Test iPod"_s}}).ok());
    QVERIFY(Settings(paths.deviceState(guid)).save({{u"StagingPath"_s, staging}}).ok());
    QVERIFY(Settings(paths.config + u"/settings.json"_s)
                .save({{u"libraryFolders"_s,
                        QJsonArray{QJsonObject{{u"path"_s, library}, {u"kind"_s, u"music"_s}}}}})
                .ok());
    QVERIFY(LibraryIndex(paths.library(), {}, {}, false, {staging})
                .scanFolder(library, FolderKind::Music));
    QSemaphore continuation;
    std::atomic_bool enumerated{false};
    auto bus = QDBusConnection::sessionBus();
    Service service(paths, bus,
                    {.probe = rejectIndex ? std::function<ProbeResult(const QString &)>(
                                                [](const QString &) { return ProbeResult{}; })
                                          : std::function<ProbeResult(const QString &)>{},
                     .afterEnumeration = [&] {
                         enumerated = true;
                         continuation.acquire();
                     }});
    const auto resume = qScopeGuard([&] { continuation.release(); });
    QVERIFY(service.start());
    const auto unregister =
        qScopeGuard([&] { bus.unregisterService(QString::fromLatin1(iput::dbus::Service)); });
    auto *device = qobject_cast<DeviceObject *>(
        bus.objectRegisteredAt(QString::fromLatin1(iput::dbus::Devices) + guid));
    QVERIFY(device);
    // Startup loads staging after discovery settles. An idle ActiveJob alone can
    // also mean the initial refresh has not started yet.
    const auto client =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"save-startup-client"_s);
    const auto disconnect =
        qScopeGuard([] { QDBusConnection::disconnectFromBus(u"save-startup-client"_s); });
    QCOMPARE(iput::test::waitForLibrary(client, bus.baseService()).type(),
             QDBusMessage::ReplyMessage);
    QCOMPARE(iput::test::waitForStaging(client, bus.baseService(), device->path().path()).type(),
             QDBusMessage::ReplyMessage);
    QTRY_COMPARE(device->property("ActiveJob").value<QDBusObjectPath>(), noObject());
    const auto scan = service.RescanLibrary();
    QVERIFY(scan != noObject());
    QTRY_VERIFY(enumerated.load());
    const auto save = device->SaveToLibrary({track}, library);
    auto *job = qobject_cast<JobObject *>(bus.objectRegisteredAt(save.path()));
    QVERIFY(job);
    QCOMPARE(job->property("Kind").toString(), u"save-to-library"_s);
    QCOMPARE(job->property("Device").value<QDBusObjectPath>(), device->path());
    QTRY_COMPARE(job->property("State").toString(), u"done"_s);
    const auto indexed = LibraryIndex(paths.library(), {}, {}, true, {staging}).items();
    QVERIFY(indexed && indexed->size() == (rejectIndex ? 0 : 1));
    QDirIterator files(library, {u"*.mp3"_s}, QDir::Files, QDirIterator::Subdirectories);
    QVERIFY(files.hasNext());
    const auto published = files.next();
    QVERIFY(!files.hasNext());
    if (rejectIndex) {
        const auto message = job->property("Message").toString();
        QVERIFY(message.contains(published));
        QVERIFY(message.contains(u"next rescan"_s));
    }
    continuation.release();
    auto *scanJob = qobject_cast<JobObject *>(bus.objectRegisteredAt(scan.path()));
    QVERIFY(scanJob);
    QCOMPARE(scanJob->property("Kind").toString(), u"scan"_s);
    QCOMPARE(scanJob->property("Device").value<QDBusObjectPath>(), noObject());
    QTRY_COMPARE(scanJob->property("State").toString(), u"done"_s);
    QVERIFY(QFile::exists(published));
    QCOMPARE(service.ListLibrary(u"songs"_s, {}).size(), rejectIndex ? 0 : 1);
}

void LogicTest::snapshotBrowseWhileWorkersBlocked() {
    const auto bus = QDBusConnection::sessionBus();
    QVERIFY(bus.isConnected());
    const QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Paths paths{dir.filePath(u"config"_s), dir.filePath(u"data"_s), dir.filePath(u"cache"_s),
                      dir.filePath(u"staging"_s)};
    const auto music = dir.filePath(u"source"_s);
    QVERIFY(QDir().mkpath(music));
    QByteArray error;
    QVERIFY2(iput::test::ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=0.2"_s,
                                 QDir(music).filePath(u"Track.mp3"_s)},
                                error),
             error.constData());
    QVERIFY(LibraryIndex(paths.library(), {}, {}, false, {paths.staging})
                .scanFolder(music, FolderKind::Music));
    const auto guid = u"000A27000000F00D"_s;
    QVERIFY(Settings(paths.deviceSettings(guid)).save({{u"name"_s, u"Test iPod"_s}}).ok());
    QVERIFY(Settings(paths.config + u"/settings.json"_s)
                .save({{u"libraryFolders"_s,
                        QJsonArray{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"music"_s}}}}})
                .ok());

    QSemaphore indexRelease, availabilityRelease;
    std::atomic_bool onBus{false}, holdIndex{true}, holdAvailability{false}, rejectSnapshot{false};
    std::atomic_int indexVisits{0}, availabilityVisits{0};
    const auto busThread = QThread::currentThread();
    Service service(paths, bus,
                    {.available =
                         [&](const QString &, const QString &) {
                             if (QThread::currentThread() == busThread)
                                 onBus.store(true);
                             else if (holdAvailability.exchange(false)) {
                                 ++availabilityVisits;
                                 availabilityRelease.acquire();
                             }
                             return true;
                         },
                     .beginSnapshot =
                         [&](QString *message) {
                             if (QThread::currentThread() == busThread)
                                 onBus.store(true);
                             else if (holdIndex.exchange(false)) {
                                 ++indexVisits;
                                 indexRelease.acquire();
                             }
                             if (!rejectSnapshot.load())
                                 return true;
                             *message = u"Injected index read failure"_s;
                             return false;
                         }});
    const auto release = qScopeGuard([&] {
        indexRelease.release();
        availabilityRelease.release();
    });
    QVERIFY(service.start());
    const auto first =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"snapshot-first"_s);
    const auto second =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"snapshot-second"_s);
    const auto disconnect = qScopeGuard([] {
        QDBusConnection::disconnectFromBus(u"snapshot-first"_s);
        QDBusConnection::disconnectFromBus(u"snapshot-second"_s);
    });
    const auto root = QString(iput::dbus::Root);
    const auto device = root + u"/devices/"_s + guid;
    const auto browse = u"BrowseLibrary"_s;
    const auto rootIf = QString(iput::dbus::RootInterface);
    const auto deviceIf = QString(iput::dbus::DeviceInterface);
    const auto props = u"org.freedesktop.DBus.Properties"_s;
    const auto call = [&](const QDBusConnection &client, const QString &path, const QString &iface,
                          const QString &method, const QVariantList &args = {}) {
        auto message = QDBusMessage::createMethodCall(bus.baseService(), path, iface, method);
        message.setArguments(args);
        return client.asyncCall(message);
    };
    QTRY_COMPARE(indexVisits.load(), 1);
    QDBusPendingCallWatcher early(call(second, root, rootIf, browse, {u"songs"_s, QVariantMap{}}));
    QTRY_VERIFY(early.isFinished());
    QCOMPARE(early.reply().errorName(), QString(iput::dbus::NotReady));
    QCOMPARE(early.reply().errorMessage(), u"The library is still loading"_s);
    indexRelease.release();
    QTRY_COMPARE(service.ListLibrary(u"songs"_s, {}).size(), 1);

    // The readiness browse itself can start the worker. Arm the hold first.
    holdAvailability.store(true);
    const QVariantList page{u"songs"_s, QVariantMap{{u"limit"_s, 1u}}};
    const auto trigger = iput::test::waitForLibrary(first, bus.baseService(), u"songs"_s);
    QCOMPARE(trigger.type(), QDBusMessage::ReplyMessage);
    QTRY_COMPARE(availabilityVisits.load(), 1);
    const auto oldRows = qdbus_cast<Rows>(trigger.arguments().first());
    QCOMPARE(oldRows.size(), 1);
    holdIndex.store(true);
    QDBusPendingCallWatcher stage(call(first, device, deviceIf, u"Stage"_s,
                                       {QStringList{oldRows.first().value(u"id"_s).toString()}}));
    QTRY_VERIFY(stage.isFinished());
    QVERIFY2(!stage.isError(), qPrintable(stage.error().message()));
    QTRY_COMPARE(indexVisits.load(), 2);
    const auto jobPath = qvariant_cast<QDBusObjectPath>(stage.reply().arguments().first()).path();
    auto *job = qobject_cast<JobObject *>(bus.objectRegisteredAt(jobPath));
    QVERIFY(job);
    QCOMPARE(job->property("Kind").toString(), u"stage"_s);
    QCOMPARE(job->property("Device").value<QDBusObjectPath>(), QDBusObjectPath(device));
    QDBusPendingCallWatcher rootProperties(call(second, root, props, u"GetAll"_s, {rootIf}));
    QDBusPendingCallWatcher deviceProperties(call(second, device, props, u"GetAll"_s, {deviceIf}));
    QDBusPendingCallWatcher cached(call(second, root, rootIf, browse, page));
    QDBusPendingCallWatcher cancel(call(second, jobPath, iput::dbus::JobInterface, u"Cancel"_s));
    for (const auto watcher : {&rootProperties, &deviceProperties, &cached, &cancel}) {
        QTRY_VERIFY(watcher->isFinished());
        QVERIFY2(!watcher->isError(), qPrintable(watcher->error().message()));
    }
    QCOMPARE(qdbus_cast<Rows>(cached.reply().arguments().first()), oldRows);
    QVERIFY(job->cancel->load());
    QVERIFY(!onBus.load());
    indexRelease.release();
    availabilityRelease.release();
    QTRY_COMPARE(job->property("State").toString(), u"cancelled"_s);

    holdIndex.store(true);
    rejectSnapshot.store(true);
    const auto scanPath = service.RescanLibrary();
    QVERIFY(scanPath != noObject());
    auto *scan = qobject_cast<JobObject *>(bus.objectRegisteredAt(scanPath.path()));
    QVERIFY(scan);
    QCOMPARE(scan->property("Kind").toString(), u"scan"_s);
    QCOMPARE(scan->property("Device").value<QDBusObjectPath>(), noObject());
    QTRY_COMPARE(indexVisits.load(), 3);
    QDBusPendingCallWatcher duringFailure(call(second, root, rootIf, browse, page));
    QTRY_VERIFY(duringFailure.isFinished());
    QVERIFY2(!duringFailure.isError(), qPrintable(duringFailure.error().message()));
    QCOMPARE(qdbus_cast<Rows>(duringFailure.reply().arguments().first()), oldRows);
    indexRelease.release();
    QTRY_COMPARE(scan->property("State").toString(), u"failed"_s);
    QCOMPARE(scan->property("Message").toString(), u"Injected index read failure"_s);
}

void LogicTest::idle() {
    using D = IdleDecision;
    QCOMPARE(idleDecision(false, false, false, false, false, false), D::Grace);
    QCOMPARE(idleDecision(false, false, false, false, true, false), D::Confirm);
    QCOMPARE(idleDecision(false, false, false, false, true, true), D::Exit);
    QCOMPARE(idleDecision(false, false, false, true, true, false), D::Wait);
    QCOMPARE(idleDecision(true, false, false, false, true, true), D::Wait);
    QCOMPARE(idleDecision(false, false, true, false, true, true), D::Wait);

    const QDBusConnection bus(u"iput-unit-test-unconnected"_s);
    const QList<Result> outcomes{{}, {u"Failed"_s, {}}, {u"Cancelled"_s, {}}};
    for (const auto &outcome : outcomes) {
        JobObject job(bus, 1, u"scan"_s, noObject(), [] {}, nullptr);
        QCOMPARE(idleDecision(false, job.running(), false, false, true, true), D::Wait);
        job.start();
        QCOMPARE(idleDecision(false, job.running(), false, false, true, true), D::Wait);
        job.finish(outcome);
        // The job object still exists, but its terminal state no longer blocks idle exit.
        QCOMPARE(idleDecision(false, job.running(), false, false, false, false), D::Grace);
        QCOMPARE(idleDecision(false, job.running(), false, false, true, true), D::Exit);
    }
}

void LogicTest::views() {
    QVERIFY(validView(u"folders"_s, true));
    QVERIFY(!validView(u"folders"_s, false));
    QVERIFY(!validQuery({{u"offset"_s, -1}}));
    QVERIFY(!validQuery({{u"bogus"_s, true}}));
    const QVariantMap query{{u"limit"_s, 1u}, {u"offset"_s, 1u}, {u"parent"_s, u"playlist"_s}};
    QVERIFY(validQuery(query));
    const Rows tracks{{{u"id"_s, u"one"_s},
                       {u"kind"_s, u"song"_s},
                       {u"artist"_s, u"Band"_s},
                       {u"album"_s, u"Record"_s},
                       {u"albumArtist"_s, u"Band"_s}},
                      {{u"id"_s, u"two"_s},
                       {u"kind"_s, u"song"_s},
                       {u"artist"_s, u"Band"_s},
                       {u"album"_s, u"Record"_s},
                       {u"albumArtist"_s, u"Band"_s}}};
    const Rows playlists{
        {{u"id"_s, u"playlist"_s}, {u"itemIds"_s, QStringList{u"two"_s, u"one"_s}}}};
    const auto page = itemView(tracks, playlists, {}, u"songs"_s, query);
    QCOMPARE(page.size(), 1);
    QCOMPARE(page.first().value(u"id"_s).toString(), u"one"_s);
    const auto albums = itemView(tracks, {}, {}, u"albums"_s, {{u"parent"_s, u"Band"_s}});
    QCOMPARE(albums.size(), 1);
    QCOMPARE(albums.first().value(u"count"_s).toUInt(), 2u);
    const auto album = albums.first().value(u"id"_s);
    QCOMPARE(itemView(tracks, {}, {}, u"songs"_s, {{u"parent"_s, album}}), tracks);
}

void LogicTest::mixedMembers() {
    const auto folder = u"/media/library"_s;
    TrackTags tags;
    tags.artists = tags.albumArtists = {u"Band"_s};
    tags.album = u"Record"_s;
    auto song = trackRow(u"Music/song.mp3"_s, tags, 12, 1000);
    song.insert(u"folder"_s, folder);
    song.insert(u"state"_s, u"copying"_s);
    tags.kind = MediaKind::MusicVideo;
    auto video = trackRow(u"Music Videos/clip.m4v"_s, tags, 13, 2000);
    video.insert(u"folder"_s, folder);
    const auto songId = song.value(u"id"_s).toString();
    const auto videoId = video.value(u"id"_s).toString();
    const auto listId = u"Playlists/Mixed.m3u8"_s;
    const Rows tracks{song, video};
    const Rows lists{{{u"id"_s, listId},
                      {u"kind"_s, u"playlist"_s},
                      {u"state"_s, u"none"_s},
                      {u"itemIds"_s, QStringList{videoId, songId, videoId}}}};
    const auto view = u"members"_s;
    const QVariantMap parent{{u"parent"_s, listId}};
    QVERIFY(validItemRequest(view, parent, false, true));
    QVERIFY(validItemRequest(view, parent, true, true));
    QVERIFY(!validItemRequest(view, parent, true, false));
    QVERIFY(!validItemRequest(view, {}, true, true));
    QVERIFY(!validItemRequest(view, {{u"parent"_s, QString{}}}, false, true));
    const auto rows = itemView(tracks, lists, {}, view, parent);
    QCOMPARE(rows.size(), 3);
    QCOMPARE(rows.at(0).value(u"id"_s).toString(), videoId);
    QCOMPARE(rows.at(1).value(u"id"_s).toString(), songId);
    QCOMPARE(rows.at(2), rows.at(0));
    QCOMPARE(itemView(tracks, lists, {}, view,
                      {{u"parent"_s, listId}, {u"offset"_s, 1u}, {u"limit"_s, 1u}}),
             Rows{rows.at(1)});
    const QVariantMap folderQuery{{u"parent"_s, folder}};
    const auto albums = itemView(tracks, lists, {}, u"albums"_s, folderQuery);
    QCOMPARE(albums.size(), 1);
    QCOMPARE(albums.first().value(u"memberIds"_s).toStringList(), (QStringList{songId, videoId}));
    QCOMPARE(albums.first().value(u"state"_s).toString(), u"copying"_s);
    QCOMPARE(albums.first().value(u"durationMs"_s).toULongLong(), 3000ULL);
    QCOMPARE(albums.first().value(u"sizeBytes"_s).toULongLong(), 25ULL);
    QCOMPARE(itemView(tracks, lists, {}, u"artists"_s, folderQuery).size(), 1);
    QCOMPARE(itemView(tracks, lists, {}, view, folderQuery, true).size(), 2);
    QCOMPARE(itemView(tracks, lists, {}, view, {{u"parent"_s, tags.artist()}}).size(), 2);
    QCOMPARE(
        itemView(tracks, lists, {}, view, {{u"parent"_s, albums.first().value(u"id"_s)}}).size(),
        2);
    const auto stagingLists = itemView(tracks, lists, {}, u"playlists"_s, {});
    QCOMPARE(stagingLists.first().value(u"memberIds"_s).toStringList(), QStringList{listId});
    QCOMPARE(stagingLists.first().value(u"state"_s).toString(), u"copying"_s);
}

void LogicTest::typedScope() {
    const auto music = u"/Music"_s;
    const auto other = u"/Music-other"_s;
    const auto albumId = u"[\"Band\",\"Shared\"]"_s;
    const auto band = u"Band"_s;
    const auto track = [&](const QString &id, const QString &folder, const QString &artist) {
        TrackTags tags;
        tags.artists = singleCredit(artist);
        tags.albumArtists = singleCredit(band);
        tags.album = u"Shared"_s;
        auto row = trackRow(id, tags, 12, 1000);
        row.insert(u"folder"_s, folder);
        return row;
    };
    const auto first = u"first"_s, second = u"second"_s, outside = u"outside"_s;
    Rows tracks{track(first, music, band), track(second, music, u"Guest"_s),
                track(outside, other, band)};
    const Rows folders{{{u"id"_s, music}}, {{u"id"_s, other}}};
    const auto playlist = [](const QString &id, const QString &folder, const QStringList &ids) {
        return QVariantMap{{u"id"_s, id},           {u"kind"_s, u"playlist"_s},
                           {u"state"_s, u"none"_s}, {u"folder"_s, folder},
                           {u"itemIds"_s, ids},     {u"stageMembers"_s, ids}};
    };
    const auto local = u"local"_s;
    const Rows lists{playlist(albumId, music, {second, outside, first, second}),
                     playlist(local, music, {first, first}), playlist(band, other, {first})};
    const auto scope = [&](const QString &kind, const QString &id) {
        return QVariantMap{{u"folder"_s, music}, {u"groupKind"_s, kind}, {u"groupId"_s, id}};
    };
    const auto members = u"members"_s, albums = u"albums"_s, playlists = u"playlists"_s;
    const QVariantMap folder{{u"folder"_s, music}};
    const auto browse = [&](const QString &view, const QVariantMap &query) {
        return itemView(tracks, lists, folders, view, query, true);
    };
    const auto aggregate = browse(albums, folder);
    QCOMPARE(aggregate.size(), 1);
    QCOMPARE(aggregate.first().value(u"id"_s).toString(), albumId);
    QCOMPARE(aggregate.first().value(u"count"_s).toUInt(), 2u);
    QCOMPARE(aggregate.first().value(u"stageIds"_s).toStringList(), (QStringList{first, second}));
    const auto landing = browse(members, folder);
    QCOMPARE(landing.size(), 2);
    QCOMPARE(browse(members, scope(u"album"_s, albumId)), landing);
    QCOMPARE(browse(members, scope(u"artist"_s, band)), Rows{landing.first()});
    QCOMPARE(browse(members, scope(u"playlist"_s, albumId)),
             (Rows{landing.last(), landing.first(), landing.last()}));
    auto page = scope(u"playlist"_s, albumId);
    page.insert(u"offset"_s, 1u);
    page.insert(u"limit"_s, 1u);
    QCOMPARE(browse(members, page), Rows{landing.first()});
    QVERIFY(browse(members, scope(u"playlist"_s, band)).isEmpty());
    QVERIFY(browse(members, scope(u"album"_s, u"unknown"_s)).isEmpty());
    QVERIFY(browse(albums, {{u"folder"_s, u"/Musi"_s}}).isEmpty());
    QVERIFY(itemView(tracks, lists, {}, albums, folder, true).isEmpty());
    const auto rows = browse(playlists, folder);
    QCOMPARE(rows.size(), 2);
    const auto partial = presentRow(rows.first(), RowSurface::Library);
    QCOMPARE(partial.value(u"id"_s).toString(), albumId);
    QCOMPARE(partial.value(u"count"_s).toUInt(), 3u);
    QCOMPARE(partial.value(u"sizeBytes"_s).toULongLong(), 36ULL);
    QCOMPARE(partial.value(u"durationMs"_s).toULongLong(), 3000ULL);
    QVERIFY(!partial.value(u"add"_s).toBool());
    QVERIFY(!partial.contains(u"stageIds"_s));
    const auto complete = presentRow(rows.last(), RowSurface::Library);
    QCOMPARE(complete.value(u"count"_s).toUInt(), 2u);
    QVERIFY(complete.value(u"add"_s).toBool());
    QCOMPARE(complete.value(u"stageIds"_s).toStringList(), QStringList{local});
    QVERIFY(
        presentRow(browse(playlists, {}).first(), RowSurface::Library).value(u"add"_s).toBool());
    const auto legacy = browse(members, {{u"parent"_s, albumId}});
    QCOMPARE(legacy.size(), 4);
    QCOMPARE(legacy.at(1).value(u"id"_s).toString(), outside);
    tracks[0].insert(u"available"_s, false);
    tracks[0].insert(u"state"_s, u"offline"_s);
    const auto offline = browse(albums, folder).first();
    QCOMPARE(offline.value(u"state"_s).toString(), u"offline"_s);
    QVERIFY(!offline.contains(u"stageIds"_s));
}

void LogicTest::contentTypeScope() {
    const auto folder = u"/Mixed"_s;
    const auto song = u"song"_s, video = u"clip"_s, outside = u"outside"_s;
    const auto band = u"Band"_s, mixed = u"Mixed playlist"_s;
    const auto key = u"contentType"_s, artists = u"artists"_s, members = u"members"_s;
    const auto track = [&](const QString &id, const QString &root, MediaKind kind) {
        TrackTags tags;
        tags.artists = tags.albumArtists = {band};
        tags.album = u"Shared"_s;
        tags.kind = kind;
        auto row = trackRow(id, tags, 12, 1000);
        row.insert(u"folder"_s, root);
        return row;
    };
    const Rows tracks{track(song, folder, MediaKind::Music),
                      track(video, folder, MediaKind::MusicVideo),
                      track(outside, u"/Other"_s, MediaKind::Music)};
    const auto playlist = [&](const QString &id, const QStringList &ids) {
        return QVariantMap{{u"id"_s, id},           {u"kind"_s, u"playlist"_s},
                           {u"state"_s, u"none"_s}, {u"folder"_s, folder},
                           {u"itemIds"_s, ids},     {u"stageMembers"_s, ids}};
    };
    const Rows playlists{playlist(mixed, {video, song, outside, video}),
                         playlist(u"Songs only"_s, {song})};
    const Rows folders{{{u"id"_s, folder}}};
    const auto browse = [&](const QString &view, const QVariantMap &query) {
        return itemView(tracks, playlists, folders, view, query, true);
    };
    for (const auto &type : {u"music"_s, u"music-videos"_s}) {
        const auto expected = type == u"music"_s ? song : video;
        QVariantMap query{{u"folder"_s, folder}, {key, type}};
        QVERIFY(validItemRequest(artists, query, true, true));
        QVERIFY(!validItemRequest(artists, query, true, false));
        QVERIFY(!validItemRequest(u"folders"_s, {{key, type}}, true, true));
        QVERIFY(!validItemRequest(artists, {{key, type}}, false, true));
        const auto rows = browse(artists, query);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().value(u"stageIds"_s).toStringList(), QStringList{expected});
        QCOMPARE(browse(members, query).size(), 1);
        query.insert(u"groupKind"_s, u"artist"_s);
        query.insert(u"groupId"_s, band);
        const auto groupRows = browse(members, query);
        QCOMPARE(groupRows.size(), 1);
        QCOMPARE(groupRows.first().value(u"id"_s).toString(), expected);
    }
    for (const QVariant &invalid :
         {QVariant{}, QVariant(1u), QVariant(u""_s), QVariant(u"movies"_s)})
        QVERIFY(!validItemRequest(artists, {{key, invalid}}, true, true));

    const QVariantMap videoQuery{{key, u"music-videos"_s}};
    const auto lists = browse(u"playlists"_s, videoQuery);
    QCOMPARE(lists.size(), 1);
    const auto partial = presentRow(lists.first(), RowSurface::Library);
    QCOMPARE(partial.value(u"id"_s).toString(), mixed);
    QCOMPARE(partial.value(u"count"_s).toUInt(), 2u);
    QVERIFY(!partial.value(u"add"_s).toBool());
    auto groupQuery = videoQuery;
    groupQuery.insert(u"groupKind"_s, u"playlist"_s);
    groupQuery.insert(u"groupId"_s, mixed);
    const auto clips = browse(members, groupQuery);
    QCOMPARE(clips.size(), 2);
    QCOMPARE(clips.first().value(u"id"_s).toString(), video);
    QCOMPARE(clips.last(), clips.first());
    QCOMPARE(browse(members, {{u"parent"_s, mixed}}).size(), 4);
}

void LogicTest::membersContentTypeSelector_data() {
    QTest::addColumn<QVariantMap>("query");
    QTest::addColumn<QStringList>("expectedIds");
    const auto key = u"contentType"_s;
    QTest::newRow("music") << QVariantMap{{key, u"music"_s}}
                           << QStringList{u"song"_s, u"other-song"_s};
    QTest::newRow("music-videos") << QVariantMap{{key, u"music-videos"_s}}
                                  << QStringList{u"video"_s};
    QTest::newRow("scoped-music") << QVariantMap{{key, u"music"_s}, {u"folder"_s, u"/Mixed"_s}}
                                  << QStringList{u"song"_s};
    QTest::newRow("no-selector") << QVariantMap{} << QStringList{};
    QTest::newRow("pagination-is-not-a-selector") << QVariantMap{{u"limit"_s, 1u}} << QStringList{};
}

void LogicTest::membersContentTypeSelector() {
    QFETCH(QVariantMap, query);
    QFETCH(QStringList, expectedIds);
    const auto members = u"members"_s;
    if (expectedIds.isEmpty()) {
        QVERIFY(!validItemRequest(members, query, true, true));
        return;
    }
    const auto folder = u"/Mixed"_s;
    const auto track = [](const QString &id, const QString &kind, const QString &root) {
        return QVariantMap{{u"id"_s, id}, {u"kind"_s, kind}, {u"folder"_s, root}};
    };
    const Rows tracks{track(u"song"_s, u"song"_s, folder),
                      track(u"video"_s, u"music-video"_s, folder),
                      track(u"other-song"_s, u"song"_s, u"/Other"_s)};
    const Rows folders{{{u"id"_s, folder}}, {{u"id"_s, u"/Other"_s}}};
    const auto rows = itemView(tracks, {}, folders, members, query, true);
    QStringList ids;
    for (const auto &row : rows)
        ids.append(row.value(u"id"_s).toString());
    QCOMPARE(ids, expectedIds);
    QVERIFY(validItemRequest(members, query, true, true));
}

void LogicTest::stagingStampTracksExternalEdits() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkdir(u"Playlists"_s));
    const auto empty = stagingStamp(dir.path());
    QFile file(dir.filePath(u"Playlists/Mixed.m3u8"_s));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("first\n"), 6);
    file.close();
    const auto added = stagingStamp(dir.path());
    QVERIFY(added != empty);
    QCOMPARE(added, stagingStamp(dir.path()));
    QVERIFY(file.open(QIODevice::Append));
    QCOMPARE(file.write("second\n"), 7);
    file.close();
    QVERIFY(stagingStamp(dir.path()) != added);
    const auto edited = stagingStamp(dir.path());
    QVERIFY(file.remove());
    QVERIFY(stagingStamp(dir.path()) != edited);
}

void LogicTest::staleLibraryAvailability() {
    LibrarySnapshot snapshot;
    snapshot.folders.append({u"/media/nas"_s, FolderKind::All, true});
    LibraryItem item;
    item.id = u"track"_s;
    item.folder = snapshot.folders.first().path;
    item.available = true;
    snapshot.items.append(item);
    const auto rows = libraryFolderRows(snapshot);
    QCOMPARE(rows.first().value(u"count"_s).toUInt(), 1u);
    QVERIFY(!libraryAvailabilityChanged(rows, snapshot.folders));
    snapshot.folders[0].available = false;
    snapshot.items[0].available = false;
    QVERIFY(libraryAvailabilityChanged(rows, snapshot.folders));
    QCOMPARE(libraryTrackRow(snapshot.items.first()).value(u"state"_s).toString(), u"offline"_s);
    QVERIFY(!resolveStageSelection(snapshot, {item.id}, false));
}

void LogicTest::stageSelection() {
    LibraryItem item;
    item.id = u"song"_s;
    item.path = u"/music/song.mp3"_s;
    item.available = true;
    const auto result = resolveStageItems({item}, {item.path, u"/music/./song.mp3"_s}, true);
    QVERIFY(result);
    QCOMPARE(result->size(), 1);
    QVERIFY(resolveStageItems({item}, {item.id}, false));
    QVERIFY(!resolveStageItems({item}, {u"/other/song.mp3"_s}, true));
    item.available = false;
    QVERIFY(!resolveStageItems({item}, {item.id}, false));
    QVERIFY(!resolveStageItems({item}, {item.path}, true));
    auto online = item;
    online.id = u"current"_s;
    online.available = true;
    QCOMPARE(resolveStageItems({item, online}, {item.path}, true)->first().id, online.id);
}

void LogicTest::stagingDictionaryAndProgress() {
    TrackTags tags;
    tags.kind = MediaKind::MusicVideo;
    tags.title = u"Clip"_s;
    tags.discNumber = 2;
    const auto id = u"Music Videos/Artist/Clip.m4v"_s;
    const auto art = u"/cache/clip.png"_s;
    const auto row = trackRow(id, tags, 42, 1000, art);
    QCOMPARE(row.value(u"discNumber"_s).metaType().id(), int(QMetaType::UInt));
    QCOMPARE(row.value(u"discNumber"_s).toUInt(), 2u);
    QCOMPARE(row.value(u"artwork"_s).toString(), art);
    QVERIFY(!row.contains(u"progress"_s));
    const auto progress = conversionProgress({tags.title, 1, 2}, row, 0.5);
    QCOMPARE(progress.fraction, 0.75);
    QCOMPARE(progress.converting.value(u"progress"_s).metaType().id(), int(QMetaType::Double));
    QCOMPARE(progress.converting.value(u"progress"_s).toDouble(), 0.5);
    QCOMPARE(progress.converting.value(u"state"_s).toString(), u"converting"_s);
    QCOMPARE(withConvertingTrack({}, progress.converting).size(), 1);
    QCOMPARE(withConvertingTrack({row}, progress.converting), Rows{progress.converting});
    QCOMPARE(withConvertingTrack({row}, {}), Rows{row});
    auto recorded = row;
    recorded.insert(u"dbid"_s, qulonglong(42));
    const auto converting = withConvertingTrack({recorded}, progress.converting);
    QCOMPARE(converting.first().value(u"dbid"_s).toULongLong(), qulonglong(42));
    QCOMPARE(converting.first().value(u"state"_s).toString(), u"converting"_s);
    auto pending = progress.converting;
    pending.insert(u"dbid"_s, qulonglong(99));
    QCOMPARE(withConvertingTrack({recorded}, pending).first().value(u"dbid"_s).toULongLong(),
             qulonglong(42));
    QCOMPARE(withConvertingTrack({}, pending).first().value(u"dbid"_s).toULongLong(),
             qulonglong(99));
    QCOMPARE(itemView(withConvertingTrack({}, progress.converting), {}, {}, u"music-videos"_s, {})
                 .first(),
             progress.converting);
}

void LogicTest::paths() {
    QVERIFY(validBackupId(u"20261216T230701500-initial"_s));
    QVERIFY(validBackupId(u"20261216T230701500"_s));
    QVERIFY(!validBackupId(u"../20261216T230701500"_s));
    QVERIFY(!validBackupId(u"20261216T230701500.partial"_s));
    QCOMPARE(deviceFolderName(u"../disk"_s, u"123"_s), u"iPod 123"_s);
    QCOMPARE(deviceFolderName(u" Classic / 7  "_s, u"123"_s), u"Classic _ 7"_s);
    QVERIFY(!absolutePath(u"/foo\0bar"_s));
    QVERIFY(!absolutePath(u":/qt/resource"_s));
}

QTEST_GUILESS_MAIN(LogicTest)
#include "tst_logic.moc"
