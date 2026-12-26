// SPDX-License-Identifier: GPL-3.0-or-later
#include "accent-bridge.h"
#include "app-icon.h"
#include "app-session.h"
#include "browser-model.h"
#include "chooser-bridge.h"
#include "device-artwork.h"
#include "fixture.h"
#include "iput-dbus-contract.h"
#include "qml-warning-test.h"
#include "settings-bridge.h"
#include "video-surface.h"

#include <QDBusMetaType>
#include <QDir>
#include <QGuiApplication>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QtTest>
#include <memory>

using namespace Qt::StringLiterals;

namespace {
class AppFiles : public QQmlAbstractUrlInterceptor {
public:
    QString themeFile;

private:
    QUrl intercept(const QUrl &url, DataType) override {
        constexpr QLatin1StringView module("/qt/qml/IPut/App/");
        if (url.fileName() == u"Theme.qml"_s && !themeFile.isEmpty())
            return QUrl::fromLocalFile(themeFile);
        if (url.scheme() == u"qrc" && url.path().startsWith(module))
            return QUrl::fromLocalFile(
                u"%1/IPut/App/%2"_s.arg(IPUT_QML_BUILD, url.path().mid(module.size())));
        return url;
    }
};

QList<QQuickItem *> items(QQuickItem *root, const QString &name) {
    QList<QQuickItem *> found;
    if (!root || !root->isVisible())
        return found;
    if (root->objectName() == name)
        found.append(root);
    for (auto *child : root->childItems())
        found.append(items(child, name));
    return found;
}

QQuickItem *named(QQuickWindow &window, const QString &name) {
    return items(window.contentItem(), name).value(0);
}

bool visibleText(QQuickItem *root, const QString &text) {
    if (!root || !root->isVisible())
        return false;
    if (root->inherits("QQuickText") && root->property("text").toString() == text)
        return true;
    for (auto *child : root->childItems()) {
        if (visibleText(child, text))
            return true;
    }
    return false;
}

QPoint center(QQuickItem *item) {
    return item->mapRectToScene(item->boundingRect()).center().toPoint();
}

void click(QQuickWindow &window, QQuickItem *item) {
    QVERIFY(item);
    QTRY_VERIFY(item->isVisible() && item->isEnabled());
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, center(item),
                      QGuiApplication::styleHints()->mouseDoubleClickInterval() + 1);
}

void typeText(QQuickWindow &window, const QByteArray &text) {
    for (const char character : text)
        QTest::keyClick(&window, character);
}

struct App {
    App() {
        engine.addImportPath(IPUT_QML_BUILD);
        engine.addUrlInterceptor(&files);
    }
    ~App() {
        window.reset();
        bus.unregisterService(iput::dbus::Service);
        QDBusConnection::disconnectFromBus(u"playlist-editor-daemon"_s);
    }
    void show(QSize size, Qt::ColorScheme scheme, bool empty = false) {
        QGuiApplication::styleHints()->setColorScheme(scheme);
        // Offscreen QPA does not implement system color-scheme overrides. Exercise the
        // real Theme palette's two branches with only its platform input substituted.
        dark = scheme == Qt::ColorScheme::Dark;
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
        QVERIFY(daemon.start(u"idle"_s));
        devices = daemon.findChildren<FakeDevice *>();
        QVERIFY(devices.size() >= 2);
        std::sort(devices.begin(), devices.end(), [](auto *a, auto *b) {
            return a->property("Guid").toString() < b->property("Guid").toString();
        });
        const QDir root(devices.first()->property("StagingPath").toString());
        Rows tracks;
        const QStringList titles{
            u"First Light"_s,
            u"Дорога домой"_s,
            u"夜の散歩"_s,
            u"Horizon - Live at the Northern Lights Festival, complete performance"_s,
            u"River Song"_s,
            u"Daybreak"_s,
            u"Midnight train"_s,
            u"A very long music video title from a concert in the city"_s};
        for (qsizetype index = 0; index < titles.size(); ++index) {
            const bool video = index == titles.size() - 1;
            const auto id = u"%1/%2.%3"_s.arg(video ? u"Music Videos"_s : u"Music"_s)
                                .arg(index)
                                .arg(video ? u"m4v"_s : u"mp3"_s);
            ids.append(id);
            tracks.append({{u"id"_s, id},
                           {u"path"_s, root.filePath(id)},
                           {u"title"_s, titles.at(index)},
                           {u"artist"_s, index == 1   ? u"Маяк"_s
                                         : index == 2 ? u"青空"_s
                                                      : u"Luna Park"_s},
                           {u"kind"_s, video ? u"music-video"_s : u"song"_s},
                           {u"available"_s, true},
                           {u"state"_s, u"none"_s},
                           {u"synced"_s, true},
                           {u"canEdit"_s, true},
                           {u"remove"_s, true}});
        }
        iput::core::LibraryPlaylist list{
            root.filePath(u"Playlists/On the way home.m3u8"_s), {}, true, {}};
        for (const int index : {0, 1, 2, 0})
            list.content.entries.append(
                iput::core::PlaylistEntry{{}, root.filePath(ids.at(index)), {}});
        list.content.entries.append(
            iput::core::PlaylistEntry{{}, root.filePath(u"Music/unavailable.mp3"_s), {}});
        devices.first()->setPlaylistFixture(empty ? Rows{} : tracks,
                                            empty ? QList<iput::core::LibraryPlaylist>{}
                                                  : QList<iput::core::LibraryPlaylist>{list});
        QVERIFY(bus.registerService(iput::dbus::Service));
        QQmlComponent component(&engine, u"IPut.App"_s, u"Main"_s);
        QVERIFY2(component.isReady(), qPrintable(component.errorString()));
        window.reset(qobject_cast<QQuickWindow *>(component.create()));
        QVERIFY2(window, qPrintable(component.errorString()));
        window->resize(size);
        auto *palette = engine.singletonInstance<QObject *>(u"IPut.App"_s, u"Theme"_s);
        QVERIFY(palette);
        QCOMPARE(palette->property("dark").toBool(), dark);
        connection.start();
        QTRY_VERIFY(session.loaded());
        model = window->findChild<BrowserModel *>(u"stagingItems"_s);
        QVERIFY(model);
        QTRY_VERIFY(model->loaded());
        model->selectTab(u"playlists"_s);
        QTRY_VERIFY(model->loaded());
        QTRY_COMPARE(model->rowCount(), empty ? 0 : 1);
        window->requestActivate();
        QTRY_VERIFY(window->isActive());
    }
    bool focusRowAction(const QString &action) {
        auto *row = items(window->contentItem(), u"browserItemRow"_s).value(0);
        if (!row)
            return false;
        row->forceActiveFocus(Qt::TabFocusReason);
        const auto *button = named(*window, action);
        return button && button->isEnabled();
    }
    void openEditor(int entries = 5) {
        // After a save the old rows stay until the new list arrives. Edit is disabled meanwhile.
        QTRY_VERIFY(focusRowAction(u"editStagedItem"_s));
        capture(u"list-controls"_s);
        click(*window, named(*window, u"editStagedItem"_s));
        QTRY_VERIFY(model->playlistDraft()->active());
        QTRY_VERIFY(!model->playlistDraft()->loading());
        QTRY_COMPARE(model->playlistDraft()->entries().size(), entries);
        QTRY_VERIFY(named(*window, u"playlistName"_s));
    }
    void capture(const QString &frame) {
        const auto directory = qEnvironmentVariable("IPUT_PLAYLIST_CAPTURE_DIR");
        if (directory.isEmpty())
            return;
        QVERIFY(QDir().mkpath(directory));
        QTest::qWait(100);
        const auto name = u"%1-%2x%3-%4.png"_s.arg(frame)
                              .arg(window->width())
                              .arg(window->height())
                              .arg(dark ? u"dark"_s : u"light"_s);
        const auto image = window->grabWindow();
        QCOMPARE(image.size(), window->size());
        QVERIFY(image.save(QDir(directory).filePath(name)));
    }
    QDBusConnection bus =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"playlist-editor-daemon"_s);
    FakeService daemon{bus};
    IPut::Client::ServiceConnection connection{QDBusConnection::sessionBus()};
    AppSession session{connection};
    AppFiles files;
    QQmlEngine engine;
    std::unique_ptr<QQuickWindow> window;
    BrowserModel *model = nullptr;
    QList<FakeDevice *> devices;
    QStringList ids;
    QTemporaryDir theme;
    bool dark = false;
};
} // namespace

class PlaylistEditorTest : public iput::test::QmlWarningTest {
    Q_OBJECT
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
    }
private slots:
    void editor_data() {
        QTest::addColumn<QSize>("size");
        QTest::addColumn<Qt::ColorScheme>("scheme");
        QTest::newRow("large-light") << QSize(1280, 800) << Qt::ColorScheme::Light;
        QTest::newRow("small-light") << QSize(1100, 600) << Qt::ColorScheme::Light;
        QTest::newRow("large-dark") << QSize(1280, 800) << Qt::ColorScheme::Dark;
        QTest::newRow("small-dark") << QSize(1100, 600) << Qt::ColorScheme::Dark;
    }
    void editor() {
        QFETCH(QSize, size);
        QFETCH(Qt::ColorScheme, scheme);
        App app;
        app.show(size, scheme);
        QVERIFY(!QTest::currentTestFailed());
        app.openEditor();
        QVERIFY(!QTest::currentTestFailed());
        auto &draft = *app.model->playlistDraft();
        auto *left = named(*app.window, u"playlistEntries"_s);
        auto *right = named(*app.window, u"playlistCandidates"_s);
        QVERIFY(left && right);
        const auto leftBounds = left->mapRectToScene(left->boundingRect());
        const auto rightBounds = right->mapRectToScene(right->boundingRect());
        QVERIFY(leftBounds.right() < rightBounds.left());
        QVERIFY(qAbs(leftBounds.bottom() - rightBounds.bottom()) < 0.5);
        QVERIFY(qAbs(leftBounds.width() - rightBounds.width()) < 0.5);
        app.capture(u"editor-before"_s);
        const auto candidates = items(app.window->contentItem(), u"playlistCandidate"_s);
        QVERIFY(!candidates.isEmpty());
        click(*app.window, candidates.first());
        QTRY_COMPARE(draft.selectedCount(), 1);
        click(*app.window, items(app.window->contentItem(), u"playlistCandidate"_s).at(1));
        QTRY_COMPARE(draft.selectedCount(), 2);
        app.capture(u"editor-selected"_s);
        click(*app.window, named(*app.window, u"playlistAddSelected"_s));
        QTRY_COMPARE(draft.entries().size(), 7);
        QCOMPARE(draft.entryIds().at(5), app.ids.first());
        QCOMPARE(draft.entryIds().at(6), app.ids.at(1));
        const auto remove = items(app.window->contentItem(), u"playlistRemoveEntry"_s);
        click(*app.window, remove.at(1));
        QTRY_COMPARE(draft.entries().size(), 6);
        auto grips = items(app.window->contentItem(), u"playlistGrip"_s);
        QVERIFY(grips.size() >= 3);
        const auto start = center(grips.at(0));
        const auto finish = center(grips.at(2));
        auto moved = draft.entryIds();
        moved.move(0, 2);
        QTest::mousePress(app.window.get(), Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(app.window.get(), start + QPoint(0, 16), 30);
        QTest::mouseMove(app.window.get(), finish, 30);
        QTest::mouseRelease(app.window.get(), Qt::LeftButton, Qt::NoModifier, finish);
        QTRY_COMPARE(draft.entryIds(), moved);
        auto *ordered = named(*app.window, u"playlistEntries"_s);
        QVERIFY(ordered);
        ordered->forceActiveFocus(Qt::TabFocusReason);
        ordered->setProperty("currentIndex", 2);
        QTest::keyClick(app.window.get(), Qt::Key_Up, Qt::AltModifier);
        moved.move(2, 1);
        QTRY_COMPARE(draft.entryIds(), moved);
        QCOMPARE(ordered->property("currentIndex").toInt(), 1);
        QVERIFY(draft.entryIds().contains(u"missing:4"_s));
        auto *search = named(*app.window, u"playlistSearch"_s);
        click(*app.window, search);
        typeText(*app.window, "Music/2");
        QTRY_COMPARE(draft.candidates().size(), 1);
        QTest::keyClick(app.window.get(), Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(app.window.get(), Qt::Key_Backspace);
        QTRY_COMPARE(draft.candidates().size(), 8);
        click(*app.window, named(*app.window, u"playlistCancel"_s));
        QTRY_VERIFY(draft.confirmDiscard());
        click(*app.window, named(*app.window, u"playlistCancel"_s));
        QVERIFY(!draft.confirmDiscard() && draft.dirty());
        const auto *scroll = named(*app.window, u"playlistOrderScroll"_s);
        QVERIFY(scroll);
        const auto scrollLeft = scroll->mapRectToScene(scroll->boundingRect()).left();
        for (const auto *removeButton : items(app.window->contentItem(), u"playlistRemoveEntry"_s))
            QVERIFY(removeButton->mapRectToScene(removeButton->boundingRect()).right() <
                    scrollLeft);
        app.capture(u"editor-after"_s);
        const auto expected = draft.entryIds();
        click(*app.window, named(*app.window, u"playlistSave"_s));
        QTRY_VERIFY(!draft.active());
        QCOMPARE(app.devices.first()->playlistSaves.size(), 1);
        QCOMPARE(app.devices.first()->playlistSaves.first().value(u"entries"_s).toStringList(),
                 expected);
        QVERIFY(app.devices.at(1)->playlistSaves.isEmpty());
        QTRY_VERIFY(app.model->loaded());
        app.openEditor(6);
        QVERIFY(!QTest::currentTestFailed());
        auto readback = expected;
        for (qsizetype index = 0; index < readback.size(); ++index) {
            if (readback.at(index).startsWith(u"missing:"_s))
                readback[index] = u"missing:%1"_s.arg(index);
        }
        QCOMPARE(draft.entryIds(), readback);
        draft.requestDismiss();
        QTRY_VERIFY(!draft.active());
        auto *row = items(app.window->contentItem(), u"browserItemRow"_s).value(0);
        QVERIFY(row);
        row->forceActiveFocus(Qt::TabFocusReason);
        click(*app.window, named(*app.window, u"removeStagedItem"_s));
        QTRY_VERIFY(!app.model->undoMessage().isEmpty());
        QCOMPARE(app.devices.first()->ListStaging(u"songs"_s, {}).size(), 7);
        QCOMPARE(app.devices.first()->ListStaging(u"music-videos"_s, {}).size(), 1);
        app.capture(u"delete-undo"_s);
        click(*app.window, named(*app.window, u"noticeUndo"_s));
        QTRY_VERIFY(app.model->undoMessage().isEmpty());
    }
    void emptyPlaylistAndTargetPicker() {
        App app;
        app.show({1100, 600}, Qt::ColorScheme::Light, true);
        QVERIFY(!QTest::currentTestFailed());
        click(*app.window, named(*app.window, u"newPlaylist"_s));
        auto &draft = *app.model->playlistDraft();
        QTRY_VERIFY(draft.active() && !draft.loading());
        auto *name = named(*app.window, u"playlistName"_s);
        click(*app.window, name);
        typeText(*app.window, "Empty playlist");
        QTRY_VERIFY(draft.canSave());
        QVERIFY(!visibleText(app.window->contentItem(),
                             u"Add songs and music videos from the right."_s));
        click(*app.window, named(*app.window, u"playlistSearch"_s));
        typeText(*app.window, "not present");
        QVERIFY(visibleText(app.window->contentItem(), u"No staged tracks on this iPod."_s));
        QTest::keyClick(app.window.get(), Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(app.window.get(), Qt::Key_Backspace);
        app.capture(u"empty-editor"_s);
        click(*app.window, named(*app.window, u"playlistSave"_s));
        QTRY_VERIFY(!draft.active());
        QCOMPARE(app.devices.first()->playlistSaves.first().value(u"entries"_s).toStringList(),
                 QStringList{});
        QTRY_VERIFY(app.model->loaded());
        QTRY_COMPARE(app.model->rowCount(), 1);
        app.capture(u"empty-playlist"_s);
    }
    void failurePreservesDraftAndWindowCloseIsGuarded() {
        App app;
        app.show({1280, 800}, Qt::ColorScheme::Dark);
        QVERIFY(!QTest::currentTestFailed());
        app.openEditor();
        QVERIFY(!QTest::currentTestFailed());
        auto &draft = *app.model->playlistDraft();
        auto *name = named(*app.window, u"playlistName"_s);
        click(*app.window, name);
        QTest::keyClick(app.window.get(), Qt::Key_End);
        typeText(*app.window, " revised");
        app.devices.first()->playlistSaveFailure =
            u"The playlist changed outside iPut. Your draft was not saved."_s;
        const auto expected = draft.entryIds();
        click(*app.window, named(*app.window, u"playlistSave"_s));
        QTRY_VERIFY(!draft.saving() && !draft.error().isEmpty());
        QCOMPARE(draft.entryIds(), expected);
        app.capture(u"conflict-keeps-draft"_s);
        app.window->close();
        QTRY_VERIFY(draft.confirmDiscard());
        QVERIFY(app.window->isVisible());
        click(*app.window, named(*app.window, u"playlistCancel"_s));
        QVERIFY(app.window->isVisible() && draft.active());
        draft.discard();
        app.model->selectTab(u"songs"_s);
        QTRY_VERIFY(app.model->loaded());
        auto *row = items(app.window->contentItem(), u"browserItemRow"_s).value(0);
        QVERIFY(row);
        row->forceActiveFocus(Qt::TabFocusReason);
        click(*app.window, named(*app.window, u"addToPlaylist"_s));
        QTRY_VERIFY(draft.picking() && !draft.loading());
        QVERIFY(!draft.playlists().isEmpty());
        click(*app.window, named(*app.window, u"playlistTarget"_s));
        QTRY_VERIFY(!draft.picking() && !draft.loading());
        QCOMPARE(draft.entries().size(), 6);
        QVERIFY(draft.dirty());
        draft.discard();
        row = items(app.window->contentItem(), u"browserItemRow"_s).value(0);
        QVERIFY(row);
        row->forceActiveFocus(Qt::TabFocusReason);
        click(*app.window, named(*app.window, u"addToPlaylist"_s));
        QTRY_VERIFY(draft.picking() && !draft.loading());
        click(*app.window, named(*app.window, u"playlistTargetNew"_s));
        QTRY_VERIFY(!draft.picking());
        QCOMPARE(draft.entries().size(), 1);
    }
    void offlineEditingAndDeviceSwitchKeepTheOriginalTarget() {
        App app;
        app.show({1100, 600}, Qt::ColorScheme::Light);
        QVERIFY(!QTest::currentTestFailed());
        app.devices.first()->setNoticeState(u"disconnected"_s, u"Not connected"_s);
        QTRY_COMPARE(app.model->device()->connectionState(), u"disconnected"_s);
        app.openEditor();
        QVERIFY(!QTest::currentTestFailed());
        auto &draft = *app.model->playlistDraft();
        auto *name = named(*app.window, u"playlistName"_s);
        click(*app.window, name);
        QTest::keyClick(app.window.get(), Qt::Key_End);
        typeText(*app.window, " offline");
        QVERIFY(draft.canSave());
        click(*app.window, named(*app.window, u"playlistSave"_s));
        QTRY_VERIFY(!draft.active());
        app.openEditor();
        QVERIFY(!QTest::currentTestFailed());
        const auto originalName = draft.name();
        const auto originalEntries = draft.entryIds();
        app.window->setProperty("selectedGuid", app.devices.at(1)->property("Guid"));
        QTRY_VERIFY(!draft.error().isEmpty());
        QCOMPARE(draft.name(), originalName);
        QCOMPARE(draft.entryIds(), originalEntries);
        QVERIFY(!draft.canSave());
        draft.save();
        QVERIFY(app.devices.at(1)->playlistSaves.isEmpty());
        draft.discard();
    }
    void renamedRowWaitsForItsNewId() {
        App app;
        app.show({1100, 600}, Qt::ColorScheme::Light);
        QVERIFY(!QTest::currentTestFailed());
        app.openEditor();
        QVERIFY(!QTest::currentTestFailed());
        auto &draft = *app.model->playlistDraft();
        auto &device = *app.devices.first();
        const auto oldId = u"Playlists/On the way home.m3u8"_s;
        draft.setName(u"Renamed"_s);
        device.holdStagingReads(true);
        click(*app.window, named(*app.window, u"playlistSave"_s));
        QTRY_VERIFY(!draft.active());
        QTRY_VERIFY(app.model->canNewPlaylist() && device.heldStagingReads() > 0);

        // The save is done, but the list still shows the row with the old name and ID.
        QVERIFY(visibleText(app.window->contentItem(), u"On the way home"_s));
        QVERIFY(!app.focusRowAction(u"editStagedItem"_s));
        QVERIFY(!app.focusRowAction(u"removeStagedItem"_s));
        app.model->act(BrowserModel::Edit, 0, oldId);
        QVERIFY(!draft.active());

        device.holdStagingReads(false);
        app.openEditor();
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(draft.name(), u"Renamed"_s);
        draft.discard();
    }
    void readFailureCanBeRetriedInPlace() {
        App app;
        app.show({1100, 600}, Qt::ColorScheme::Light);
        QVERIFY(!QTest::currentTestFailed());
        app.devices.first()->playlistReadFailure =
            u"The playlist is temporarily unreadable. Try again."_s;
        auto *row = items(app.window->contentItem(), u"browserItemRow"_s).value(0);
        QVERIFY(row);
        row->forceActiveFocus(Qt::TabFocusReason);
        click(*app.window, named(*app.window, u"editStagedItem"_s));
        auto &draft = *app.model->playlistDraft();
        QTRY_VERIFY(draft.active() && !draft.loading() && !draft.error().isEmpty());
        QVERIFY(!draft.canSave());
        app.capture(u"read-error"_s);
        app.devices.first()->playlistReadFailure.clear();
        click(*app.window, named(*app.window, u"playlistReadRetry"_s));
        QTRY_VERIFY(!draft.loading() && draft.error().isEmpty());
        QCOMPARE(draft.entries().size(), 5);
    }
    void footerEscapeGuardsBothCleanAndDirtyDrafts() {
        App app;
        app.show({1100, 600}, Qt::ColorScheme::Light);
        QVERIFY(!QTest::currentTestFailed());
        app.openEditor();
        QVERIFY(!QTest::currentTestFailed());
        auto &draft = *app.model->playlistDraft();
        named(*app.window, u"playlistCancel"_s)->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(app.window.get(), Qt::Key_Escape);
        QTRY_VERIFY(!draft.active());
        app.openEditor();
        QVERIFY(!QTest::currentTestFailed());
        draft.setName(u"Unsaved name"_s);
        const auto entries = draft.entryIds();
        named(*app.window, u"playlistSave"_s)->forceActiveFocus(Qt::TabFocusReason);
        QTest::keyClick(app.window.get(), Qt::Key_Escape);
        QTRY_VERIFY(draft.confirmDiscard());
        QCOMPARE(draft.name(), u"Unsaved name"_s);
        QCOMPARE(draft.entryIds(), entries);
    }
    void busyOnlyChangesRefreshEveryActionPolicy() {
        App app;
        app.show({1100, 600}, Qt::ColorScheme::Light);
        QVERIFY(!QTest::currentTestFailed());
        auto *button = named(*app.window, u"newPlaylist"_s);
        QVERIFY(button && button->isEnabled());
        auto *row = items(app.window->contentItem(), u"browserItemRow"_s).value(0);
        QVERIFY(row);
        row->forceActiveFocus(Qt::TabFocusReason);
        auto *edit = named(*app.window, u"editStagedItem"_s);
        auto *remove = named(*app.window, u"removeStagedItem"_s);
        QVERIFY(edit && remove && edit->isEnabled() && remove->isEnabled());
        auto *device = app.model->device();
        const auto state = app.connection.snapshot().devices.value(device->objectPath());
        QSignalSpy changed(app.model, &BrowserModel::changed);
        QSignalSpy actions(app.model, &QAbstractItemModel::dataChanged);
        device->update(state, {{u"State"_s, u"running"_s}});
        QVERIFY(!app.model->canNewPlaylist());
        QTRY_VERIFY(!button->isEnabled());
        QVERIFY(!edit->isEnabled() && !remove->isEnabled());
        QVERIFY(!changed.isEmpty() && !actions.isEmpty());
        changed.clear();
        actions.clear();
        device->update(state, {});
        QTRY_VERIFY(button->isEnabled());
        QVERIFY(edit->isEnabled() && remove->isEnabled());
        QVERIFY(!changed.isEmpty() && !actions.isEmpty());
        app.model->selectTab(u"songs"_s);
        QTRY_VERIFY(app.model->loaded());
        row = items(app.window->contentItem(), u"browserItemRow"_s).value(0);
        QVERIFY(row);
        row->forceActiveFocus(Qt::TabFocusReason);
        QVERIFY(named(*app.window, u"addToPlaylist"_s));
        device->update(state, {{u"State"_s, u"running"_s}});
        QTRY_VERIFY(!named(*app.window, u"addToPlaylist"_s));
        device->update(state, {});
        QTRY_VERIFY(named(*app.window, u"addToPlaylist"_s));
    }
    void stagingRefreshPreservesTheEditedDocument() {
        App app;
        app.show({1100, 600}, Qt::ColorScheme::Light);
        QVERIFY(!QTest::currentTestFailed());
        app.openEditor();
        QVERIFY(!QTest::currentTestFailed());
        auto &draft = *app.model->playlistDraft();
        draft.setName(u"Unsaved draft"_s);
        const auto entries = draft.entryIds();
        auto tracks = app.devices.first()->ListStaging(u"songs"_s, {});
        tracks += app.devices.first()->ListStaging(u"music-videos"_s, {});
        tracks.append({{u"id"_s, u"Music/new.mp3"_s},
                       {u"kind"_s, u"song"_s},
                       {u"title"_s, u"Newly staged track"_s},
                       {u"artist"_s, u"Luna Park"_s},
                       {u"available"_s, true}});
        const QDir root(app.devices.first()->property("StagingPath").toString());
        iput::core::LibraryPlaylist list{
            root.filePath(u"Playlists/On the way home.m3u8"_s), {}, true, {}};
        for (const auto &id : entries)
            list.content.entries.append(iput::core::PlaylistEntry{{}, root.filePath(id), {}});
        app.devices.first()->setPlaylistFixture(tracks, {list});
        QTRY_COMPARE(draft.candidates().size(), 9);
        QCOMPARE(draft.name(), u"Unsaved draft"_s);
        QCOMPARE(draft.entryIds(), entries);
        QVERIFY(draft.dirty());
    }
    void inventoryReadsUseReadinessAwareBrowse() {
        App app;
        app.show({1100, 600}, Qt::ColorScheme::Light);
        QVERIFY(!QTest::currentTestFailed());
        QSignalSpy replies(&app.connection, &IPut::Client::ServiceConnection::intentFinished);
        app.model->newPlaylist();
        auto &draft = *app.model->playlistDraft();
        QTRY_VERIFY(draft.active() && !draft.loading());
        int browseReplies = 0;
        for (const auto &reply : replies) {
            if (reply.at(1).canConvert<IPut::Client::BrowseResult>())
                ++browseReplies;
        }
        QCOMPARE(browseReplies, 2);
    }
    void namedPicker_data() {
        QTest::addColumn<QSize>("size");
        QTest::newRow("large") << QSize(1280, 800);
        QTest::newRow("small") << QSize(1100, 600);
    }
    void namedPicker() {
        QFETCH(QSize, size);
        App app;
        app.show(size, Qt::ColorScheme::Light);
        QVERIFY(!QTest::currentTestFailed());
        const QDir root(app.devices.first()->property("StagingPath").toString());
        QList<iput::core::LibraryPlaylist> lists;
        const QStringList names{u"On the way home"_s, u"Дорога домой"_s, u"夜の散歩"_s};
        for (const auto &name : names) {
            iput::core::LibraryPlaylist list{
                root.filePath(u"Playlists/%1.m3u8"_s.arg(name)), {}, true, {}};
            list.content.entries.append(
                iput::core::PlaylistEntry{{}, root.filePath(app.ids.first()), {}});
            lists.append(list);
        }
        auto tracks = app.devices.first()->ListStaging(u"songs"_s, {});
        tracks += app.devices.first()->ListStaging(u"music-videos"_s, {});
        app.devices.first()->setPlaylistFixture(tracks, lists);
        app.model->selectTab(u"songs"_s);
        QTRY_VERIFY(app.model->loaded());
        QTRY_COMPARE(app.model->rowCount(), 7);
        auto *row = items(app.window->contentItem(), u"browserItemRow"_s).value(0);
        QVERIFY(row);
        row->forceActiveFocus(Qt::TabFocusReason);
        click(*app.window, named(*app.window, u"addToPlaylist"_s));
        auto &draft = *app.model->playlistDraft();
        QTRY_VERIFY(draft.picking() && !draft.loading());
        QCOMPARE(draft.playlists().size(), 3);
        QVERIFY(visibleText(named(*app.window, u"playlistTargetNew"_s), u"New playlist"_s));
        for (auto *choice : items(app.window->contentItem(), u"playlistTarget"_s))
            QVERIFY(visibleText(choice, choice->property("text").toString()));
        app.capture(u"named-picker"_s);
        auto *targets = named(*app.window, u"playlistTargets"_s);
        const auto chosenName = draft.playlists().at(1).toMap().value(u"title"_s).toString();
        targets->forceActiveFocus(Qt::TabFocusReason);
        targets->setProperty("currentIndex", 1);
        QTest::keyClick(app.window.get(), Qt::Key_Return);
        QTRY_VERIFY(!draft.picking() && !draft.loading());
        QCOMPARE(draft.name(), chosenName);
        QCOMPARE(draft.entries().size(), 2);
    }
};
QTEST_MAIN(PlaylistEditorTest)
#include "tst_playlist_editor.moc"
