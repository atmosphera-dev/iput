// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"
#include "app-icon.h"
#include "app-session.h"
#include "browser-model.h"
#include "chooser-bridge.h"
#include "device-artwork.h"
#include "files-view-fixture.h"
#include "iput-dbus-contract.h"
#include "media/ffmpeg_fixture.h"
#include "qml-warning-test.h"
#include "settings-bridge.h"
#include "video-surface.h"

#include <QDBusMetaType>
#include <QAccessible>
#include <QDBusVirtualObject>
#include <QGuiApplication>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlProperty>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

using namespace Qt::StringLiterals;
using namespace iput::test;

namespace {
class FileManagerProbe : public QDBusVirtualObject {
public:
    QList<QPair<QString, QStringList>> calls;
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message, const QDBusConnection &connection) override {
        calls.append({message.member(), qdbus_cast<QStringList>(message.arguments().value(0))});
        return connection.send(message.createReply());
    }
};

class AppFiles : public QQmlAbstractUrlInterceptor {
    QUrl intercept(const QUrl &url, DataType) override {
        constexpr QLatin1StringView module("/qt/qml/IPut/App/");
        if (url.scheme() == u"qrc" && url.path().startsWith(module))
            return QUrl::fromLocalFile(
                u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, url.path().mid(module.size())));
        return url;
    }
};

QList<QQuickItem *> visibleItems(QQuickItem *root, const QString &name) {
    QList<QQuickItem *> found;
    if (!root || !root->isVisible())
        return found;
    if (root->objectName() == name)
        found.append(root);
    for (auto *child : root->childItems())
        found.append(visibleItems(child, name));
    return found;
}

QQuickItem *named(QQuickItem *root, const QString &name) {
    return visibleItems(root, name).value(0);
}

QRectF scene(const QQuickItem *item) {
    return item->mapRectToScene(item->boundingRect());
}

void click(QQuickWindow &window, QQuickItem *item) {
    QVERIFY(item);
    QTRY_VERIFY(item->isVisible() && item->isEnabled());
    const auto center = scene(item).center().toPoint();
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, center,
                      QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
}

struct App {
    App() {
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
    }
    ~App() {
        window.reset();
        bus.unregisterService(iput::dbus::Service);
        QDBusConnection::disconnectFromBus(u"files-view-daemon"_s);
    }
    void show(QSize size, const QMap<QString, Rows> &fixture = filesViewFixture()) {
        QVERIFY(daemon.start(u"idle"_s));
        // These deliberately ordered fixtures exercise reload/focus on older services.
        // tst_play_sorts covers the enabled sort contract and its rendered order.
        daemon.setSortOrders({});
        daemon.setFilesFixture(fixture);
        QVERIFY(bus.registerService(iput::dbus::Service));
        QQmlComponent component(&engine, u"IPut.App"_s, u"Main"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        window.reset(qobject_cast<QQuickWindow *>(component.create()));
        QVERIFY2(window, qPrintable(component.errorString()));
        window->resize(size);
        connection.start();
        QTRY_VERIFY(session.loaded());
        window->setProperty("page", 1);
        model = window->findChild<BrowserModel *>(u"libraryItems"_s);
        QVERIFY(model);
        QTRY_VERIFY(model->loaded());
        QTRY_COMPARE(model->view(), u"files"_s);
        QTRY_COMPARE(model->rowCount(), 7);
        QTRY_COMPARE(visibleItems(window->contentItem(), u"fileSystemName"_s).size(), 7);
        window->requestActivate();
        QTRY_VERIFY(window->isActive());
    }
    void mixed() {
        click(*window, named(row(2), u"fileSystemName"_s));
        QTRY_VERIFY(model->loaded());
        QTRY_COMPARE(model->rowCount(), 2);
        click(*window, named(row(0), u"fileSystemName"_s));
        QTRY_VERIFY(model->loaded());
        QTRY_COMPARE(model->rowCount(), 7);
        QTRY_COMPARE(visibleItems(window->contentItem(), u"fileSystemName"_s).size(), 7);
    }
    QQuickItem *row(int index) {
        auto *item = visibleItems(window->contentItem(), u"fileSystemName"_s).value(index);
        while (item && item->metaObject()->indexOfSignal("showRequested()") < 0)
            item = item->parentItem();
        return item;
    }
    void focus(int index) {
        row(index)->forceActiveFocus(Qt::TabFocusReason);
        QTest::mouseMove(window.get(), QPoint(20, 20));
    }
    // The mouse leaves the list. After opening a folder, no row has focus then either.
    void rest() {
        window->contentItem()->forceActiveFocus(Qt::OtherFocusReason);
        QTest::mouseMove(window.get(), QPoint(20, 20));
    }
    // The daemon has new rows for the open folder.
    void reload(const QMap<QString, Rows> &fixture) {
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        daemon.setFilesFixture(fixture);
        emit daemon.LibraryChanged();
        QTRY_VERIFY(resets.size() > 0 && model->loaded());
        QTRY_VERIFY(row(int(model->rowCount()) - 1));
    }
    static QQuickItem *list(QQuickItem *row) {
        while (row && !row->inherits("QQuickListView"))
            row = row->parentItem();
        return row;
    }
    QQuickItem *coverRow(const QString &id) {
        const auto &meta = BrowserRow::staticMetaObject;
        const auto ids = meta.property(meta.indexOfProperty("id"));
        for (auto *row : visibleItems(window->contentItem(), u"browserItemRow"_s)) {
            const auto entry = qvariant_cast<BrowserRow>(row->property("entry"));
            if (ids.readOnGadget(&entry).toString() == id)
                return row;
        }
        return nullptr;
    }
    QQuickItem *play(int index) { return named(row(index), u"fileSystemPlay"_s); }
    void capture(const QString &frame) {
        const auto directory = qEnvironmentVariable("IPUT_FF_CAPTURE_DIR");
        if (directory.isEmpty())
            return;
        QVERIFY(QDir().mkpath(directory));
        QTest::qWait(250);
        const auto image = window->grabWindow();
        QCOMPARE(image.size(), QSize(1280, 800));
        QVERIFY(image.save(QDir(directory).filePath(frame + u".png"_s)));
    }
    QDBusConnection bus =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"files-view-daemon"_s);
    FakeService daemon{bus};
    IPut::Client::ServiceConnection connection{QDBusConnection::sessionBus()};
    AppSession session{connection};
    AppFiles files;
    QQmlEngine engine;
    std::unique_ptr<QQuickWindow> window;
    BrowserModel *model = nullptr;
};

const auto LongName = u"Машина времени и Андрей Макаревич - Пятьдесят лет на сцене (юбилейный "
                      "концерт) - 07 - Поворот (концертная запись, 1999).flac"_s;
const auto Unreadable = u"Library file cannot be read"_s;

// The mixed folder with real media: 2 and 4 are songs, 3 is a video, 6 is a song that can't be
// read, 0 and 1 are folders, 5 is a playlist.
QMap<QString, Rows> playableFixture(const QString &song, const QString &video) {
    auto fixture = filesViewFixture();
    auto &rows = fixture[FilesDecade];
    rows[2] = filesLeaf(LongName, u"Машина времени"_s, 412, 48000000, u"song"_s);
    rows[2].insert(u"previewPath"_s, song);
    rows[3].insert(u"previewPath"_s, video);
    rows[4].insert(u"previewPath"_s, song);
    rows[6].insert(u"available"_s, false);
    rows[6].insert(u"state"_s, u"unreadable"_s);
    rows[6].insert(u"reason"_s, Unreadable);
    for (const auto &action : {u"canEdit"_s, u"canFix"_s, u"canTrash"_s})
        rows[6].insert(action, false);
    return fixture;
}

// What Tab can reach in a row right now.
QList<QQuickItem *> focusableControls(QQuickItem *root) {
    QList<QQuickItem *> found;
    for (auto *child : root->childItems()) {
        if (!child->isVisible())
            continue;
        if (child->activeFocusOnTab() && child->isEnabled())
            found.append(child);
        found.append(focusableControls(child));
    }
    return found;
}

QString glyphName(const QQuickItem *button) {
    return button->property("glyph").toUrl().fileName();
}

QString accessibleName(QObject *item) {
    auto *accessible = QAccessible::queryAccessibleInterface(item);
    return accessible ? accessible->text(QAccessible::Name) : QString();
}
} // namespace

class FilesViewTest : public QmlWarningTest {
    Q_OBJECT
private:
    QTemporaryDir m_media;
    QString m_song, m_otherSong, m_video;
    void openPlayable(App &app, QSize size) {
        app.show(size, playableFixture(m_song, m_video));
        QVERIFY(!QTest::currentTestFailed());
        app.mixed();
        QVERIFY(!QTest::currentTestFailed());
        app.rest();
        for (const int media : {2, 3, 4, 6})
            QVERIFY2(app.play(media), "a song or video has no visible Play button");
    }
    void setUpTestCase() override {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        qmlRegisterTypesAndRevisions<
            AccentBridge, iput::app::AppIcon, AppSession, BrowserModel, BrowserActions, BrowserRow,
            ChooserBridge, ChooserControl, ChoiceCatalog, ColorSelection, DeviceArtwork,
            DeviceHandle, DeviceListModel, EditDraft, NoticeModel, SaveDraft, PlaylistDraft,
            SettingsPanel, PreviewPlayer, SetupWizard, StatusModel, iput::preview::VideoSurface>(
            "IPut.App", 1);
        qmlRegisterModule("IPut.App", 1, 0);
        QVERIFY(m_media.isValid());
        m_song = m_media.filePath(u"song.wav"_s);
        m_video = m_media.filePath(u"video.mp4"_s);
        QByteArray error;
        QVERIFY2(ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=60"_s, m_song}, error),
                 error.constData());
        m_otherSong = m_media.filePath(u"other.wav"_s);
        QVERIFY2(ffmpeg({u"-f"_s, u"lavfi"_s, u"-i"_s, u"sine=duration=5"_s, m_otherSong}, error),
                 error.constData());
        QVERIFY2(videoFixture(m_video, error), error.constData());
    }
private slots:
    void rowPresentation() {
        IPut::Client::Item item;
        item.kind = u"directory"_s;
        item.title = u"Album"_s;
        item.needsFixCount = 1;
        QCOMPARE(BrowserRow(item, {}).fileSystemMetric(), u"1 needs fixing"_s);
        item.needsFixCount = 3;
        QCOMPARE(BrowserRow(item, {}).fileSystemMetric(), u"3 need fixing"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemSize(), u"0 B"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemSubtitle(), u"Empty folder"_s);
        item.count = 4;
        item.subtitle = u"3 songs, 1 playlist"_s;
        QCOMPARE(BrowserRow(item, {}).fileSystemSubtitle(), u"3 songs \u00b7 1 playlist"_s);
        item.available = false;
        QCOMPARE(BrowserRow(item, {}).fileSystemGlyph(), u"folder-off"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemSubtitle(), u"Offline"_s);
        item.reason = u"Permission denied"_s;
        QCOMPARE(BrowserRow(item, {}).fileSystemSubtitle(), u"Permission denied"_s);
        QVERIFY(BrowserRow(item, {}).fileSystemMetric().isEmpty());
        QVERIFY(BrowserRow(item, {}).fileSystemSize().isEmpty());
        item.available = true;
        item.kind = u"playlist"_s;
        item.count = 16;
        item.fileName = u"set.m3u8"_s;
        QCOMPARE(BrowserRow(item, {}).fileSystemName(), u"set.m3u8"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemMetric(), u"16 tracks"_s);
        QCOMPARE(BrowserRow(item, {}).fileSystemGlyph(), u"playlist"_s);
        item.kind = u"song"_s;
        QCOMPARE(BrowserRow(item, {}).fileSystemGlyph(), u"music"_s);
        item.video = true;
        QCOMPARE(BrowserRow(item, {}).fileSystemGlyph(), u"movie"_s);
    }
    void previewPresentation() {
        IPut::Client::Item item;
        item.fileName = u"set.flac"_s;
        for (const auto &kind : {u"directory"_s, u"playlist"_s, u"folder"_s}) {
            item.kind = kind;
            QVERIFY(!BrowserRow(item, {}).media());
        }
        for (const auto &kind : {u"song"_s, u"music-video"_s}) {
            item.kind = kind;
            QVERIFY(BrowserRow(item, {}).media());
        }
        QCOMPARE(BrowserRow(item, {}).previewLabel(false), u"Play - set.flac"_s);
        QCOMPARE(BrowserRow(item, {}).previewLabel(true), u"Pause - set.flac"_s);
        item.reason = u"Library file is missing"_s;
        QCOMPARE(BrowserRow(item, {}).previewLabel(false), u"Library file is missing"_s);
        item.canPreview = true;
        QCOMPARE(BrowserRow(item, {}).previewLabel(false), u"Play - set.flac"_s);
    }
    void cleanFixActionExplainsWhyItIsDisabled() {
        App app;
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        app.focus(5); // An empty folder still supports Fix.
        auto *fix = named(app.row(5), u"fileSystemFix"_s);
        QVERIFY(fix);
        QVERIFY(!fix->isEnabled());
        QCOMPARE(fix->property("tooltip").toString(), u"Nothing to fix"_s);
        auto *accessible = QAccessible::queryAccessibleInterface(fix);
        QVERIFY(accessible);
        QCOMPARE(accessible->text(QAccessible::Description), u"Nothing to fix"_s);
        QTest::mouseMove(app.window.get(), scene(fix).center().toPoint());
        auto *tip = fix->findChild<QObject *>(u"appToolTip"_s);
        QVERIFY(tip);
        QTRY_VERIFY(tip->property("visible").toBool());
        QCOMPARE(tip->property("text").toString(), u"Nothing to fix"_s);
        app.mixed();
        QVERIFY(!QTest::currentTestFailed());
        app.focus(3); // A clean music video follows the same policy.
        fix = named(app.row(3), u"fileSystemFix"_s);
        QVERIFY(fix && !fix->isEnabled());
        QCOMPARE(fix->property("tooltip").toString(), u"Nothing to fix"_s);
        app.focus(4);
        fix = named(app.row(4), u"fileSystemFix"_s);
        QVERIFY(fix && fix->isEnabled());
        accessible = QAccessible::queryAccessibleInterface(fix);
        QVERIFY(accessible);
        QVERIFY(accessible->text(QAccessible::Description).isEmpty());
    }

    void playButtonIsAlwaysThereForMedia_data() { browser_data(); }
    void playButtonIsAlwaysThereForMedia() {
        QFETCH(QSize, size);
        App app;
        openPlayable(app, size);
        QVERIFY(!QTest::currentTestFailed());
        for (const int folderOrPlaylist : {0, 1, 5})
            QVERIFY(!app.play(folderOrPlaylist));
        const auto column = scene(app.play(2));
        const auto metricEdge = scene(named(app.row(0), u"fileSystemMetric"_s)).right();
        QVERIFY(metricEdge <= column.left());
        for (int i = 0; i < 7; ++i) {
            auto *row = app.row(i);
            QVERIFY(!named(row, u"fileSystemShow"_s)); // The other actions still wait.
            QCOMPARE(scene(named(row, u"fileSystemMetric"_s)).right(), metricEdge);
            const auto *name = named(row, u"fileSystemName"_s);
            QVERIFY(!name->property("truncated").toBool());
            QVERIFY(scene(name).right() <= scene(named(row, u"fileSystemMetric"_s)).left());
            QVERIFY(scene(row).contains(scene(name)));
        }
        for (const int media : {2, 3, 4, 6}) {
            const auto button = scene(app.play(media));
            QCOMPARE(button.size(), QSizeF(36, 36));
            QCOMPARE(button.left(), column.left());
            QVERIFY(qAbs(button.center().y() - scene(app.row(media)).center().y()) <= 0.5);
            QCOMPARE(glyphName(app.play(media)), u"i-player-play.svg"_s);
        }
        const auto name = u"Play - 10 - Город золотой.flac"_s;
        QCOMPARE(app.play(4)->property("tooltip").toString(), name);
        QCOMPARE(accessibleName(app.play(4)), name);
        // Play comes first; revealing the others moves nothing.
        app.focus(4);
        QTRY_VERIFY(named(app.row(4), u"fileSystemShow"_s));
        QCOMPARE(scene(app.play(4)).left(), column.left());
        const auto show = scene(named(app.row(4), u"fileSystemShow"_s));
        const auto edit = scene(named(app.row(4), u"fileSystemEdit"_s));
        const auto trash = scene(named(app.row(4), u"fileSystemTrash"_s));
        QCOMPARE(show.left() - column.right(), edit.left() - show.right());
        app.focus(5); // Fewer actions end at the same place.
        QTRY_VERIFY(named(app.row(5), u"fileSystemTrash"_s));
        QCOMPARE(scene(named(app.row(5), u"fileSystemTrash"_s)).left(), trash.left());
    }
    void playButtonStartsAndPausesThePreview() {
        App app;
        openPlayable(app, {1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        auto *preview = app.model->preview();
        click(*app.window, app.play(4));
        QTRY_VERIFY(app.model->audioPreviewActive() && preview->playing());
        QCOMPARE(app.model->previewIndex(), 4);
        app.rest();
        QCOMPARE(glyphName(app.play(4)), u"i-player-pause.svg"_s);
        QCOMPARE(accessibleName(app.play(4)), u"Pause - 10 - Город золотой.flac"_s);
        for (const int other : {2, 3, 6})
            QCOMPARE(glyphName(app.play(other)), u"i-player-play.svg"_s);
        click(*app.window, app.play(4));
        QTRY_VERIFY(!preview->playing());
        QCOMPARE(glyphName(app.play(4)), u"i-player-play.svg"_s);
        QCOMPARE(app.model->previewIndex(), 4);

        // Focus stays on Play although the list makes its row the current one.
        app.play(2)->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(app.play(2)->hasActiveFocus());
        QVERIFY(app.play(2)->property("visualFocus").toBool());
        QTest::keyClick(app.window.get(), Qt::Key_Return);
        QTRY_VERIFY(app.model->previewIndex() == 2 && preview->playing());
        QCOMPARE(glyphName(app.play(2)), u"i-player-pause.svg"_s);
        QTest::keyClick(app.window.get(), Qt::Key_Space);
        QTRY_VERIFY(!preview->playing());
        QTest::keyClick(app.window.get(), Qt::Key_Space);
        QTRY_VERIFY(preview->playing());
        QCOMPARE(app.model->previewIndex(), 2);
        for (const auto *device : app.daemon.findChildren<FakeDevice *>())
            QVERIFY(device->stageRequests.isEmpty()); // Enter played it, and added nothing.

        // The type icon keeps working.
        const auto row = scene(app.row(4));
        QTest::mouseClick(app.window.get(), Qt::LeftButton, Qt::NoModifier,
                          QPoint(int(row.left()) + 24, int(row.center().y())));
        QTRY_VERIFY(app.model->previewIndex() == 4 && preview->playing());
        QCOMPARE(glyphName(app.play(4)), u"i-player-pause.svg"_s);

        click(*app.window, app.play(3));
        QTRY_VERIFY(app.model->videoPreviewActive());
        QCOMPARE(app.model->previewIndex(), 3);
        app.model->closeVideoPreview();
    }
    void playButtonExplainsWhyAFileCannotBePlayed() {
        App app;
        openPlayable(app, {1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        auto *play = app.play(6);
        QVERIFY(!play->isEnabled());
        // Dimmed, not the grey disabled box.
        QVERIFY(play->property("usesNormalFaceColors").toBool());
        QVERIFY(play->property("faceOpacity").toReal() < 1);
        QCOMPARE(play->property("tooltip").toString(), Unreadable);
        QCOMPARE(accessibleName(play), Unreadable);
        const auto center = scene(play).center().toPoint();
        QTest::mouseMove(app.window.get(), center);
        auto *tip = play->findChild<QObject *>(u"appToolTip"_s);
        QVERIFY(tip);
        QTRY_VERIFY(tip->property("visible").toBool());
        QCOMPARE(tip->property("text").toString(), Unreadable);
        QVERIFY(!app.row(6)->property("reveal").toBool());
        QTest::mouseClick(app.window.get(), Qt::LeftButton, Qt::NoModifier, center);
        QTest::qWait(100);
        QCOMPARE(app.model->previewIndex(), -1);
        QVERIFY(app.model->preview()->session().source().isEmpty());
    }
    void reloadKeepsTheFocusedControlOfAFile_data() {
        QTest::addColumn<int>("index");
        QTest::addColumn<int>("controls");
        QTest::newRow("folder") << 0 << 5;   // Show, Fix, Remove, Delete, Add
        QTest::newRow("video") << 3 << 6;    // Play, Show, Edit, Remove, Delete, Add
        QTest::newRow("song") << 4 << 7;     // Play, Show, Edit, Fix, Remove, Delete, Add
        QTest::newRow("playlist") << 5 << 4; // Show, Remove, Delete, Add
    }
    void reloadKeepsTheFocusedControlOfAFile() {
        QFETCH(int, index);
        QFETCH(int, controls);
        App app;
        openPlayable(app, {1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        auto fixture = playableFixture(m_song, m_video);
        for (int i = 0; i < controls; ++i) {
            app.focus(index);
            const auto before = focusableControls(app.row(index));
            QCOMPARE(before.size(), controls);
            before[i]->forceActiveFocus(Qt::TabFocusReason);
            QVERIFY(before[i]->hasActiveFocus());
            const auto name = accessibleName(before[i]);
            fixture[FilesDecade][6].insert(u"sizeBytes"_s, 1000000 * (i + 1));
            app.reload(fixture);
            QVERIFY(!QTest::currentTestFailed());
            auto *focused = app.window->activeFocusItem();
            QVERIFY(focused);
            QCOMPARE(accessibleName(focused), name);
            QVERIFY(app.row(index)->isAncestorOf(focused));
            QVERIFY(focused->property("visualFocus").toBool());
        }
    }
    void reloadFollowsTheRowOrReturnsToTheList() {
        App app;
        openPlayable(app, {1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        auto fixture = playableFixture(m_song, m_video);
        auto &rows = fixture[FilesDecade];
        app.focus(4);
        named(app.row(4), u"fileSystemEdit"_s)->forceActiveFocus(Qt::TabFocusReason);
        rows.prepend(filesDirectory(FilesDecade + u"/Алиса"_s, 3, 0, 0, 9000000));
        app.reload(fixture);
        QVERIFY(!QTest::currentTestFailed());
        auto *edit = named(app.row(5), u"fileSystemEdit"_s);
        QVERIFY(edit && edit->hasActiveFocus());
        QCOMPARE(accessibleName(edit), u"Edit 10 - Город золотой.flac"_s);
        QCOMPARE(app.model->rowAfterReload(4), 5);
        QCOMPARE(app.model->rowAfterReload(-1), -1);
        QCOMPARE(app.model->rowAfterReload(99), -1);

        // The control is gone: its row has the focus.
        rows[5].insert(u"canEdit"_s, false);
        app.reload(fixture);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(app.row(5)->property("highlighted").toBool());
        QVERIFY(focusableControls(app.row(5)).size() > 0);
        for (const auto *control : focusableControls(app.row(5)))
            QVERIFY(!control->hasActiveFocus());

        // The row is gone: the list has the focus.
        named(app.row(5), u"fileSystemShow"_s)->forceActiveFocus(Qt::TabFocusReason);
        rows.removeAt(5);
        app.reload(fixture);
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(app.list(app.row(5))->hasActiveFocus());
        for (int i = 0; i < rows.size(); ++i)
            for (const auto *control : focusableControls(app.row(i)))
                QVERIFY(!control->hasActiveFocus());
    }
    void reloadKeepsTheFocusedControlOfACoverRow() {
        App app;
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(app.daemon.setPreviewFiles(m_song, {}));
        app.model->selectContentType(u"music"_s);
        app.model->selectViewChoice(u"songs"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->view() == u"songs"_s);
        const auto coverRow = [&app](const QString &id) { return app.coverRow(id); };
        const auto &songs = app.model->browser().rows();
        const auto song = std::find_if(songs.cbegin(), songs.cend(),
                                       [](const auto &item) { return item.canPreview; });
        QVERIFY(song != songs.cend());
        const auto id = song->id;
        // Another row stays the current one: focus and selection are separate here.
        auto *list = app.list(coverRow(id));
        QVERIFY(list);
        const int current = song == songs.cbegin() ? 1 : 0;
        list->setProperty("currentIndex", current);
        QTest::mouseMove(app.window.get(), QPoint(20, 20));
        coverRow(id)->forceActiveFocus(Qt::TabFocusReason);
        const auto controls = focusableControls(coverRow(id)).size();
        QVERIFY(controls >= 3); // Play on the cover, and actions.
        for (int i = 0; i < controls; ++i) {
            coverRow(id)->forceActiveFocus(Qt::TabFocusReason);
            auto *before = focusableControls(coverRow(id)).value(i);
            QVERIFY(before);
            before->forceActiveFocus(Qt::TabFocusReason);
            const auto name = accessibleName(before);
            QSignalSpy resets(app.model, &QAbstractItemModel::modelReset);
            QVERIFY(app.daemon.setPreviewFiles(i % 2 ? m_song : m_otherSong, {}));
            emit app.daemon.LibraryChanged();
            QTRY_VERIFY(resets.size() > 0 && app.model->loaded());
            QVERIFY(coverRow(id));
            auto *focused = app.window->activeFocusItem();
            QVERIFY(focused);
            QCOMPARE(accessibleName(focused), name);
            QVERIFY(coverRow(id)->isAncestorOf(focused));
            QCOMPARE(list->property("currentIndex").toInt(), current);
        }
    }
    void reloadWithoutTheControlStaysOnItsCoverRow() {
        App app;
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        app.model->selectContentType(u"music"_s);
        app.model->selectViewChoice(u"songs"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->view() == u"songs"_s);
        const auto &songs = app.model->browser().rows();
        QList<int> addable;
        for (int i = 0; i < songs.size() && addable.size() < 2; ++i)
            if (songs[i].add)
                addable.append(i);
        QCOMPARE(addable.size(), 2);
        const int current = addable[0], focused = addable[1];
        const auto id = songs[focused].id;
        auto *list = app.list(app.coverRow(id));
        QVERIFY(list);
        list->setProperty("currentIndex", current);
        QTest::mouseMove(app.window.get(), QPoint(20, 20));
        app.coverRow(id)->forceActiveFocus(Qt::TabFocusReason);
        const auto addButton = [&]() -> QQuickItem * {
            for (auto *control : focusableControls(app.coverRow(id)))
                if (accessibleName(control) == app.model->device()->addText())
                    return control;
            return nullptr;
        };
        QVERIFY(addButton());
        addButton()->forceActiveFocus(Qt::TabFocusReason);
        const auto staged = [&] {
            QStringList ids;
            for (const auto *device : app.daemon.findChildren<FakeDevice *>())
                for (const auto &request : device->stageRequests)
                    ids += request;
            return ids;
        };
        // Adding the song takes its Add button away. The next Enter must not add another song.
        QTest::keyClick(app.window.get(), Qt::Key_Return);
        QTRY_COMPARE(staged(), QStringList{id});
        QTRY_VERIFY(app.model->loaded() && app.coverRow(id) && !addButton());
        QTRY_COMPARE(list->property("currentIndex").toInt(), focused);
        QVERIFY(app.coverRow(id)->property("highlighted").toBool());
        QTest::keyClick(app.window.get(), Qt::Key_Return);
        QTest::qWait(100);
        QCOMPARE(staged(), QStringList{id});
        QCOMPARE(list->property("currentIndex").toInt(), focused);
    }
    void reloadGivesFocusBackOnlyToACertainRow() {
        App app;
        openPlayable(app, {1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        auto fixture = playableFixture(m_song, m_video);
        auto &rows = fixture[FilesDecade];
        const auto controlHasFocus = [&] {
            for (int i = 0; i < app.model->rowCount(); ++i)
                for (const auto *control : focusableControls(app.row(i)))
                    if (control->hasActiveFocus())
                        return true;
            return false;
        };
        // One row became two: either could be it.
        app.play(4)->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(controlHasFocus());
        rows[6] = rows[4];
        app.reload(fixture);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(app.model->rowAfterReload(4), -1);
        QVERIFY(app.list(app.row(0))->hasActiveFocus() && !controlHasFocus());

        // The same rows in the same order: the second copy is still the second copy.
        app.play(6)->forceActiveFocus(Qt::TabFocusReason);
        rows[5].insert(u"sizeBytes"_s, 3000);
        app.reload(fixture);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(app.model->rowAfterReload(6), 6);
        QVERIFY(app.play(6)->hasActiveFocus());

        // A new row before the copies, or a copy that left: no telling which one had the focus.
        rows.prepend(filesDirectory(FilesDecade + u"/Алиса"_s, 3, 0, 0, 9000000));
        app.reload(fixture);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(app.model->rowAfterReload(6), -1);
        QVERIFY(app.list(app.row(0))->hasActiveFocus() && !controlHasFocus());
        app.play(7)->forceActiveFocus(Qt::TabFocusReason);
        rows.removeAt(5);
        app.reload(fixture);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(app.model->rowAfterReload(7), -1);
        QVERIFY(app.list(app.row(0))->hasActiveFocus() && !controlHasFocus());
    }
    void coverRowsKnowWhichRowPlays() {
        App app;
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        QVERIFY(app.daemon.setPreviewFiles(m_song, {}));
        app.model->selectContentType(u"music"_s);
        app.model->selectViewChoice(u"songs"_s);
        QTRY_VERIFY(app.model->loaded() && app.model->view() == u"songs"_s);
        const auto &rows = app.model->browser().rows();
        const auto song = std::find_if(rows.cbegin(), rows.cend(),
                                       [](const auto &item) { return item.canPreview; });
        QVERIFY(song != rows.cend());
        app.model->requestPreview(int(song - rows.cbegin()), song->id);
        QTRY_VERIFY(app.model->audioPreviewActive() && app.model->preview()->playing());
        const auto delegates = visibleItems(app.window->contentItem(), u"browserItemRow"_s);
        const auto playing = [&](const char *property) {
            return std::count_if(delegates.cbegin(), delegates.cend(), [property](const auto *row) {
                return row->property(property).toBool();
            });
        };
        QCOMPARE(playing("previewPlaying"), 1);
        QCOMPARE(playing("previewActive"), 1);
        app.model->toggleAudioPreview();
        QTRY_COMPARE(playing("previewPlaying"), 0);
        QCOMPARE(playing("previewActive"), 1);
    }

    void browser_data() {
        QTest::addColumn<QSize>("size");
        QTest::newRow("1280x800") << QSize(1280, 800);
        QTest::newRow("1100x600") << QSize(1100, 600);
    }
    void browser() {
        QFETCH(QSize, size);
        App app;
        app.show(size);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(app.model->breadcrumbScopeTitle(), u"All folders"_s);
        QTRY_COMPARE(app.model->libraryFixViewCount(), 17u);
        QTRY_COMPARE(app.model->libraryFixAllCount(), 17u);
        QVERIFY(app.model->canFixLibraryView() && app.model->canFixLibraryAll());
        QVERIFY(!named(app.window->contentItem(), u"libraryOpenFolder"_s));
        app.focus(2);
        QVERIFY(named(app.row(2), u"fileSystemRemove"_s));
        QVERIFY(!named(app.row(2), u"fileSystemTrash"_s));
        app.focus(5);
        QVERIFY(!named(app.row(5), u"fileSystemAdd"_s));
        QVERIFY(named(app.row(5), u"fileSystemRemove"_s));
        QVERIFY(!named(app.row(5), u"fileSystemTrash"_s));
        QCOMPARE(visibleItems(app.window->contentItem(), u"libraryType-music"_s).size(), 1);
        QCOMPARE(visibleItems(app.window->contentItem(), u"libraryType-music-videos"_s).size(), 1);
        app.model->selectContentType(u"music-videos"_s);
        QTRY_VERIFY(app.model->loaded());
        QCOMPARE(app.model->view(), u"files"_s);
        app.mixed();
        QVERIFY(!QTest::currentTestFailed());
        QTRY_COMPARE(app.model->libraryFixViewCount(), 5u);
        QTRY_COMPARE(app.model->libraryFixAllCount(), 17u);
        app.focus(2);
        QVERIFY(!named(app.row(2), u"fileSystemAdd"_s));
        QVERIFY(named(app.row(2), u"fileSystemShow"_s));
        QVERIFY(named(app.row(2), u"fileSystemTrash"_s));
        QVERIFY(!named(app.row(2), u"fileSystemRemove"_s));
        click(*app.window, named(app.row(2), u"fileSystemName"_s));
        QTRY_VERIFY(app.model->loaded() && app.model->empty());
        QVERIFY(named(app.window->contentItem(), u"filesEmptyState"_s));
        click(*app.window, named(app.window->contentItem(), u"libraryBack"_s));
        QTRY_VERIFY(app.model->loaded() && app.model->rowCount() == 7);
        QCOMPARE(app.model->breadcrumbTrail().size(), 2);
        QCOMPARE(app.model->breadcrumbTrail().last().toMap().value(u"title"_s).toString(),
                 u"1980s"_s);
        FileManagerProbe fileManager;
        QVERIFY(app.bus.registerService(u"org.freedesktop.FileManager1"_s));
        QVERIFY(app.bus.registerVirtualObject(u"/org/freedesktop/FileManager1"_s, &fileManager));
        const auto removeFileManager = qScopeGuard([&] {
            app.bus.unregisterObject(u"/org/freedesktop/FileManager1"_s);
            app.bus.unregisterService(u"org.freedesktop.FileManager1"_s);
        });
        app.focus(0);
        auto *folderPath = named(app.row(0), u"fileSystemFolderPath"_s);
        QTRY_VERIFY(folderPath);
        const auto absoluteFolderPath = FilesDecade + u"/Аквариум"_s;
        QCOMPARE(folderPath->property("text").toString(), u"Russian Rock/1980s/Аквариум"_s);
        QCOMPARE(folderPath->property("absolutePath").toString(), absoluteFolderPath);
        QCOMPARE(folderPath->property("elide").toInt(), 2); // Text.ElideMiddle
        QCOMPARE(
            QQmlProperty::read(folderPath, u"Accessible.name"_s, qmlContext(folderPath)).toString(),
            absoluteFolderPath);
        bool fullPathTooltip = false;
        for (auto *child : folderPath->findChildren<QObject *>())
            if (child->inherits("QQuickToolTip") &&
                child->property("text").toString() == absoluteFolderPath)
                fullPathTooltip = true;
        QVERIFY(fullPathTooltip);
        QTRY_VERIFY(folderPath->width() > 0);
        if (folderPath->implicitWidth() <= folderPath->width())
            QVERIFY(!folderPath->property("truncated").toBool());
        auto *trailing =
            named(app.row(0), app.model->showPlays() ? u"playsLane"_s : u"fileSystemMetric"_s);
        QVERIFY(trailing);
        const auto folderTrailing =
            trailing->mapToScene(QPointF()).x() -
            QQmlProperty::read(trailing, u"Layout.leftMargin"_s, qmlContext(trailing)).toReal();
        QTRY_VERIFY(qAbs(folderPath->mapToScene(QPointF()).x() + folderPath->width() -
                         folderTrailing) <= 1);
        click(*app.window, named(app.row(0), u"fileSystemShow"_s));
        QTRY_COMPARE(fileManager.calls.size(), 1);
        QCOMPARE(fileManager.calls.last().first, u"ShowFolders"_s);
        QCOMPARE(
            fileManager.calls.last().second,
            QStringList{
                QUrl::fromLocalFile(FilesDecade + u"/Аквариум"_s).toString(QUrl::FullyEncoded)});
        app.focus(4);
        click(*app.window, named(app.row(4), u"fileSystemShow"_s));
        QTRY_COMPARE(fileManager.calls.size(), 2);
        QCOMPARE(fileManager.calls.last().first, u"ShowItems"_s);
        auto *path = named(app.row(4), u"libraryRowPath"_s);
        QTRY_VERIFY(path);
        QCOMPARE(path->property("text").toString(),
                 u"Russian Rock/1980s/10 - Город золотой.flac"_s);
        QCOMPARE(path->property("absolutePath").toString(),
                 FilesDecade + u"/10 - Город золотой.flac"_s);
        const auto metric = scene(named(app.row(4), u"fileSystemMetric"_s));
        const auto actions = scene(named(app.row(4), u"fileSystemShow"_s));
        QVERIFY(metric.right() <= actions.left());
        QVERIFY(scene(named(app.row(4), u"fileSystemSize"_s)).right() <= size.width());
        app.focus(0);
        auto *rowFix = named(app.row(0), u"fileSystemFix"_s);
        QSignalSpy rowBusy(rowFix, SIGNAL(busyChanged()));
        click(*app.window, rowFix);
        QTRY_COMPARE(rowBusy.size(), 2); // Busy from the click until the fix is done.
        QTRY_COMPARE(app.daemon.libraryItemRequests.size(), 1);
        QCOMPARE(app.daemon.libraryItemRequests.last().first, u"fix-library-metadata"_s);
        QCOMPARE(app.daemon.libraryItemRequests.last().second,
                 QStringList{FilesDecade + u"/Аквариум"_s});
        click(*app.window, named(app.row(0), u"fileSystemRemove"_s));
        QTRY_COMPARE(app.daemon.libraryItemRequests.size(), 2);
        click(*app.window, named(app.row(0), u"fileSystemTrash"_s));
        QTRY_VERIFY(app.model->trashFolder());
        QTRY_VERIFY(named(app.window->contentItem(), u"libraryTrashWarning"_s));
        QCOMPARE(app.model->trashPath(), FilesDecade + u"/Аквариум"_s);
        QVERIFY(app.model->trashDetail().contains(u"18 songs"_s));
        click(*app.window, named(app.window->contentItem(), u"libraryTrashConfirm"_s));
        QTRY_VERIFY(app.model->trashPath().isEmpty());
        QTRY_COMPARE(app.daemon.libraryItemRequests.size(), 3);
        QTRY_VERIFY(!app.model->undoMessage().isEmpty());
        app.model->undo();
        QTRY_COMPARE(app.daemon.libraryItemRequests.size(), 4);
        QTRY_VERIFY(app.model->undoMessage().isEmpty());
        const auto fixesBefore = app.daemon.libraryFixRequests.size();
        auto *viewFix = named(app.window->contentItem(), u"libraryFixView"_s);
        auto *allFix = named(app.window->contentItem(), u"libraryFixAll"_s);
        QSignalSpy viewBusy(viewFix, SIGNAL(busyChanged()));
        QSignalSpy allBusy(allFix, SIGNAL(busyChanged()));
        click(*app.window, viewFix);
        QTRY_COMPARE(viewBusy.size(), 2);
        QVERIFY(!viewFix->property("busy").toBool()); // Also when the fix is refused.
        QCOMPARE(allBusy.size(), 0);                  // Only the clicked button.
        QTRY_COMPARE(app.daemon.libraryFixRequests.size(), fixesBefore + 1);
        QCOMPARE(app.daemon.libraryFixRequests.last().value(u"scope"_s).toString(), u"view"_s);
        QCOMPARE(app.daemon.libraryFixRequests.last()
                     .value(u"context"_s)
                     .toMap()
                     .value(u"path"_s)
                     .toString(),
                 FilesDecade);
        click(*app.window, allFix);
        QTRY_COMPARE(allBusy.size(), 2);
        QTRY_COMPARE(app.daemon.libraryFixRequests.size(), fixesBefore + 2);
        QCOMPARE(app.daemon.libraryFixRequests.last().value(u"scope"_s).toString(), u"all"_s);
        click(*app.window, named(app.row(0), u"fileSystemAdd"_s));
        FakeDevice *target = nullptr;
        for (auto *device : app.daemon.findChildren<FakeDevice *>())
            if (device->path().path() == app.model->device()->objectPath())
                target = device;
        QVERIFY(target);
        QTRY_VERIFY(!target->stageRequests.isEmpty());
        QCOMPARE(target->stageRequests.last(), QStringList{FilesDecade + u"/Аквариум"_s});
        app.model->back();
        QTRY_VERIFY(app.model->loaded());
        QTRY_COMPARE(app.model->rowCount(), 2);
        // Returning to a location restores its row selection and keyboard focus.
        const auto *list = app.list(app.row(0));
        QVERIFY(list);
        QCOMPARE(list->property("currentIndex").toInt(), 0);
        app.model->navigateTo(1);
        QTRY_VERIFY(app.model->loaded());
        QTRY_COMPARE(app.model->rowCount(), 7);
        QVERIFY(app.model->breadcrumbTrail().isEmpty());
    }
    void captures() {
        if (qEnvironmentVariableIsEmpty("IPUT_FF_CAPTURE_DIR"))
            return;
        const auto scheme = QGuiApplication::styleHints()->colorScheme();
        const auto restore =
            qScopeGuard([scheme] { QGuiApplication::styleHints()->setColorScheme(scheme); });
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
        App app;
        app.show({1280, 800});
        QVERIFY(!QTest::currentTestFailed());
        app.mixed();
        app.window->contentItem()->forceActiveFocus(Qt::OtherFocusReason);
        QTest::mouseMove(app.window.get(), QPoint(20, 20));
        app.capture(u"frame-3-mixed-files"_s);
        app.focus(4);
        QTest::mouseMove(app.window.get(),
                         scene(named(app.row(0), u"fileSystemName"_s)).center().toPoint());
        app.capture(u"frame-4-row-actions"_s);
    }
};

QTEST_MAIN(FilesViewTest)
#include "tst_files_view.moc"
