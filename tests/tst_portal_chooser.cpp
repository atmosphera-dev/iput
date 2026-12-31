// SPDX-License-Identifier: GPL-3.0-or-later
#include "portal-chooser.h"
#include "chooser-bridge.h"
#include "fixture.h"
#include "iput-dbus-contract.h"
#include "settings-bridge.h"

#include <QDBusContext>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QJsonArray>
#include <QJsonDocument>
#include <QtTest>

using namespace iput::app;
using namespace Qt::StringLiterals;

namespace {
const auto service = u"org.freedesktop.portal.Desktop"_s;
const auto desktop = u"/org/freedesktop/portal/desktop"_s;
const auto legacyPath = desktop + u"/request/legacy/one"_s;

QVariantMap result(const QStringList &uris) {
    return {{u"uris"_s, uris}};
}

QVariantMap localResult(const QString &path) {
    return result({QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded)});
}
} // namespace

class MockRequest : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Request")
public:
    int closes = 0;
public slots:
    void Close() { ++closes; }
};

class MockPortal : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.FileChooser")

public:
    QDBusMessage call;
    QVariantMap options;
    QString parentWindow;
    QString title;
    bool available = true;

    QString predictedPath() const {
        auto sender = call.service().mid(1);
        sender.replace(u'.', u'_');
        return desktop + u"/request/"_s + sender + u'/' +
               options.value(u"handle_token"_s).toString();
    }

    bool reply(const QDBusConnection &bus, const QString &path) {
        return bus.send(call.createReply(QVariant::fromValue(QDBusObjectPath(path))));
    }

    bool respond(const QDBusConnection &bus, const QString &path, uint code,
                 const QVariantMap &results = {}) {
        auto signal = QDBusMessage::createTargetedSignal(
            call.service(), path, u"org.freedesktop.portal.Request"_s, u"Response"_s);
        signal << code << results;
        return bus.send(signal);
    }

public slots:
    QDBusObjectPath OpenFile(const QString &parent, const QString &caption,
                             const QVariantMap &args) {
        setDelayedReply(true);
        if (!available) {
            sendErrorReply(QDBusError::UnknownMethod, u"Fixture has no file chooser"_s);
            return {};
        }
        call = message();
        options = args;
        parentWindow = parent;
        title = caption;
        return {};
    }
};

namespace {
class AppFixture {
public:
    AppFixture() {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
    }
    ~AppFixture() {
        server.unregisterService(iput::dbus::Service);
        server.unregisterService(service);
        server.unregisterObject(desktop, QDBusConnection::UnregisterTree);
        QDBusConnection::disconnectFromBus(serverName);
    }
    bool start(const QString &state) {
        if (!server.registerObject(desktop, &portal, QDBusConnection::ExportAllSlots) ||
            !server.registerService(service) || !daemon.start(state) ||
            !server.registerService(iput::dbus::Service))
            return false;
        connection.start();
        return true;
    }
    QJsonArray folders() {
        QString revision;
        return QJsonDocument::fromJson(daemon.GetSettings(revision).toUtf8())
            .object()
            .value(u"libraryFolders"_s)
            .toArray();
    }
    QJsonObject configuredFolder(const QString &path) {
        for (const auto &value : folders())
            if (value.toObject().value(u"path"_s).toString() == path)
                return value.toObject();
        return {};
    }
    const QString serverName = u"chooser-bridge-fixture"_s;
    QDBusConnection server = QDBusConnection::connectToBus(QDBusConnection::SessionBus, serverName);
    FakeService daemon{server};
    MockPortal portal;
    IPut::Client::ServiceConnection connection;
    AppSession app{connection};
};

void folderModel(BrowserModel &model) {
    model.setLibrary(true);
    model.selectView(u"folders"_s);
}

void waitForPortalResponseCheckpoint(AppFixture &test) {
    // The same portal and client connections deliver this response after any
    // earlier stale response, including when the iPut service has gone away.
    PortalChooser checkpoint;
    QSignalSpy chosen(&checkpoint, &PortalChooser::folderChosen);
    const auto title = u"Response checkpoint"_s;
    checkpoint.chooseFolder(title);
    QTRY_COMPARE(test.portal.title, title);
    const auto request = test.portal.predictedPath();
    QVERIFY(test.portal.reply(test.server, request));
    QVERIFY(test.portal.respond(test.server, request, 0,
                                localResult(u"/home/tester/iput/checkpoint"_s)));
    QTRY_COMPARE(chosen.size(), 1);
}
// Notices that stay until dismissed: errors and partial results, not briefly shown successes.
int persistentNotices(const NoticeModel &notices) {
    const auto role = notices.roleNames().key("persistent");
    int count = 0;
    for (int row = 0; row < notices.rowCount(); ++row)
        count += notices.data(notices.index(row), role).toBool() ? 1 : 0;
    return count;
}
} // namespace

class PortalChooserTest : public QObject {
    Q_OBJECT

private slots:
    void options();
    void uris();
    void roundTrip_data();
    void roundTrip();
    void cancellation_data();
    void cancellation();
    void unavailable();
    void folderHandoffBeforeDeviceSwitch();
    void folderContextLoss_data();
    void folderContextLoss();
    void coverContextAndNotices();
    void settingsWriterReadback();
    void renameAfterFailedColorSave();
    void renameReversesPendingNameSave();
    void renameWaitsForFailedNameSave();
    void syncAndEjectIntents();
    void stopSyncIntent();
    void libraryFixCountsFollowEmptyViews();
};

void PortalChooserTest::libraryFixCountsFollowEmptyViews() {
    AppFixture test;
    QVERIFY(test.start(u"null"_s));
    BrowserModel model;
    model.setLibrary(true);
    QTRY_VERIFY(model.ready());
    model.selectView(u"songs"_s);
    QTRY_VERIFY(!test.daemon.libraryFixCountQueries.isEmpty());
    QTRY_COMPARE(test.daemon.libraryFixCountQueries.last().value(u"view"_s).toString(), u"songs"_s);
    QTRY_COMPARE(model.rowCount(), 0);
    QCOMPARE(model.libraryFixViewCount(), 0u);
    QCOMPARE(model.libraryFixAllCount(), 0u);
    QVERIFY(!model.canFixLibraryView());
    QVERIFY(!model.canFixLibraryAll());
    const auto requests = test.daemon.libraryFixCountQueries.size();
    model.selectView(u"albums"_s);
    QTRY_VERIFY(test.daemon.libraryFixCountQueries.size() > requests);
    QTRY_COMPARE(test.daemon.libraryFixCountQueries.last().value(u"view"_s).toString(),
                 u"albums"_s);
    QCOMPARE(model.rowCount(), 0);
    QVERIFY(!model.canFixLibraryView());
    QVERIFY(!model.canFixLibraryAll());
}

void PortalChooserTest::options() {
    const auto folder = buildPortalOptions(PortalSelection::Folder, u"iput_test"_s);
    QCOMPARE(folder, (QVariantMap{{u"directory"_s, true},
                                  {u"handle_token"_s, u"iput_test"_s},
                                  {u"modal"_s, true},
                                  {u"multiple"_s, false}}));
    auto image = buildPortalOptions(PortalSelection::Image, u"iput_test"_s);
    const auto filter = image.take(u"filters"_s);
    QVERIFY(filter.isValid());
    QCOMPARE(QByteArray(QDBusMetaType::typeToSignature(filter.metaType())), "a(sa(us))");
    auto expected = folder;
    expected[u"directory"_s] = false;
    QCOMPARE(image, expected);
}

void PortalChooserTest::uris() {
    QCOMPARE(parsePortalResponseUris(result({u"file:///home/a%20b%23c%25d"_s})),
             u"/home/a b#c%d"_s);
    QCOMPARE(parsePortalResponseUris(result({u"file:///home/tester/Music/"_s})),
             u"/home/tester/Music"_s);
    QCOMPARE(parsePortalResponseUris(result({u"file:///home/tester/Music"_s})),
             u"/home/tester/Music"_s);
    QCOMPARE(parsePortalResponseUris(result({u"file:///home/tester/link/../Cover%20Image.png"_s})),
             u"/home/tester/link/../Cover Image.png"_s);
    for (const auto &uri : {u"https://example.com/a"_s, u"file://server/a"_s, u"file:relative"_s,
                            u"file:///a?query"_s, u"file:///a#fragment"_s, u"file:///a%XX"_s,
                            u"file:///a%00b"_s, u"file:////server/a"_s})
        QVERIFY2(parsePortalResponseUris(result({uri})).isEmpty(), qPrintable(uri));
    QVERIFY(parsePortalResponseUris({}).isEmpty());
    QVERIFY(parsePortalResponseUris(result({u"file:///a"_s, u"file:///b"_s})).isEmpty());
}

void PortalChooserTest::roundTrip_data() {
    QTest::addColumn<bool>("image");
    QTest::addColumn<bool>("early");
    QTest::addColumn<uint>("code");
    QTest::addColumn<bool>("trailingSlash");
    QTest::newRow("predicted-folder") << false << false << 0u << false;
    QTest::newRow("predicted-folder-trailing-slash") << false << false << 0u << true;
    QTest::newRow("legacy-image-early-response") << true << true << 0u << false;
    QTest::newRow("user-cancelled") << false << false << 1u << false;
    QTest::newRow("portal-refused") << true << false << 2u << false;
}

void PortalChooserTest::roundTrip() {
    QFETCH(bool, image);
    QFETCH(bool, early);
    QFETCH(uint, code);
    QFETCH(bool, trailingSlash);
    auto server = QDBusConnection::sessionBus();
    const auto client =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"chooser-client"_s);
    MockPortal mock;
    QVERIFY(server.registerObject(desktop, &mock, QDBusConnection::ExportAllSlots));
    QVERIFY(server.registerService(service));
    const auto cleanup = qScopeGuard([&] {
        server.unregisterService(service);
        server.unregisterObject(desktop);
    });
    PortalChooser chooser(client);
    QSignalSpy folders(&chooser, &PortalChooser::folderChosen);
    QSignalSpy images(&chooser, &PortalChooser::imageChosen);
    QSignalSpy errors(&chooser, &PortalChooser::failed);
    QSignalSpy cancelled(&chooser, &PortalChooser::cancelled);
    const auto id =
        image ? chooser.chooseImage(u"Pick an image"_s) : chooser.chooseFolder(u"Pick a folder"_s);
    QVERIFY(id > 0);
    QVERIFY(chooser.busy());
    QCOMPARE(chooser.chooseImage(u"Another image"_s), 0);
    QTRY_VERIFY(!mock.title.isEmpty());
    QCOMPARE(mock.title, image ? u"Pick an image"_s : u"Pick a folder"_s);
    QVERIFY(mock.parentWindow.isEmpty());
    QVERIFY(mock.options.value(u"handle_token"_s).toString().startsWith(u"iput_"_s));
    QCOMPARE(mock.options.value(u"modal"_s), QVariant(true));
    QCOMPARE(mock.options.value(u"multiple"_s), QVariant(false));
    QCOMPARE(mock.options.value(u"directory"_s), QVariant(!image));
    if (image) {
        const auto filter = mock.options.value(u"filters"_s).value<QDBusArgument>();
        QCOMPARE(filter.currentSignature(), u"a(sa(us))"_s);
        filter.beginArray();
        filter.beginStructure();
        QString label;
        filter >> label;
        QCOMPARE(label, u"JPEG and PNG images"_s);
        filter.beginArray();
        for (const auto &mime : {u"image/jpeg"_s, u"image/png"_s}) {
            QVERIFY(!filter.atEnd());
            uint type = 0;
            QString name;
            filter.beginStructure();
            filter >> type >> name;
            filter.endStructure();
            QCOMPARE(type, 1u);
            QCOMPARE(name, mime);
        }
        QVERIFY(filter.atEnd());
        filter.endArray();
        filter.endStructure();
        QVERIFY(filter.atEnd());
        filter.endArray();
    }

    const auto path = early ? legacyPath : mock.predictedPath();
    const auto selected =
        result({u"file:///home/One%20file.png"_s + (trailingSlash ? u"/"_s : QString())});
    if (early) {
        // A response on the predicted path is not authoritative if OpenFile returns a different one.
        QVERIFY(mock.respond(server, mock.predictedPath(), 2));
        QVERIFY(mock.respond(server, path, code, selected));
        QVERIFY(mock.reply(server, path));
    } else {
        QVERIFY(mock.reply(server, path));
        QVERIFY(mock.respond(server, path, code, selected));
    }
    QTRY_VERIFY(!chooser.busy());
    QCOMPARE(folders.size() + images.size() + errors.size() + cancelled.size(), 1);
    if (code == 0)
        QCOMPARE((image ? images : folders).value(0), (QVariantList{id, u"/home/One file.png"_s}));
    else if (code == 1)
        QCOMPARE(cancelled.value(0), QVariantList{id});
    else
        QCOMPARE(errors.value(0).value(0).toInt(), id);
}

void PortalChooserTest::cancellation_data() {
    QTest::addColumn<bool>("destroy");
    QTest::newRow("cancel") << false;
    QTest::newRow("destroy") << true;
}

void PortalChooserTest::cancellation() {
    QFETCH(bool, destroy);
    auto server = QDBusConnection::sessionBus();
    const auto client =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"chooser-client"_s);
    MockPortal mock;
    MockRequest predicted, actual;
    QVERIFY(server.registerObject(desktop, &mock, QDBusConnection::ExportAllSlots));
    QVERIFY(server.registerService(service));
    const auto cleanup = qScopeGuard([&] {
        server.unregisterService(service);
        server.unregisterObject(desktop, QDBusConnection::UnregisterTree);
    });
    auto chooser = std::make_unique<PortalChooser>(client);
    const auto id = chooser->chooseFolder(u"Pick folder"_s);
    QTRY_VERIFY(mock.call.type() == QDBusMessage::MethodCallMessage);
    QVERIFY(
        server.registerObject(mock.predictedPath(), &predicted, QDBusConnection::ExportAllSlots));
    QVERIFY(server.registerObject(legacyPath, &actual, QDBusConnection::ExportAllSlots));
    if (destroy) {
        chooser.reset();
    } else {
        QSignalSpy cancelled(chooser.get(), &PortalChooser::cancelled);
        chooser->cancel(id);
        QCOMPARE(cancelled.value(0), QVariantList{id});
        QVERIFY(!chooser->busy());
    }
    QTRY_COMPARE(predicted.closes, 1);
    QVERIFY(mock.reply(server, legacyPath));
    QTRY_COMPARE(actual.closes, 1);
}

void PortalChooserTest::unavailable() {
    // Exercise a real OpenFile error without activating the guest desktop portal.
    auto server = QDBusConnection::sessionBus();
    const auto client =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"chooser-client"_s);
    MockPortal mock;
    mock.available = false;
    QVERIFY(server.registerObject(desktop, &mock, QDBusConnection::ExportAllSlots));
    QVERIFY(server.registerService(service));
    const auto cleanup = qScopeGuard([&] {
        server.unregisterService(service);
        server.unregisterObject(desktop);
    });
    PortalChooser chooser(client);
    QSignalSpy errors(&chooser, &PortalChooser::failed);
    const auto id = chooser.chooseFolder(u"Pick folder"_s);
    QTRY_COMPARE(errors.size(), 1);
    QCOMPARE(errors.at(0).at(0).toInt(), id);
    QVERIFY(errors.at(0).at(1).toString().contains(u"unavailable"_s));
    QVERIFY(!chooser.busy());
}

void PortalChooserTest::folderHandoffBeforeDeviceSwitch() {
    AppFixture test;
    QVERIFY(test.start(u"null"_s));
    BrowserModel folders;
    folderModel(folders);
    QTRY_VERIFY(folders.loaded());
    ChooserControl control, other;
    control.setFolders(&folders);
    other.setFolders(&folders);
    other.setShown(true);
    QVERIFY(!control.canChoose());
    control.choose();
    QVERIFY(!test.app.chooser()->busy());
    control.setShown(true);
    QCOMPARE(control.folderKind(), u"music"_s);
    control.pickFolderKind(u"movies"_s);
    QCOMPARE(control.folderKind(), u"music"_s);
    control.pickFolderKind(u"music-videos"_s);
    control.choose();
    QVERIFY(control.pending());
    QVERIFY(!other.canChoose());
    other.choose();
    other.cancel();
    QVERIFY(control.pending());
    control.pickFolderKind(u"all"_s);
    QCOMPARE(control.folderKind(), u"music-videos"_s);
    QTRY_COMPARE(test.portal.title, u"Add folder..."_s);

    auto *chooser = test.app.chooser();
    QSignalSpy switches(chooser, &ChooserBridge::deviceRequested);
    // This is what the app's device switch does when it leaves the folder page.
    connect(chooser, &ChooserBridge::deviceRequested, &control, [&] { control.setShown(false); });
    chooser->requestDevice(u"first"_s);
    chooser->requestDevice(u"last"_s);
    QVERIFY(switches.isEmpty());
    const auto chosen = u"/home/tester/iput/Fixture music videos"_s;
    const auto path = test.portal.predictedPath();
    QVERIFY(test.portal.reply(test.server, path));
    QVERIFY(test.portal.respond(test.server, path, 0, localResult(chosen)));
    QTRY_COMPARE(switches.size(), 1);
    QCOMPARE(switches.first().first().toString(), u"last"_s);
    QTRY_COMPARE(test.configuredFolder(chosen).value(u"kind"_s).toString(), u"music-videos"_s);
    QVERIFY(!chooser->busy());
    QVERIFY(!control.pending());
}

void PortalChooserTest::folderContextLoss_data() {
    QTest::addColumn<QString>("loss");
    for (const auto *event : {"hidden", "destroyed", "owner", "reconnect", "view", "cancel"})
        QTest::newRow(event) << QString::fromLatin1(event);
}

void PortalChooserTest::folderContextLoss() {
    QFETCH(QString, loss);
    AppFixture test;
    QVERIFY(test.start(u"null"_s));
    BrowserModel folders;
    folderModel(folders);
    QTRY_VERIFY(folders.loaded());
    auto control = std::make_unique<ChooserControl>();
    control->setFolders(&folders);
    control->setShown(true);
    control->choose();
    QTRY_VERIFY(!test.portal.title.isEmpty());
    const auto request = test.portal.predictedPath();
    MockRequest closing;
    QVERIFY(test.server.registerObject(request, &closing, QDBusConnection::ExportAllSlots));
    if (loss == u"hidden"_s)
        control->setShown(false);
    else if (loss == u"destroyed"_s)
        control.reset();
    else if (loss == u"owner"_s)
        QVERIFY(test.server.unregisterService(iput::dbus::Service));
    else if (loss == u"reconnect"_s)
        test.app.reconnect();
    else if (loss == u"view"_s)
        folders.selectView(u"albums"_s);
    else if (loss == u"cancel"_s) {
        QVERIFY(test.portal.reply(test.server, request));
        QVERIFY(test.portal.respond(test.server, request, 1));
    }
    QTRY_VERIFY(!test.app.chooser()->busy());
    if (loss != u"cancel"_s)
        QTRY_COMPARE(closing.closes, 1);
    const auto stale = u"file:///home/tester/iput/stale-selection"_s;
    if (loss != u"cancel"_s) {
        QVERIFY(test.portal.reply(test.server, request));
        QTRY_COMPARE(closing.closes, 2);
    }
    QCOMPARE(test.app.notices()->count(), 0);
    if (loss == u"owner"_s) {
        QVERIFY(!test.app.available());
        QVERIFY(!control->canChoose());
        QVERIFY(test.portal.respond(test.server, request, 0, result({stale})));
        waitForPortalResponseCheckpoint(test);
        QVERIFY(test.folders().isEmpty());
        return;
    }

    // A stale response while a different request is pending must not complete it.
    folderModel(folders);
    ChooserControl newer;
    newer.setFolders(&folders);
    newer.setShown(true);
    QTRY_VERIFY(newer.canChoose());
    const auto oldToken = test.portal.options.value(u"handle_token"_s);
    newer.choose();
    QTRY_VERIFY(test.portal.options.value(u"handle_token"_s) != oldToken);
    QVERIFY(test.portal.respond(test.server, request, 0, result({stale})));
    QVERIFY(test.portal.reply(test.server, test.portal.predictedPath()));
    const auto chosen = u"/home/tester/iput/Fresh selection"_s;
    QVERIFY(test.portal.respond(test.server, test.portal.predictedPath(), 0, localResult(chosen)));
    QTRY_COMPARE(test.folders().size(), 1);
    QCOMPARE(test.configuredFolder(chosen).value(u"kind"_s).toString(), u"music"_s);
    QVERIFY(!test.app.chooser()->busy());
    QCOMPARE(test.app.notices()->count(), 0);
}

void PortalChooserTest::coverContextAndNotices() {
    AppFixture test;
    QVERIFY(test.start(u"idle"_s));
    QTRY_VERIFY(test.app.ready());
    QTRY_VERIFY(test.app.selectedDevice({}));
    BrowserModel staging;
    staging.setDefaultDevice(test.app.selectedDevice({}));
    staging.selectView(u"songs"_s);
    QTRY_VERIFY(staging.loaded());
    const auto &rows = staging.browser().rows();
    const auto index =
        std::find_if(rows.cbegin(), rows.cend(), [](const auto &row) { return row.canEdit; }) -
        rows.cbegin();
    QVERIFY(index < rows.size());
    const auto id = rows.at(index).id;
    auto *draft = staging.editDraft();
    ChooserControl cover;
    cover.setDraft(draft);
    cover.setShown(true);
    QVERIFY(!cover.canChoose());
    staging.act(BrowserModel::Edit, int(index), id);
    QVERIFY(draft->active());
    QVERIFY(cover.canChoose());
    cover.choose();
    QTRY_COMPARE(test.portal.title, draft->chooseCoverLabel());
    QCOMPARE(test.portal.options.value(u"directory"_s), QVariant(false));
    const auto path = test.portal.predictedPath();
    QVERIFY(test.portal.reply(test.server, path));
    const auto local = u"/home/tester/iput/Test cover.png"_s;
    QVERIFY(test.portal.respond(test.server, path, 0, localResult(local)));
    QTRY_COMPARE(draft->cover(), QUrl::fromLocalFile(local));
    QVERIFY(draft->dirty());

    test.portal.title.clear();
    cover.choose();
    QTRY_VERIFY(!test.portal.title.isEmpty());
    auto current = test.portal.predictedPath();
    QVERIFY(test.portal.reply(test.server, current));
    QVERIFY(test.portal.respond(test.server, current, 2));
    QTRY_COMPARE(test.app.notices()->count(), 1);
    const auto notices = test.app.notices();
    QVERIFY(notices->data(notices->index(0), notices->roleNames().key("message"))
                .toString()
                .startsWith(draft->chooseCoverLabel()));
    QCOMPARE(draft->cover(), QUrl::fromLocalFile(local));

    test.portal.title.clear();
    cover.choose();
    QTRY_VERIFY(!test.portal.title.isEmpty());
    current = test.portal.predictedPath();
    MockRequest closing;
    QVERIFY(test.server.registerObject(current, &closing, QDBusConnection::ExportAllSlots));
    draft->cancel();
    QTRY_COMPARE(closing.closes, 1);
    QVERIFY(!cover.pending());
    const auto cancelledCover = draft->cover();
    QVERIFY(test.portal.reply(test.server, current));
    const auto lateCover = u"/home/tester/iput/Different cover.png"_s;
    QVERIFY(cancelledCover != QUrl::fromLocalFile(lateCover));
    QVERIFY(test.portal.respond(test.server, current, 0, localResult(lateCover)));
    QTRY_COMPARE(closing.closes, 2);
    waitForPortalResponseCheckpoint(test);
    QVERIFY(!draft->active());
    QCOMPARE(draft->cover(), cancelledCover);
    QCOMPARE(test.app.notices()->count(), 1);
}

void PortalChooserTest::settingsWriterReadback() {
    AppFixture test;
    QVERIFY(test.start(u"wizard"_s));
    auto *device = test.app.selectedDevice({});
    QTRY_VERIFY((device = test.app.selectedDevice({})) && device->settingsReady());
    BrowserModel folders;
    folderModel(folders);
    QTRY_VERIFY(folders.loaded());
    SetupWizard setup;
    setup.setDevice(device);
    setup.setFolders(&folders);
    SettingsPanel settings;
    QCOMPARE(settings.device(), device);
    setup.editName(u"  Setup name  "_s);
    setup.advance();
    QTRY_COMPARE(setup.step(), 1);
    QTRY_VERIFY(!device->hasPendingSettings());
    QCOMPARE(device->name(), u"Setup name"_s);
    setup.skip();
    QTRY_COMPARE(setup.step(), 2);
    QTRY_VERIFY(setup.continueEnabled());
    device->setPlugAction(u"sync-eject"_s);
    QTRY_COMPARE(device->plugAction(), u"sync-eject"_s);
    QCOMPARE(setup.plugAction(), u"open"_s);
    QCOMPARE(setup.blockedPlugChoice(), ChoiceCatalog().plugActions().size() - 1);
    setup.advance();
    QTRY_VERIFY(!device->needsSetup());
    QCOMPARE(device->plugAction(), u"open"_s);
    QTRY_VERIFY(!device->hasPendingSettings());

    settings.editName(u"Discarded"_s);
    settings.selectDevice(nullptr);
    settings.selectDevice(device);
    settings.commitName();
    QCOMPARE(settings.nameText(), u"Setup name"_s);
    settings.editName(u" New name "_s);
    settings.commitName();
    ColorSelection color;
    color.setDevice(device);
    color.setEnabled(true);
    color.setPart(u"wheel"_s);
    QVERIFY(color.begin());
    test.app.reconnect();
    QVERIFY(!color.active());
    color.apply(u"#eeeeee"_s);
    QTRY_COMPARE(device->name(), u" New name "_s);
    QVERIFY(device->wheelColor() != u"#eeeeee"_s);
    color.setPart(u"body"_s);
    QVERIFY(color.begin());
    color.apply(u"#123456"_s);
    device->setAccent(u"wheel"_s);
    device->setVideoFraming(u"whole"_s);
    test.app.setAppIconStyle(u"drawing"_s);
    QTRY_COMPARE(device->bodyColor(), u"#123456"_s);
    QTRY_COMPARE(device->accent(), u"wheel"_s);
    QTRY_COMPARE(device->secondaryAccentColor(), u"#123456"_s);
    QTRY_COMPARE(device->videoFraming(), u"whole"_s);
    QTRY_COMPARE(test.app.appIconStyle(), u"drawing"_s);
    QCOMPARE(test.app.notices()->count(), 0);
}

void PortalChooserTest::renameAfterFailedColorSave() {
    AppFixture test;
    QVERIFY(test.start(u"idle"_s));
    DeviceHandle *device = nullptr;
    QTRY_VERIFY((device = test.app.selectedDevice(u"000A270021000001"_s)) &&
                device->settingsReady());
    FakeDevice *fake = nullptr;
    for (auto *candidate : test.daemon.findChildren<FakeDevice *>())
        if (candidate->property("Guid") == device->guid())
            fake = candidate;
    QVERIFY(fake);
    fake->setIpodName(u"Other iPod"_s);
    QTRY_VERIFY(device->canRenameIpod());
    const auto savedName = device->name();
    fake->settingsWriteFailure = u"Could not save the color."_s;
    device->writeSettings({{u"bodyColor"_s, u"#123456"_s}});
    QTRY_VERIFY(!device->hasPendingSettings());
    QVERIFY(!device->settingsError().isEmpty());
    fake->settingsWriteFailure.clear();
    SettingsPanel panel;
    panel.selectDevice(device);
    panel.renameIpod();
    QTRY_COMPARE(fake->renameRequests, QList<QString>{savedName});
    QTRY_COMPARE(device->ipodName(), savedName);
    QCOMPARE(device->name(), savedName);
}

void PortalChooserTest::renameReversesPendingNameSave() {
    AppFixture test;
    QVERIFY(test.start(u"idle"_s));
    DeviceHandle *device = nullptr;
    QTRY_VERIFY((device = test.app.selectedDevice(u"000A270021000001"_s)) &&
                device->settingsReady());
    FakeDevice *fake = nullptr;
    for (auto *candidate : test.daemon.findChildren<FakeDevice *>())
        if (candidate->property("Guid") == device->guid())
            fake = candidate;
    QVERIFY(fake);
    fake->setIpodName(u"Other iPod"_s);
    QTRY_VERIFY(device->canRenameIpod());
    SettingsPanel panel;
    panel.selectDevice(device);
    const auto savedName = device->name();
    panel.editName(u"Pending name"_s);
    panel.commitName();
    QVERIFY(device->hasPendingSettings());
    QCOMPARE(device->name(), savedName);
    panel.editName(savedName);
    panel.renameIpod();
    QTRY_COMPARE(fake->renameRequests, QList<QString>{savedName});
    QTRY_VERIFY(!device->hasPendingSettings());
    QCOMPARE(device->name(), savedName);
    QTRY_COMPARE(device->ipodName(), savedName);
}

void PortalChooserTest::renameWaitsForFailedNameSave() {
    AppFixture test;
    QVERIFY(test.start(u"idle"_s));
    DeviceHandle *device = nullptr;
    QTRY_VERIFY((device = test.app.selectedDevice(u"000A270021000001"_s)) &&
                device->settingsReady());
    FakeDevice *fake = nullptr;
    for (auto *candidate : test.daemon.findChildren<FakeDevice *>())
        if (candidate->property("Guid") == device->guid())
            fake = candidate;
    QVERIFY(fake);
    fake->setIpodName(u"Other iPod"_s);
    QTRY_VERIFY(device->canRenameIpod());
    fake->settingsWriteFailure = u"Could not save the name."_s;
    SettingsPanel panel;
    panel.selectDevice(device);
    const auto savedName = device->name();
    panel.editName(u"Unsaved name"_s);
    panel.renameIpod();
    QVERIFY(device->renamingIpod());
    QTRY_VERIFY(!device->renamingIpod());
    QVERIFY(!device->settingsError().isEmpty());
    QVERIFY(!device->hasPendingSettings());
    QVERIFY(fake->renameRequests.isEmpty());
    QCOMPARE(device->name(), savedName);
    QCOMPARE(device->ipodName(), u"Other iPod"_s);
}

void PortalChooserTest::syncAndEjectIntents() {
    AppFixture test;
    QVERIFY(test.start(u"idle"_s));
    DeviceHandle *device = nullptr;
    QTRY_VERIFY((device = test.app.selectedDevice(u"000A270021000001"_s)) &&
                device->settingsReady());
    QVERIFY(device->canSync());
    QVERIFY(device->canSyncAndEject());
    QVERIFY(!device->syncEjectLinked());
    device->setSyncEjectLinked(true);
    QTRY_VERIFY(device->syncEjectLinked());
    QTRY_VERIFY(!device->hasPendingSettings());
    device->syncAndEject();
    QTRY_COMPARE(device->connectionState(), u"syncing"_s);
    QVERIFY(!device->canSyncAndEject());
    QTRY_COMPARE(device->connectionState(), u"safe-to-unplug"_s);
    QVERIFY(!device->canSyncAndEject());
    QVERIFY(device->syncEjectLinked());
    device->setSyncEjectLinked(false);
    QTRY_VERIFY(!device->syncEjectLinked());
    QCOMPARE(persistentNotices(*test.app.notices()), 0);
}

void PortalChooserTest::stopSyncIntent() {
    AppFixture test;
    QVERIFY(test.start(u"idle"_s));
    DeviceHandle *device = nullptr;
    QTRY_VERIFY((device = test.app.selectedDevice(u"000A270021000001"_s)) && device->canSync());
    QVERIFY(!device->syncing());
    QVERIFY(!device->canStopSync());
    device->syncAndEject();
    QTRY_VERIFY(device->syncing() && device->canStopSync());
    QVERIFY(!device->canEject());
    QVERIFY(!device->canSyncAndEject());
    device->stopSync();
    QTRY_COMPARE(device->connectionState(), u"ready"_s);
    QVERIFY(!device->syncing());
    QVERIFY(!device->canStopSync());
    QVERIFY(device->canEject());
    QCOMPARE(persistentNotices(*test.app.notices()), 0);
}

QTEST_GUILESS_MAIN(PortalChooserTest)
#include "tst_portal_chooser.moc"
