// SPDX-License-Identifier: GPL-3.0-or-later
#include "portal-chooser.h"

#include <QDBusContext>
#include <QDBusMetaType>
#include <QDBusObjectPath>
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
        call = message();
        options = args;
        parentWindow = parent;
        title = caption;
        return {};
    }
};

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
};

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
    PortalChooser chooser;
    QSignalSpy errors(&chooser, &PortalChooser::failed);
    const auto id = chooser.chooseFolder(u"Pick folder"_s);
    QTRY_COMPARE(errors.size(), 1);
    QCOMPARE(errors.at(0).at(0).toInt(), id);
    QVERIFY(errors.at(0).at(1).toString().contains(u"unavailable"_s));
    QVERIFY(!chooser.busy());
}

QTEST_GUILESS_MAIN(PortalChooserTest)
#include "tst_portal_chooser.moc"
