// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-session.h"
#include "app-icon.h"
#include "accent-bridge.h"
#include "browser-model.h"
#include "chooser-bridge.h"
#include "device-artwork.h"
#include "fixture.h"
#include "files-view-fixture.h"
#include "iput-dbus-contract.h"
#include "qml-warning-test.h"
#include "settings-bridge.h"
#include "video-surface.h"
#include "daemon-launch.h"
#include "history/play_history.h"
#include "library/library_index.h"
#include "settings.h"
#include "presentation.h"
#include "media/ffmpeg_fixture.h"

#include <QAccessible>
#include <QDBusMetaType>
#include <QDateTime>
#include <QFile>
#include <QFont>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonArray>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <cmath>
#include <memory>

using namespace Qt::StringLiterals;
using namespace IPut::Client;
using namespace iput::test;

namespace {
class AppFiles : public QQmlAbstractUrlInterceptor {
public:
    QString themeFile;

private:
    QUrl intercept(const QUrl &url, DataType) override {
        constexpr QLatin1StringView module("/qt/qml/IPut/App/");
        if (!themeFile.isEmpty() && url.path().endsWith(u"/IPut/App/Theme.qml"))
            return QUrl::fromLocalFile(themeFile);
        if (url.scheme() == u"qrc" && url.path().startsWith(module))
            return QUrl::fromLocalFile(
                u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, url.path().mid(module.size())));
        return url;
    }
};

QList<QQuickItem *> named(QQuickItem *root, const QString &name) {
    QList<QQuickItem *> result;
    if (!root || !root->isVisible())
        return result;
    if (root->objectName() == name)
        result.append(root);
    for (auto *child : root->childItems())
        result.append(named(child, name));
    return result;
}

void click(QQuickWindow &window, QQuickItem *item) {
    QVERIFY(item);
    QTRY_VERIFY(item->isVisible() && item->isEnabled());
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                      item->mapRectToScene(item->boundingRect()).center().toPoint(),
                      QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
}

void finishBusTurn(ServiceConnection &connection) {
    QSignalSpy replies(&connection, &ServiceConnection::intentFinished);
    const auto barrier = connection.getMemoryReport();
    QTRY_VERIFY(std::any_of(replies.cbegin(), replies.cend(), [barrier](const auto &reply) {
        return reply.first().toULongLong() == barrier;
    }));
}

QMap<QString, Rows> playedFilesFixture() {
    auto views = filesViewFixture();
    Rows tracks;
    for (auto &rows : views) {
        rows = seedFixturePlays(rows);
        for (const auto &row : rows)
            if (row.value(u"kind"_s) == u"song"_s || row.value(u"kind"_s) == u"music-video"_s)
                tracks.append(row);
    }
    for (auto &rows : views) {
        for (auto &row : rows) {
            if (row.value(u"kind"_s) != u"directory"_s)
                continue;
            const auto total =
                iput::daemon::itemView(tracks, {}, {{{u"id"_s, row.value(u"path"_s)}}}, u"files"_s,
                                       {}, true)
                    .first();
            for (const auto &key : {u"plays"_s, u"lastPlayed"_s, u"added"_s})
                row.insert(key, total.value(key));
        }
    }
    return views;
}

struct Service {
    Service() {
        QVERIFY(daemon.start(u"plays"_s));
        QVERIFY(bus.registerService(iput::dbus::Service));
    }
    ~Service() { bus.unregisterService(iput::dbus::Service); }
    QDBusConnection bus =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"play-sort-daemon"_s);
    FakeService daemon{bus};
};

struct App {
    App() {
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
    }
    ~App() {
        window.reset();
        engine.clearSingletons();
    }
    void show(QSize size, bool dark = false) {
        // Offscreen QPA cannot override the platform color scheme. Substitute only
        // that input, as tst_playlist_editor does, retaining the real Theme palette.
        QVERIFY(theme.isValid());
        QFile source(u"%1/IPut/App/Theme.qml"_s.arg(IPUT_QML_BUILD));
        QVERIFY(source.open(QIODevice::ReadOnly));
        auto contents = source.readAll();
        const QByteArray binding = "Application.styleHints.colorScheme === Qt.ColorScheme.Dark";
        QVERIFY(contents.contains(binding));
        contents.replace(binding, dark ? "true" : "false");
        files.themeFile = theme.filePath(u"Theme.qml"_s);
        QFile destination(files.themeFile);
        QVERIFY(destination.open(QIODevice::WriteOnly));
        QCOMPARE(destination.write(contents), contents.size());
        destination.close();
        QQmlComponent component(&engine, u"IPut.App"_s, u"Main"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        window.reset(qobject_cast<QQuickWindow *>(component.create()));
        QVERIFY2(window, qPrintable(component.errorString()));
        window->resize(size);
        QTRY_COMPARE(window->color(), QColor(dark ? u"#14161C"_s : u"#F7F8FA"_s));
        connection.start();
        QTRY_VERIFY(session.loaded());
        window->setProperty("page", 1);
        model = window->findChild<BrowserModel *>(u"libraryItems"_s);
        QVERIFY(model);
        model->selectViewChoice(u"songs"_s);
        QTRY_VERIFY(model->loaded() && model->hasRows());
        window->requestActivate();
        QTRY_VERIFY(window->isActive());
    }
    QQuickItem *button() { return named(window->contentItem(), u"sortButton"_s).value(0); }
    QObject *menu() { return button() ? button()->findChild<QObject *>(u"sortMenu"_s) : nullptr; }
    void pick(int index, bool mouse) {
        auto *sort = button();
        QVERIFY(sort);
        if (mouse)
            click(*window, sort);
        else {
            sort->forceActiveFocus(Qt::TabFocusReason);
            QTest::keyClick(window.get(), Qt::Key_Down);
        }
        auto *popup = menu();
        QVERIFY(popup);
        QTRY_VERIFY(popup->property("visible").toBool());
        if (mouse) {
            auto *content =
                qobject_cast<QQuickItem *>(popup->property("contentItem").value<QObject *>());
            QVERIFY(content);
            const auto height = popup->property("itemHeight").toReal();
            QTest::mouseClick(
                window.get(), Qt::LeftButton, Qt::NoModifier,
                content->mapToScene(QPointF(content->width() / 2, (index + .5) * height))
                    .toPoint());
        } else {
            while (popup->property("keyboardIndex").toInt() != index)
                QTest::keyClick(window.get(), Qt::Key_Down);
            QTest::keyClick(window.get(), Qt::Key_Return);
        }
        QTRY_VERIFY(!popup->property("visible").toBool());
        QTRY_COMPARE(model->sortChoiceIndex(), index);
        QTRY_VERIFY(model->loaded());
        QTRY_VERIFY(sort->hasActiveFocus());
    }
    void capture(const QString &name) {
        const auto directory = qEnvironmentVariable("IPUT_PLAYS_CAPTURE_DIR");
        if (directory.isEmpty())
            return;
        QVERIFY(QDir().mkpath(directory));
        QTest::qWait(200);
        const auto image = window->grabWindow();
        QCOMPARE(image.size(), window->size());
        QVERIFY(image.save(QDir(directory).filePath(name + u".png"_s)));
    }
    void verifyLanes() {
        const auto texts = named(window->contentItem(), u"playsText"_s);
        QVERIFY(!texts.isEmpty());
        for (auto *text : texts) {
            QCOMPARE(text->width(), 120.0);
            QVERIFY2(text->property("contentWidth").toReal() <= text->width(),
                     qPrintable(text->property("text").toString()));
            const auto detail = named(text->parentItem(), u"playsDetail"_s).value(0);
            QVERIFY(detail);
            QCOMPARE(detail->property("color"), text->property("color"));
            QVERIFY(detail->property("contentWidth").toReal() <= detail->width());
            const auto rect = text->mapRectToScene(text->boundingRect());
            QVERIFY(rect.left() >= 0 && rect.right() <= window->width());
        }
        const auto subtitles = named(window->contentItem(), u"rowSubtitle"_s);
        if (!subtitles.isEmpty())
            QCOMPARE(texts.first()->property("color"), subtitles.first()->property("color"));
        const auto durations = named(window->contentItem(), u"rowDuration"_s);
        if (!durations.isEmpty())
            QCOMPARE(texts.first()->property("font").value<QFont>().pixelSize(),
                     durations.first()->property("font").value<QFont>().pixelSize());
    }
    void verifyFileNames() {
        const auto names = named(window->contentItem(), u"fileSystemName"_s);
        QVERIFY(!names.isEmpty());
        for (auto *name : names)
            if (std::ceil(name->implicitWidth()) <= name->parentItem()->width())
                QCOMPARE(name->property("lineCount").toInt(), 1);
    }
    QStringList fileGeometryProblems() {
        const auto names = named(window->contentItem(), u"fileSystemName"_s);
        if (names.size() != 5)
            return {u"Expected five rendered file rows"_s};
        auto *list = named(window->contentItem(), u"browserList"_s).value(0);
        if (!list)
            return {u"Missing browser list"_s};
        const auto bounds = list->mapRectToScene(list->boundingRect());
        const QStringList columns{u"playsText"_s, u"fileSystemMetric"_s, u"fileSystemAdd"_s,
                                  u"fileSystemSize"_s};
        QMap<QString, qreal> edges;
        QStringList problems;
        for (auto *name : names) {
            auto *row = name;
            while (row && row->metaObject()->indexOfSignal("showRequested()") < 0)
                row = row->parentItem();
            if (!row)
                return {u"Missing file row"_s};
            const auto label = name->property("text").toString();
            const auto rowBounds = row->mapRectToScene(row->boundingRect());
            if (rowBounds.left() < bounds.left() - .5 || rowBounds.right() > bounds.right() + .5)
                problems.append(label + u": row wider than list"_s);
            for (const auto &column : columns) {
                auto *item = named(row, column).value(0);
                if (!item)
                    return {u"Missing column: "_s + column};
                const auto rect = item->mapRectToScene(item->boundingRect());
                if (edges.contains(column) && qAbs(rect.right() - edges.value(column)) > .5)
                    problems.append(u"%1: %2 right edge %3, expected %4"_s.arg(label, column)
                                        .arg(rect.right())
                                        .arg(edges.value(column)));
                else
                    edges.insert(column, rect.right());
                if (rect.left() < bounds.left() - .5 || rect.right() > bounds.right() + .5)
                    problems.append(label + u": "_s + column + u" exceeds list"_s);
            }
            auto *metric = named(row, u"fileSystemMetric"_s).first();
            auto *plays = named(row, u"playsText"_s).first();
            auto *detail = named(row, u"playsDetail"_s).first();
            const auto font = metric->property("font").value<QFont>().pixelSize();
            if (plays->property("font").value<QFont>().pixelSize() != font ||
                detail->property("font").value<QFont>().pixelSize() != font)
                problems.append(label + u": plays font differs from metric"_s);
            if (metric->property("contentWidth").toReal() > metric->width())
                problems.append(label + u": metric text exceeds lane"_s);
            const auto playsLeft = plays->mapToScene(QPointF{}).x();
            for (const auto &identity : {u"fileSystemName"_s, u"fileSystemFolderPath"_s,
                                         u"fileSystemSubtitle"_s, u"libraryRowPath"_s}) {
                for (auto *item : named(row, identity))
                    if (item->mapRectToScene(item->boundingRect()).right() > playsLeft + .5)
                        problems.append(label + u": "_s + identity + u" exceeds name lane"_s);
            }
        }
        return problems;
    }
    void verifyFileGeometry() {
        // Revealing a path schedules layout polish. Observe the settled contract,
        // not the stale geometry from before the hover event.
        QStringList problems;
        QTRY_VERIFY2((problems = fileGeometryProblems()).isEmpty(),
                     qPrintable(problems.join(u'\n')));
    }
    ServiceConnection connection{QDBusConnection::sessionBus()};
    AppSession session{connection};
    AppFiles files;
    QTemporaryDir theme;
    QQmlEngine engine;
    std::unique_ptr<QQuickWindow> window;
    BrowserModel *model = nullptr;
};
} // namespace

class PlaySortTest : public QmlWarningTest {
    Q_OBJECT
    void setUpTestCase() override {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        qmlRegisterTypesAndRevisions<
            AccentBridge, iput::app::AppIcon, AppSession, BrowserModel, BrowserActions, BrowserRow,
            ChooserBridge, ChooserControl, ChoiceCatalog, ColorSelection, DeviceArtwork,
            DeviceHandle, DeviceListModel, ::EditDraft, NoticeModel, ::SaveDraft, PlaylistDraft,
            SettingsPanel, PreviewPlayer, SetupWizard, StatusModel, iput::preview::VideoSurface>(
            "IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
    }
private slots:
    void fakeUsesServiceRules() {
        Service service;
        const auto tracks = service.daemon.ListLibrary(u"songs"_s, {}) +
                            service.daemon.ListLibrary(u"music-videos"_s, {});
        const auto groups = service.daemon.ListLibrary(u"artists"_s, {});
        QVERIFY(!groups.isEmpty());
        for (const auto &group : groups) {
            uint expected = 0;
            for (const auto &track : tracks)
                if (track.value(u"artist"_s) == group.value(u"title"_s))
                    expected += track.value(u"plays"_s).toUInt();
            QCOMPARE(group.value(u"plays"_s).toUInt(), expected);
        }
    }

    void fakeFileOrder() {
        Service service;
        auto ten = filesLeaf(u"Track 10.mp3"_s, {}, 1, 1, u"song"_s);
        auto two = filesLeaf(u"Track 2.mp3"_s, {}, 1, 1, u"song"_s);
        ten.insert(u"title"_s, u"Alpha"_s);
        two.insert(u"title"_s, u"Zulu"_s);
        for (auto *row : {&ten, &two}) {
            row->insert(u"plays"_s, 7u);
            row->insert(u"lastPlayed"_s, qint64(100));
            row->insert(u"added"_s, qint64(100));
        }
        service.daemon.setFilesFixture({{QString{}, {ten, two}}});
        for (const auto &sort : iput::daemon::sortOrders()) {
            QVariantMap query{{u"sort"_s, sort}};
            auto rows = service.daemon.ListLibrary(u"files"_s, query);
            QCOMPARE(rows.size(), 2);
            QCOMPARE(rows.first().value(u"fileName"_s).toString(), u"Track 2.mp3"_s);
            query.insert(u"offset"_s, 1u);
            query.insert(u"limit"_s, 1u);
            rows = service.daemon.ListLibrary(u"files"_s, query);
            QCOMPARE(rows.size(), 1);
            QCOMPARE(rows.first().value(u"fileName"_s).toString(), u"Track 10.mp3"_s);
        }
    }

    void realServiceHistoryAndRestart() {
        using namespace iput::core;
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto music = dir.filePath(u"Music"_s);
        const iput::daemon::Paths paths{dir.filePath(u"config/iput"_s),
                                        dir.filePath(u"data/iput"_s), dir.filePath(u"cache/iput"_s),
                                        dir.filePath(u"staging"_s)};
        QVERIFY(QDir().mkpath(music));
        QVERIFY(QDir().mkpath(paths.data));
        for (const auto &title : {u"Alpha"_s, u"Zulu"_s}) {
            QByteArray error;
            QVERIFY2(iput::test::ffmpeg(
                         {u"-f"_s, u"lavfi"_s, u"-i"_s, u"anullsrc=r=44100:cl=stereo"_s, u"-t"_s,
                          u"0.2"_s, u"-metadata"_s, u"title="_s + title, u"-metadata"_s,
                          u"artist=Fixture"_s, QDir(music).filePath(title + u".mp3"_s)},
                         error),
                     error.constData());
        }
        QString error;
        LibraryIndex index(paths.library());
        QVERIFY2(index.scanFolder(music, FolderKind::Music, &error), qPrintable(error));
        const auto library = index.items(&error);
        QVERIFY2(library, qPrintable(error));
        QCOMPARE(library->size(), 2);
        QList<DatabaseTrack> observed;
        QMap<quint64, QStringList> links;
        for (const auto &item : *library) {
            DatabaseTrack track;
            track.dbid = quint64(observed.size() + 1);
            track.tags = item.tags;
            track.durationMs = item.durationMs;
            track.plays = {item.tags.title == u"Alpha"_s ? 1u : 42u, 0, 1700000000LL, 0,
                           1600000000LL};
            links.insert(track.dbid, {item.id});
            observed.append(track);
        }
        PlayHistory history(paths.data + u"/plays.db"_s);
        QVERIFY2(history.observe(u"fixture-ipod"_s, observed, links, 1700000100LL, &error),
                 qPrintable(error));
        iput::daemon::Settings settings(paths.config + u"/settings.json"_s,
                                        iput::daemon::SettingsFile::AppSettings);
        const QJsonObject config{
            {u"libraryFolders"_s,
             QJsonArray{QJsonObject{{u"path"_s, music}, {u"kind"_s, u"music"_s}}}},
            {u"stagingRoot"_s, paths.staging}};
        QVERIFY(iput::daemon::validAppSettings(config));
        QVERIFY(settings.save(config).ok());
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(u"XDG_CONFIG_HOME"_s, dir.filePath(u"config"_s));
        environment.insert(u"XDG_DATA_HOME"_s, dir.filePath(u"data"_s));
        environment.insert(u"XDG_CACHE_HOME"_s, dir.filePath(u"cache"_s));
        const QStringList command{QString::fromUtf8(IPUT_PLAY_SORT_SERVICE)};
        auto daemon = iput::test::launchDaemon(command, environment);
        QVERIFY(!daemon.owner().isEmpty());
        const auto raw = qdbus_cast<Rows>(
            daemon
                .call(QString::fromLatin1(iput::dbus::Root),
                      QString::fromLatin1(iput::dbus::RootInterface), u"ListLibrary"_s,
                      {u"songs"_s, QVariantMap{{u"sort"_s, u"name"_s}}})
                .arguments()
                .first());
        QCOMPARE(raw.size(), 2);
        for (const auto &row : raw) {
            QCOMPARE(row.value(u"plays"_s).metaType().id(), QMetaType::UInt);
            QCOMPARE(row.value(u"lastPlayed"_s).metaType().id(), QMetaType::LongLong);
            QCOMPARE(row.value(u"added"_s).metaType().id(), QMetaType::LongLong);
        }
        {
            App app;
            app.show({1280, 800});
            QVERIFY(!QTest::currentTestFailed());
            QTRY_COMPARE(app.model->rowCount(), 2);
            QTRY_COMPARE(app.model->browser().rows().last().plays, 42u);
            QCOMPARE(app.model->browser().rows().first().title, u"Alpha"_s);
            QCOMPARE(app.model->browser().rows().first().plays, 1u);
            QCOMPARE(app.model->browser().rows().last().lastPlayed, 1700000000LL);
            QVERIFY(app.model->browser().rows().last().added > 0);
            app.session.setListSort(true, u"most-played"_s);
            QTRY_COMPARE(app.model->sortChoiceIndex(), 3);
            QTRY_VERIFY(app.model->loaded() &&
                        app.model->browser().rows().first().title == u"Zulu"_s);
            QTRY_COMPARE(
                QJsonDocument::fromJson(daemon
                                            .call(QString::fromLatin1(iput::dbus::Root),
                                                  QString::fromLatin1(iput::dbus::RootInterface),
                                                  u"GetSettings"_s)
                                            .arguments()
                                            .first()
                                            .toString()
                                            .toUtf8())
                    .object()
                    .value(u"librarySort"_s)
                    .toString(),
                u"most-played"_s);
        }
        daemon.stop();
        auto restarted = iput::test::launchDaemon(command, environment);
        QVERIFY(!restarted.owner().isEmpty());
        {
            App app;
            app.show({1100, 600});
            QVERIFY(!QTest::currentTestFailed());
            QTRY_COMPARE(app.model->sortChoiceIndex(), 3);
            QTRY_VERIFY(app.model->loaded() && app.model->rowCount() == 2 &&
                        app.model->browser().rows().first().title == u"Zulu"_s);
            QCOMPARE(app.model->browser().rows().first().plays, 42u);
            QCOMPARE(app.model->browser().currentRequest().query.sort, u"most-played"_s);
        }
    }

    void fixtureContract() {
        Rows tracks{{{u"id"_s, u"one"_s},
                     {u"title"_s, u"Shadow of the Moon"_s},
                     {u"kind"_s, u"song"_s},
                     {u"path"_s, u"/music/one.mp3"_s}},
                    {{u"id"_s, u"two"_s},
                     {u"title"_s, u"Under a Violet Moon"_s},
                     {u"kind"_s, u"song"_s},
                     {u"path"_s, u"/music/two.mp3"_s}},
                    {{u"id"_s, u"three"_s}, {u"title"_s, u"Never"_s}, {u"kind"_s, u"song"_s}}};
        tracks = seedFixturePlays(tracks);
        const auto now = QDateTime::currentDateTime();
        auto rows = iput::daemon::presentPlayRows(
            iput::daemon::itemView(tracks, {}, {}, u"songs"_s, {{u"sort"_s, u"most-played"_s}},
                                   true),
            u"most-played"_s, now);
        QCOMPARE(rows.first().value(u"plays"_s).toUInt(), 42u);
        QCOMPARE(rows[1].value(u"playsText"_s).toString(), u"1 play"_s);
        QVERIFY(rows.last().value(u"playsText"_s).toString().isEmpty());
        QVERIFY(rows.last().value(u"playsDetail"_s).toString().isEmpty());
        auto query =
            QVariantMap{{u"sort"_s, u"last-played"_s}, {u"offset"_s, 1u}, {u"limit"_s, 1u}};
        rows = iput::daemon::presentPlayRows(
            iput::daemon::itemView(tracks, {}, {}, u"songs"_s, query, true), u"last-played"_s, now);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().value(u"id"_s).toString(), u"two"_s);
        for (auto &track : tracks)
            track.insert(u"artist"_s, u"Fixture"_s);
        rows = iput::daemon::itemView(tracks, {}, {}, u"artists"_s, {}, true);
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().value(u"plays"_s).toUInt(), 43u);
        rows = iput::daemon::itemView(tracks, {}, {{{u"id"_s, u"/music"_s}}}, u"files"_s,
                                      {{u"sort"_s, u"most-played"_s}}, true);
        QCOMPARE(rows.first().value(u"kind"_s).toString(), u"directory"_s);
        QCOMPARE(rows.first().value(u"plays"_s).toUInt(), 43u);
        rows = iput::daemon::presentPlayRows(
            iput::daemon::itemView(seedFixturePlays(tracks, true), {}, {}, u"songs"_s,
                                   {{u"sort"_s, u"added"_s}}, true),
            u"added"_s, now);
        QVERIFY(rows.first().value(u"playsText"_s).toString().isEmpty());
        QVERIFY(rows.first().value(u"playsDetail"_s).toString().startsWith(u"Added "_s));
        QVERIFY(iput::daemon::validAppSettings({{u"librarySort"_s, u"added"_s}}));
        QVERIFY(!iput::daemon::validAppSettings({{u"deviceSort"_s, u"invalid"_s}}));
        QVERIFY(!iput::daemon::validAppSettings({{u"librarySort"_s, 42}}));
        const auto files = playedFilesFixture();
        QCOMPARE(files.value(QString{}).at(2).value(u"plays"_s).toUInt(), 34u);
        QCOMPARE(seedFixturePlays(tracks, false, 12345).first().value(u"added"_s).toLongLong(),
                 qint64(12345));
    }

    void matrix_data() {
        QTest::addColumn<bool>("dark");
        QTest::addColumn<QSize>("size");
        for (const bool dark : {false, true})
            for (const auto &size : {QSize(1280, 800), QSize(1100, 600)})
                QTest::newRow(qPrintable(u"%1-%2x%3"_s.arg(dark ? u"dark"_s : u"light"_s)
                                             .arg(size.width())
                                             .arg(size.height())))
                    << dark << size;
    }
    void matrix() {
        QFETCH(bool, dark);
        QFETCH(QSize, size);
        QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark
                                                           : Qt::ColorScheme::Light);
        const auto prefix = QString::fromLatin1(QTest::currentDataTag()) + u'-';
        Service service;
        App app;
        app.show(size, dark);
        QVERIFY(!QTest::currentTestFailed());
        auto *sort = app.button();
        QVERIFY(sort);
        QCOMPARE(sort->width(), 35.0);
        QCOMPARE(sort->height(), 35.0);
        auto *a11y = QAccessible::queryAccessibleInterface(sort);
        QVERIFY(a11y);
        QCOMPARE(a11y->text(QAccessible::Name), u"Sort by"_s);
        app.verifyLanes();
        QVERIFY(!QTest::currentTestFailed());
        const QStringList keys{u"name"_s, u"added"_s, u"last-played"_s, u"most-played"_s};
        for (int i = 0; i < keys.size(); ++i) {
            auto *list = named(app.window->contentItem(), u"browserList"_s).value(0);
            QVERIFY(list);
            if (i > 0)
                list->setProperty("contentY", 100.0);
            app.pick(i, i % 2 == 0);
            QVERIFY(!QTest::currentTestFailed());
            if (i > 0)
                QTRY_COMPARE(list->property("contentY").toReal(),
                             list->property("originY").toReal());
            QCOMPARE(app.model->browser().currentRequest().query.sort, keys[i]);
            QTRY_VERIFY(!service.daemon.browseQueries.isEmpty());
            QVERIFY(!app.model->browser().libraryFixContext().contains(u"sort"_s));
            for (const auto &query : service.daemon.libraryFixCountQueries)
                QVERIFY(!query.contains(u"sort"_s));
            app.capture(prefix + u"songs-"_s + keys[i]);
        }
        click(*app.window, app.button());
        QTRY_VERIFY(app.menu()->property("visible").toBool());
        app.capture(prefix + u"songs-menu"_s);
        QTest::keyClick(app.window.get(), Qt::Key_Escape);
        QTRY_VERIFY(app.button()->hasActiveFocus());
        for (const auto &view : {u"artists"_s, u"albums"_s}) {
            app.model->selectViewChoice(view);
            QTRY_VERIFY(app.model->loaded() && app.model->hasRows());
            app.verifyLanes();
            app.capture(prefix + view);
            const auto id = app.model->browser().rows().first().id;
            app.model->act(BrowserModel::Open, 0, id);
            QTRY_VERIFY(app.model->inGroup() && app.model->loaded());
            QVERIFY(!app.button());
            QVERIFY(app.model->browser().currentRequest().query.sort.isEmpty());
            app.model->back();
            QTRY_VERIFY(app.model->loaded() && !app.model->inGroup());
        }
        app.model->selectViewChoice(u"playlists"_s);
        QTRY_VERIFY(app.model->loaded());
        QVERIFY(!app.button());
        QVERIFY(app.model->browser().currentRequest().query.sort.isEmpty());
        QVERIFY(app.model->hasRows());
        app.model->act(BrowserModel::Open, 0, app.model->browser().rows().first().id);
        QTRY_VERIFY(app.model->loaded() && app.model->inGroup());
        QVERIFY(!app.button());
        QVERIFY(app.model->browser().currentRequest().query.sort.isEmpty());
        app.model->back();
        QTRY_VERIFY(app.model->loaded() && !app.model->inGroup());
        app.model->selectContentType(u"music-videos"_s);
        app.model->selectViewChoice(u"music-videos"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->hasRows());
        app.verifyLanes();
        app.capture(prefix + u"music-videos"_s);
        auto files = playedFilesFixture();
        service.daemon.setFilesFixture(files);
        app.model->selectViewChoice(u"files"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->rowCount() == 7);
        app.verifyFileNames();
        QVERIFY(!QTest::currentTestFailed());
        app.capture(prefix + u"files-roots"_s);
        service.daemon.setFilesFixture({{QString{}, files.value(FilesDecade)}});
        QSignalSpy fileReset(app.model, &QAbstractItemModel::modelReset);
        app.model->reload();
        QTRY_VERIFY(fileReset.size() > 0 && app.model->loaded() && app.model->rowCount() == 7);
        app.verifyLanes();
        app.verifyFileNames();
        QVERIFY(!QTest::currentTestFailed());
        app.capture(prefix + u"files-mixed"_s);
        app.window->setProperty("page", 0);
        auto *device = app.window->findChild<BrowserModel *>(u"stagingItems"_s);
        QVERIFY(device);
        device->selectTab(u"songs"_s);
        QTRY_VERIFY(device->loaded() && device->hasRows());
        auto *library = app.model;
        app.model = device;
        app.pick(3, true);
        QVERIFY(!QTest::currentTestFailed());
        app.verifyLanes();
        app.capture(prefix + u"ipod-songs"_s);
        device->selectTab(u"artists"_s);
        QTRY_VERIFY(device->loaded() && device->hasRows());
        device->act(BrowserModel::Open, 0, device->browser().rows().first().id);
        QTRY_VERIFY(device->loaded() && device->inGroup());
        QVERIFY(!app.button());
        QVERIFY(device->browser().currentRequest().query.sort.isEmpty());
        device->selectTab(u"playlists"_s);
        QTRY_VERIFY(device->loaded());
        QVERIFY(!app.button());
        QVERIFY(device->browser().currentRequest().query.sort.isEmpty());
        app.model = library;
        service.daemon.setFilesFixture({});
        service.daemon.setPlayFixture(true);
        app.window->setProperty("page", 1);
        app.model->selectContentType(u"music"_s);
        app.model->selectViewChoice(u"songs"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->hasRows());
        for (const auto &row : app.model->browser().rows())
            QVERIFY(row.playsText.isEmpty() && row.playsDetail.isEmpty());
        app.capture(prefix + u"no-plays"_s);
    }

    void fileGeometry_data() { matrix_data(); }
    void fileGeometry() {
        QFETCH(bool, dark);
        QFETCH(QSize, size);
        Service service;
        App app;
        app.show(size, dark);
        QVERIFY(!QTest::currentTestFailed());
        const auto prefix = QString::fromLatin1(QTest::currentDataTag()) + u'-';
        const auto fixtures = playedFilesFixture();
        app.pick(3, true);
        QVERIFY(!QTest::currentTestFailed());
        service.daemon.setFilesFixture(fixtures);
        app.model->selectViewChoice(u"files"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->rowCount() == 7);
        app.verifyFileNames();
        QVERIFY(!QTest::currentTestFailed());
        app.capture(prefix + u"files-roots"_s);
        service.daemon.setFilesFixture({{QString{}, fixtures.value(FilesDecade)}});
        QSignalSpy reset(app.model, &QAbstractItemModel::modelReset);
        app.model->reload();
        QTRY_VERIFY(!reset.isEmpty() && app.model->loaded() && app.model->rowCount() == 7);
        app.verifyFileNames();
        QVERIFY(!QTest::currentTestFailed());
        app.capture(prefix + u"files-mixed"_s);

        // Short/long folders and files together, including the root that used to
        // push the fixed columns beyond the available width at 1100 px.
        auto rows =
            Rows{fixtures.value(QString{}).at(3),
                 filesDirectory(FilesDecade + u"/A"_s, 999, 0, 0, 123000000, 999, true),
                 filesDirectory(FilesDecade + u"/Live recordings from the evening concert"_s, 1, 0,
                                0, 123000000, 0, true),
                 filesLeaf(u"a.mp3"_s, u"Artist"_s, 200, 1230000, u"song"_s),
                 filesLeaf(u"A very long recording name that must wrap within its lane.mp3"_s,
                           u"Artist with a long name"_s, 200, 1230000, u"song"_s)};
        rows = seedFixturePlays(rows);
        service.daemon.setFilesFixture({{QString{}, rows}});
        reset.clear();
        app.model->reload();
        QTRY_VERIFY(!reset.isEmpty() && app.model->loaded() && app.model->rowCount() == 5);
        app.window->contentItem()->forceActiveFocus(Qt::OtherFocusReason);
        QTest::mouseMove(app.window.get(), QPoint(20, 20));
        app.verifyFileGeometry();
        QVERIFY(!QTest::currentTestFailed());
        const auto names = named(app.window->contentItem(), u"fileSystemName"_s);
        for (auto *name : names) {
            auto *row = name;
            while (row && row->metaObject()->indexOfSignal("showRequested()") < 0)
                row = row->parentItem();
            QVERIFY(row);
            const auto center = name->mapRectToScene(name->boundingRect()).center().toPoint();
            QTest::mouseMove(app.window.get(), center);
            QTRY_VERIFY(row->property("reveal").toBool());
            app.verifyFileGeometry();
            QVERIFY(!QTest::currentTestFailed());
            QTest::mouseMove(app.window.get(), QPoint(20, 20));
            QTRY_VERIFY(!row->property("reveal").toBool());
            app.verifyFileGeometry();
            QVERIFY(!QTest::currentTestFailed());
        }
    }

    void failedSaveReloadsStoredOrder() {
        Service service;
        App app;
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        QString revision;
        service.daemon.GetSettings(revision);
        // Change the service before its property notification is delivered to the app.
        QVERIFY(!service.daemon.UpdateSettings(revision, R"({"librarySort":"added"})").isEmpty());
        app.session.setListSort(true, u"most-played"_s);
        QTRY_VERIFY(app.session.notices()->count() > 0);
        QTRY_COMPARE(app.model->sortChoiceIndex(), 1);
        QCOMPARE(app.model->browser().currentRequest().query.sort, u"added"_s);
    }

    void failedReadRetriesSameRevision() {
        Service service;
        QString revision;
        service.daemon.GetSettings(revision);
        QVERIFY(
            !service.daemon.UpdateSettings(revision, R"({"librarySort":"most-played"})").isEmpty());
        service.daemon.failSettingsRead = true;
        App app;
        QSignalSpy replies(&app.connection, &ServiceConnection::intentFinished);
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        QTRY_VERIFY(std::any_of(replies.cbegin(), replies.cend(), [](const auto &reply) {
            return reply.at(2).toString().endsWith(u".Failed");
        }));
        const auto calls = service.daemon.settingsReadCalls;
        service.daemon.failSettingsRead = false;
        emit app.connection.changed(); // A normal update, with no revision change.
        QTRY_VERIFY(service.daemon.settingsReadCalls > calls);
        QTRY_COMPARE(app.session.listSort(true), u"most-played"_s);
        QTRY_COMPARE(app.model->sortChoiceIndex(), 3);
    }

    void pendingSortRead() {
        Service service;
        QString revision;
        service.daemon.GetSettings(revision);
        QVERIFY(
            !service.daemon.UpdateSettings(revision, R"({"librarySort":"most-played"})").isEmpty());
        service.daemon.holdSettingsReads(true);
        const auto before = service.daemon.settingsReadCalls;
        ServiceConnection connection;
        AppSession session(connection);
        connection.start();
        QTRY_COMPARE(service.daemon.heldSettingsReads(), 1);
        for (int i = 0; i < 10; ++i)
            emit connection.changed();
        finishBusTurn(connection);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(service.daemon.settingsReadCalls, before + 1);
        QCOMPARE(service.daemon.heldSettingsReads(), 1);
        QVERIFY(service.daemon.releaseSettingsRead());
        QTRY_COMPARE(session.listSort(true), u"most-played"_s);
        finishBusTurn(connection);
        QCOMPARE(service.daemon.settingsReadCalls, before + 1);
        QCOMPARE(service.daemon.heldSettingsReads(), 0);
    }

    void changedRevisionDuringSortRead() {
        Service service;
        service.daemon.holdSettingsReads(true);
        const auto before = service.daemon.settingsReadCalls;
        ServiceConnection connection;
        AppSession session(connection);
        connection.start();
        QTRY_COMPARE(service.daemon.heldSettingsReads(), 1);
        const auto revision = connection.settingsRevision();
        QVERIFY(!service.daemon.UpdateSettings(revision, R"({"librarySort":"added"})").isEmpty());
        QTRY_VERIFY(connection.settingsRevision() != revision);
        finishBusTurn(connection);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(service.daemon.settingsReadCalls, before + 1);
        QVERIFY(service.daemon.releaseSettingsRead());
        QTRY_COMPARE(service.daemon.settingsReadCalls, before + 2);
        QTRY_COMPARE(service.daemon.heldSettingsReads(), 1);
        QVERIFY(service.daemon.releaseSettingsRead());
        QTRY_COMPARE(session.listSort(true), u"added"_s);
        finishBusTurn(connection);
        QCOMPARE(service.daemon.settingsReadCalls, before + 2);
        QCOMPARE(service.daemon.heldSettingsReads(), 0);
    }

    void pendingSortReadFailure() {
        Service service;
        QString revision;
        service.daemon.GetSettings(revision);
        QVERIFY(
            !service.daemon.UpdateSettings(revision, R"({"librarySort":"most-played"})").isEmpty());
        service.daemon.holdSettingsReads(true);
        const auto before = service.daemon.settingsReadCalls;
        ServiceConnection connection;
        AppSession session(connection);
        connection.start();
        QTRY_COMPARE(service.daemon.heldSettingsReads(), 1);
        QVERIFY(service.daemon.releaseSettingsRead(true));
        finishBusTurn(connection);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(service.daemon.settingsReadCalls, before + 1);
        QCOMPARE(service.daemon.heldSettingsReads(), 0);
        emit connection.changed();
        QTRY_COMPARE(service.daemon.heldSettingsReads(), 1);
        QCOMPARE(service.daemon.settingsReadCalls, before + 2);
        QVERIFY(service.daemon.releaseSettingsRead());
        QTRY_COMPARE(session.listSort(true), u"most-played"_s);
    }

    void manualSortVoidsPendingAnswer() {
        Service service;
        QString revision;
        service.daemon.GetSettings(revision);
        QVERIFY(!service.daemon.UpdateSettings(revision, R"({"librarySort":"added"})").isEmpty());
        service.daemon.holdSettingsReads(true);
        ServiceConnection connection;
        AppSession session(connection);
        connection.start();
        QTRY_COMPARE(service.daemon.heldSettingsReads(), 1);
        const auto revisionBeforeChoice = connection.settingsRevision();
        const auto readsBeforeChoice = service.daemon.settingsReadCalls;
        session.setListSort(true, u"most-played"_s);
        for (int i = 0; i < 10; ++i)
            emit connection.changed();
        finishBusTurn(connection);
        QVERIFY(!QTest::currentTestFailed());
        QTRY_VERIFY(connection.settingsRevision() != revisionBeforeChoice);
        QCOMPARE(service.daemon.heldSettingsReads(), 1);
        QCOMPARE(service.daemon.settingsReadCalls, readsBeforeChoice);
        QVERIFY(service.daemon.releaseSettingsRead()); // Obsolete saved order.
        QTRY_COMPARE(service.daemon.settingsReadCalls, readsBeforeChoice + 1);
        QTRY_COMPARE(service.daemon.heldSettingsReads(), 1);
        QCOMPARE(session.listSort(true), u"most-played"_s);
        // The settings writer patches directly; this is the saved new revision.
        QVERIFY(service.daemon.releaseSettingsRead());
        finishBusTurn(connection);
        QCOMPARE(session.listSort(true), u"most-played"_s);
        QCOMPARE(service.daemon.heldSettingsReads(), 0);
    }

    void playsCapability() {
        Service service;
        App app;
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(app.model->property("showPlays").toBool());
        QVERIFY(!named(app.window->contentItem(), u"playsLane"_s).isEmpty());
        app.model->selectViewChoice(u"artists"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->hasRows());
        app.model->act(BrowserModel::Open, 0, app.model->browser().rows().first().id);
        QTRY_VERIFY(app.model->loaded() && app.model->inGroup());
        QVERIFY(!app.model->canSort());
        QVERIFY(app.model->property("showPlays").toBool());
        QVERIFY(!named(app.window->contentItem(), u"playsLane"_s).isEmpty());
        app.model->back();
        QTRY_VERIFY(app.model->loaded() && !app.model->inGroup());
        service.daemon.setSortOrders({});
        QTRY_VERIFY(!app.model->property("showPlays").toBool());
        QTRY_VERIFY(named(app.window->contentItem(), u"playsLane"_s).isEmpty());
        service.daemon.setFilesFixture(playedFilesFixture());
        app.model->selectViewChoice(u"files"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->hasRows());
        QVERIFY(named(app.window->contentItem(), u"playsLane"_s).isEmpty());
        service.daemon.setSortOrders(iput::daemon::sortOrders());
        QTRY_VERIFY(app.model->property("showPlays").toBool());
        QTRY_VERIFY(!named(app.window->contentItem(), u"playsLane"_s).isEmpty());
    }

    void longestColumnTexts_data() { matrix_data(); }
    void longestColumnTexts() {
        QFETCH(bool, dark);
        QFETCH(QSize, size);
        Service service;
        App app;
        app.show(size, dark);
        QVERIFY(!QTest::currentTestFailed());
        const auto font = named(app.window->contentItem(), u"playsText"_s)
                              .first()
                              ->property("font")
                              .value<QFont>();
        service.daemon.setFilesFixture(
            {{QString{},
              {filesDirectory(FilesDecade + u"/A"_s, 10000, 0, 0, 123000000, 10000, true)}}});
        app.model->selectViewChoice(u"files"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->rowCount() == 1);
        auto *metric = named(app.window->contentItem(), u"fileSystemMetric"_s).value(0);
        QVERIFY(metric);
        QTRY_COMPARE(metric->property("text").toString(), u"10000 need fixing"_s);
        QVERIFY2(metric->property("contentWidth").toReal() <= metric->width(),
                 qPrintable(metric->property("text").toString()));
        const auto smallFont = metric->property("font").value<QFont>();
        QCOMPARE(smallFont.pixelSize(), 14);
        QVERIFY(QFontMetricsF(smallFont).horizontalAdvance(u"10000 need fixing"_s) <=
                metric->width());
        for (const auto &laneFont : {font, smallFont}) {
            QQmlComponent component(&app.engine);
            component.setData("import QtQuick\nimport IPut.App\n"
                              "PlaysLane { width: 120; plays: \"9999999 plays\";"
                              "detail: \"\"; fontSize: 12 }",
                              QUrl());
            std::unique_ptr<QObject> lane(component.create());
            QVERIFY2(lane, qPrintable(component.errorString()));
            qobject_cast<QQuickItem *>(lane.get())->setParentItem(app.window->contentItem());
            lane->setProperty("fontSize", laneFont.pixelSize());
            auto *plays = lane->findChild<QQuickItem *>(u"playsText"_s);
            auto *detail = lane->findChild<QQuickItem *>(u"playsDetail"_s);
            QVERIFY(plays && detail);
            for (const auto &text :
                 {u"Added yesterday"_s, u"Added Sep 2025"_s, u"Sep 30, 2025"_s}) {
                lane->setProperty("detail", text);
                QTRY_COMPARE(detail->property("text").toString(), text);
                QTRY_VERIFY2(detail->property("contentWidth").toReal() <= detail->width(),
                             qPrintable(text));
            }
            QTRY_VERIFY(plays->property("contentWidth").toReal() <= plays->width());
        }
    }

    void reviewCaptures_data() {
        QTest::addColumn<bool>("dark");
        QTest::newRow("light") << false;
        QTest::newRow("dark") << true;
    }
    void reviewCaptures() {
        QFETCH(bool, dark);
        Service service;
        const auto old =
            QDateTime(QDate(2025, 9, 30), QTime(12, 0), Qt::LocalTime).toSecsSinceEpoch();
        service.daemon.setPlayFixture(false, old);
        App app;
        app.show({1280, 800}, dark);
        QVERIFY(!QTest::currentTestFailed());
        app.pick(1, false);
        QVERIFY(!QTest::currentTestFailed());
        for (const auto &row : app.model->browser().rows())
            QCOMPARE(row.playsDetail, u"Added Sep 2025"_s);
        app.verifyLanes();
        QVERIFY(!QTest::currentTestFailed());
        const auto prefix = QString::fromLatin1(QTest::currentDataTag()) + u"-1280x800-"_s;
        app.capture(prefix + u"review-added"_s);
        auto fixtures = playedFilesFixture();
        auto &rows = fixtures[QString{}];
        rows[2].insert(u"needsFixCount"_s, 1000u);
        service.daemon.setFilesFixture(fixtures);
        app.model->selectViewChoice(u"files"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->rowCount() == 7);
        const auto metrics = named(app.window->contentItem(), u"fileSystemMetric"_s);
        QVERIFY(std::any_of(metrics.cbegin(), metrics.cend(), [](const auto *metric) {
            return metric->property("text").toString() == u"1000 need fixing"_s;
        }));
        for (auto *metric : metrics)
            QVERIFY(metric->property("contentWidth").toReal() <= metric->width());
        app.capture(prefix + u"review-files"_s);
    }

    void persistenceAndOldService() {
        Service service;
        {
            App app;
            app.show({1280, 800});
            QVERIFY(!QTest::currentTestFailed());
            app.pick(3, false);
            app.session.setListSort(false, u"last-played"_s);
            QString revision;
            QTRY_VERIFY(QJsonDocument::fromJson(service.daemon.GetSettings(revision).toUtf8())
                            .object()
                            .value(u"librarySort"_s)
                            .toString() == u"most-played"_s);
            QTRY_VERIFY(QJsonDocument::fromJson(service.daemon.GetSettings(revision).toUtf8())
                            .object()
                            .value(u"deviceSort"_s)
                            .toString() == u"last-played"_s);
        }
        {
            App app;
            app.show({1100, 600});
            QVERIFY(!QTest::currentTestFailed());
            QTRY_COMPARE(app.model->sortChoiceIndex(), 3);
            QCOMPARE(app.session.listSort(false), u"last-played"_s);
            QCOMPARE(app.model->browser().currentRequest().query.sort, u"most-played"_s);
            service.daemon.setSortOrders({});
            QTRY_VERIFY(!app.model->canSort());
            QVERIFY(!app.button());
            QTRY_VERIFY(app.model->loaded());
            QVERIFY(app.model->browser().currentRequest().query.sort.isEmpty());
        }
        service.daemon.browseQueries.clear();
        {
            App app;
            app.show({1280, 800});
            QVERIFY(!QTest::currentTestFailed());
            QVERIFY(!app.button());
            QVERIFY(!service.daemon.browseQueries.isEmpty());
            for (const auto &query : service.daemon.browseQueries)
                QVERIFY(!query.contains(u"sort"_s));
        }
    }
};

QTEST_MAIN(PlaySortTest)
#include "tst_play_sorts.moc"
