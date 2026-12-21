// SPDX-License-Identifier: GPL-3.0-or-later
#include "work.h"
#include "../media/ffmpeg_fixture.h"
#include "library/sqlite_store.h"
#include "media/conversion_cache.h"
#include "media/picture_area.h"
#include "media/probe.h"
#include "media/probe_cache.h"
#include "media/tag_writer.h"
#include "planner/planner.h"

#include <QDirIterator>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::core;
using namespace iput::daemon;
using namespace Qt::StringLiterals;

namespace {

const auto guid = u"000A27000000F00D"_s;
constexpr int seconds = 6;

// 4:3 frames larger than the iPod screen, so staging always converts them.
const auto letterboxGraph =
    u"testsrc=size=960x540:rate=10,pad=960:720:0:90:black,format=yuv420p[v]"_s;
const auto wideGraph = u"testsrc=size=960x540:rate=10,format=yuv420p[v]"_s;

bool haveTools() {
    return !QStandardPaths::findExecutable(u"ffmpeg"_s).isEmpty() &&
           !QStandardPaths::findExecutable(u"ffprobe"_s).isEmpty();
}

QByteArray readFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QString pictureCache() {
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
        .filePath(u"iput/probe-cache.db"_s);
}

// What versions before picture detection saw: no bars in any source.
void seedNoBars(const QString &source) {
    cachedPictureArea(pictureCache(), sha256File(source), mediaToolVersion(u"ffmpeg"_s),
                      [] { return PictureDetection{true, std::nullopt}; });
}

bool forgetPictures() {
    const detail::SqliteStore db(pictureCache());
    return db.isOpen() && db.exec("DELETE FROM picture_areas");
}

struct Staged {
    QString path;    // Staging-relative.
    QString library; // Library item id.
};

class Library {
public:
    Library()
        : paths{m_dir.filePath(u"config"_s), m_dir.filePath(u"data"_s), m_dir.filePath(u"cache"_s),
                m_dir.filePath(u"staging"_s)} {
        QDir().mkpath(folder());
    }

    QString folder() const { return m_dir.filePath(u"videos"_s); }
    QString source(const QString &name) const { return QDir(folder()).filePath(name); }

    bool make(const QString &name, const QString &graph) {
        QByteArray error;
        if (!iput::test::lavfiVideo(source(name), graph, seconds, error)) {
            qWarning("fixture failed: %s", error.constData());
            return false;
        }
        return true;
    }

    QList<Staged> stage() {
        const LibraryIndex index(paths.library());
        if (!index.scanFolder(folder(), FolderKind::MusicVideos))
            return {};
        const auto items = index.items();
        if (!items)
            return {};
        DeviceRequest request{Operation::Stage};
        for (const auto &item : *items)
            request.ids.append(item.id);
        const auto result = worker.run(request, {}, [](const Progress &) {});
        if (!result.result.ok()) {
            qWarning("stage failed: %s", qPrintable(result.result.message));
            return {};
        }
        root = result.properties.value(u"StagingPath"_s).toString();
        QList<Staged> staged;
        const auto all = links();
        for (auto it = all.begin(); it != all.end(); ++it)
            staged.append({it.value().toObject().value(u"path"_s).toString(), it.key()});
        return staged;
    }

    WorkResult refresh(const QString &framing = u"fill"_s,
                       const std::atomic_bool &cancel = std::atomic_bool{false},
                       const Report &report = {}) {
        DeviceRequest request{Operation::Refresh};
        request.settings.insert(u"videoFraming"_s, framing);
        return worker.run(request, cancel, report ? report : [](const Progress &) {});
    }

    QJsonObject links() const {
        Settings state(paths.deviceState(guid));
        return state.load().ok() ? state.value.value(u"LibraryLinks"_s).toObject() : QJsonObject{};
    }

    QString recipe(const Staged &item) const {
        return links().value(item.library).toObject().value(u"recipe"_s).toString();
    }

    // Makes a link look like one written before recipes were recorded.
    bool dropRecipes() {
        Settings state(paths.deviceState(guid));
        if (!state.load().ok())
            return false;
        auto next = state.value;
        auto all = next.value(u"LibraryLinks"_s).toObject();
        for (auto it = all.begin(); it != all.end(); ++it) {
            auto link = it.value().toObject();
            link.remove(u"recipe"_s);
            it.value() = link;
        }
        next.insert(u"LibraryLinks"_s, all);
        return state.save(next).ok();
    }

    QString file(const Staged &item) const { return QDir(root).filePath(item.path); }

    QTemporaryDir m_dir;
    Paths paths;
    DeviceWork worker{paths, guid};
    QString root;
};

std::optional<PictureArea> measure(const QString &path) {
    return detectPictureArea(runProbe(path), {});
}

} // namespace

namespace QTest {
template <> char *toString(const std::optional<PictureArea> &area) {
    return qstrdup(area ? qPrintable(pictureCropFilter(*area)) : "no crop");
}
template <> char *toString(const StagedRecipeState &state) {
    return qstrdup(QByteArray::number(int(state)).constData());
}
} // namespace QTest

class StaleConversionsTest : public QObject {
    Q_OBJECT

private slots:
    void decidesFromTheRecordedRecipe() {
        const DerivedRecipes plain{u"classic-h264-v1/pad"_s, u"classic-h264-v1/pad"_s};
        const DerivedRecipes barred{u"classic-h264-v1/crop/crop=960:540:0:90"_s,
                                    u"classic-h264-v1/pad"_s};
        QCOMPARE(stagedRecipeState({}, plain), StagedRecipeState::Record);
        QCOMPARE(stagedRecipeState({}, barred), StagedRecipeState::Stale);
        QCOMPARE(stagedRecipeState(barred.current, barred), StagedRecipeState::Current);
        QCOMPARE(stagedRecipeState(u"classic-h264-v1/crop"_s, plain), StagedRecipeState::Stale);
        QCOMPARE(stagedRecipeState({}, DerivedRecipes{}), StagedRecipeState::Current);
        QCOMPARE(stagedRecipeState(u"classic-h264-v1/pad"_s, DerivedRecipes{}),
                 StagedRecipeState::Current);
    }

    void reconvertsABarredLegacyCopyOnceAndUpdatesItsTrack() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        Library library;
        QVERIFY(library.make(u"Barred.mp4"_s, letterboxGraph));
        seedNoBars(library.source(u"Barred.mp4"_s));
        const auto staged = library.stage();
        QCOMPARE(staged.size(), 1);
        const auto video = staged.first();
        // The old copy: padded, with the source's bars still inside the picture.
        QCOMPARE(measure(library.file(video)), PictureArea({0, 60, 640, 360}));
        QVERIFY(library.dropRecipes() && forgetPictures());

        const auto before = readFile(library.file(video));
        const auto title = readTags(library.file(video))->tags.title;
        // The iPod has the old copy under dbid 7 from the last sync.
        const LastSyncRecord synced{{video.path, {7, sha256File(library.file(video))}}};
        QVERIFY(StagingFolder(library.root).writeLastSync(synced));

        const auto refreshed = library.refresh();
        QVERIFY2(refreshed.result.ok(), qPrintable(refreshed.result.message));
        const auto after = readFile(library.file(video));
        QVERIFY(!after.isEmpty() && after != before);
        QCOMPARE(measure(library.file(video)), std::nullopt);
        QCOMPARE(readTags(library.file(video))->tags.title, title);
        QVERIFY(library.recipe(video).contains(u"crop=960:540:0:90"_s));
        const auto stamp = QFileInfo(library.file(video)).lastModified();

        // Once: the next refresh finds the copy current.
        QVERIFY(library.refresh().result.ok());
        QCOMPARE(readFile(library.file(video)), after);
        QCOMPARE(QFileInfo(library.file(video)).lastModified(), stamp);

        // The changed staged copy is an update of the iPod's track 7, not an add.
        const StagingSnapshot staging{
            {video.path, {sha256File(library.file(video)), quint64(after.size()), 6000, true}}};
        const DeviceSnapshot ipod{
            {{7, {u"/iPod_Control/Music/F00/OLD.m4v"_s, synced.value(video.path).fingerprint}}},
            quint64(1) << 30};
        const auto plan = planSync(synced, staging, ipod);
        QVERIFY(plan.adds.isEmpty());
        QVERIFY(plan.removes.isEmpty());
        QCOMPARE(plan.updates.value(video.path), quint64(7));
    }

    void recordsAPlainLegacyCopyWithoutWork() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        Library library;
        QVERIFY(library.make(u"Plain.mp4"_s, wideGraph));
        const auto staged = library.stage();
        QCOMPARE(staged.size(), 1);
        const auto video = staged.first();
        const auto recorded = library.recipe(video);
        QCOMPARE(recorded, u"classic-h264-v1/crop"_s);
        QVERIFY(library.dropRecipes());
        const auto before = readFile(library.file(video));
        const auto stamp = QFileInfo(library.file(video)).lastModified();

        QVERIFY(library.refresh().result.ok());
        QCOMPARE(readFile(library.file(video)), before);
        QCOMPARE(QFileInfo(library.file(video)).lastModified(), stamp);
        QCOMPARE(library.recipe(video), recorded);
    }

    void switchingFramingReconvertsEveryChangedVideoOnce() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        Library library;
        QVERIFY(library.make(u"Barred.mp4"_s, letterboxGraph));
        QVERIFY(library.make(u"Wide.mp4"_s, wideGraph));
        const auto staged = library.stage();
        QCOMPARE(staged.size(), 2);
        QMap<QString, QByteArray> filled;
        for (const auto &video : staged) {
            filled.insert(video.path, readFile(library.file(video)));
            QCOMPARE(measure(library.file(video)), std::nullopt);
        }

        QVERIFY(library.refresh(u"whole"_s).result.ok());
        QMap<QString, QByteArray> whole;
        for (const auto &video : staged) {
            whole.insert(video.path, readFile(library.file(video)));
            QVERIFY(whole.value(video.path) != filled.value(video.path));
            // Whole picture keeps only the pad a 16:9 picture needs.
            QCOMPARE(measure(library.file(video)), PictureArea({0, 60, 640, 360}));
            QVERIFY(library.recipe(video).startsWith(u"classic-h264-v1/pad"_s));
        }
        QVERIFY(library.refresh(u"whole"_s).result.ok());
        for (const auto &video : staged)
            QCOMPARE(readFile(library.file(video)), whole.value(video.path));
    }

    void interruptedReconversionKeepsTheStagedCopy() {
        if (!haveTools())
            QSKIP("ffmpeg and ffprobe are required for the fixtures");
        Library library;
        QVERIFY(library.make(u"Wide.mp4"_s, wideGraph));
        const auto staged = library.stage();
        QCOMPARE(staged.size(), 1);
        const auto video = staged.first();
        const auto before = readFile(library.file(video));
        const auto recipe = library.recipe(video);

        std::atomic_bool cancel{false};
        bool converting = false;
        const auto stopped = library.refresh(u"whole"_s, cancel, [&](const Progress &progress) {
            if (progress.conversion > 0) {
                converting = true;
                cancel.store(true);
            }
        });
        QVERIFY(converting);
        QCOMPARE(stopped.result.code, u"Cancelled"_s);
        QCOMPARE(readFile(library.file(video)), before);
        QCOMPARE(library.recipe(video), recipe);
        QDirIterator leftovers(library.root, {u".iput-stage-*"_s},
                               QDir::Dirs | QDir::Hidden | QDir::NoDotAndDotDot,
                               QDirIterator::Subdirectories);
        QVERIFY(!leftovers.hasNext());

        QVERIFY(library.refresh(u"whole"_s).result.ok());
        QVERIFY(readFile(library.file(video)) != before);
        QVERIFY(library.recipe(video).startsWith(u"classic-h264-v1/pad"_s));
    }
};

QTEST_GUILESS_MAIN(StaleConversionsTest)
#include "tst_stale_conversions.moc"
