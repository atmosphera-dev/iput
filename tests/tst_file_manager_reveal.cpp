// SPDX-License-Identifier: GPL-3.0-or-later
#include "file-manager-reveal.h"

#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace iput::app;
using namespace Qt::StringLiterals;

class FakeFileManager : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.FileManager1")

public:
    QStringList items, folders;
    QString startupId = u"unset"_s;
    bool fails = false;

public slots:
    void ShowItems(const QStringList &uris, const QString &startup) {
        items += uris;
        startupId = startup;
    }
    void ShowFolders(const QStringList &uris, const QString &startup) {
        if (fails) {
            sendErrorReply(QDBusError::Failed, u"No file manager window"_s);
            return;
        }
        folders += uris;
        startupId = startup;
    }
};

class FakePortalRequest : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Request")
public:
    int closes = 0;
public slots:
    void Close() { ++closes; }
};

class FakeOpenUri : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.OpenURI")

public:
    QStringList targets;
    uint responseCode = 0;
    bool respond = true, lateHandle = false;
    FakePortalRequest request;

public slots:
    QDBusObjectPath OpenDirectory(const QString &, const QDBusUnixFileDescriptor &fd,
                                  const QVariantMap &options) {
        // Both ends run in this process, so the received descriptor names the same file.
        targets.append(QFile::symLinkTarget(u"/proc/self/fd/%1"_s.arg(fd.fileDescriptor())));
        auto sender = message().service().mid(1);
        sender.replace(u'.', u'_');
        const auto path = u"/org/freedesktop/portal/desktop/request/%1/%2"_s.arg(
            sender, options.value(u"handle_token"_s).toString());
        auto bus = connection();
        if (lateHandle) {
            setDelayedReply(true);
            const auto call = message();
            const auto late = path + u"_late"_s;
            QTimer::singleShot(6000, this, [this, bus, call, late]() mutable {
                bus.registerObject(late, &request, QDBusConnection::ExportAllSlots);
                bus.send(
                    call.createReply(QVariantList{QVariant::fromValue(QDBusObjectPath(late))}));
            });
            return QDBusObjectPath(late);
        }
        bus.registerObject(path, &request, QDBusConnection::ExportAllSlots);
        if (!respond)
            return QDBusObjectPath(path);
        QTimer::singleShot(0, this, [this, bus, path] {
            auto signal = QDBusMessage::createSignal(path, u"org.freedesktop.portal.Request"_s,
                                                     u"Response"_s);
            signal << responseCode << QVariantMap{};
            bus.send(signal);
        });
        return QDBusObjectPath(path);
    }
};

class FileManagerRevealTest : public QObject {
    Q_OBJECT

    const QString fileManager = u"org.freedesktop.FileManager1"_s;
    const QString portal = u"org.freedesktop.portal.Desktop"_s;
    QDBusConnection server =
        QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"reveal-test-server"_s);
    QTemporaryDir dir;
    QString folder, file;
    QList<QUrl> opened;
    bool openerWorks = true;

    std::unique_ptr<FileManagerReveal> reveal() {
        return std::make_unique<FileManagerReveal>(QDBusConnection::sessionBus(),
                                                   [this](const QUrl &url) {
                                                       opened.append(url);
                                                       return openerWorks;
                                                   });
    }

    static RevealRoute routeOf(FileManagerReveal &reveal, const std::function<void()> &show) {
        QSignalSpy finished(&reveal, &FileManagerReveal::finished);
        show();
        if (finished.isEmpty() && !finished.wait(10000)) {
            QTest::qFail("File-manager reveal did not emit completion", __FILE__, __LINE__);
            return RevealRoute::Failed;
        }
        return finished.first().at(1).value<RevealRoute>();
    }

private slots:
    void initTestCase() {
        QVERIFY(server.isConnected());
        QVERIFY(dir.isValid());
        folder = dir.filePath(u"Russian Rock"_s);
        file = folder + u"/01 a b#.mp3"_s;
        QVERIFY(QDir().mkpath(folder));
        QFile media(file);
        QVERIFY(media.open(QIODevice::WriteOnly));
    }

    void init() {
        opened.clear();
        openerWorks = true;
        server.unregisterService(fileManager);
        server.unregisterService(portal);
        server.unregisterObject(u"/org/freedesktop/FileManager1"_s);
        server.unregisterObject(u"/org/freedesktop/portal/desktop"_s);
    }

    void fileManagerReceivesTheUri() {
        FakeFileManager manager;
        QVERIFY(server.registerObject(u"/org/freedesktop/FileManager1"_s, &manager,
                                      QDBusConnection::ExportAllSlots));
        QVERIFY(server.registerService(fileManager));
        auto owned = reveal();
        auto &revealer = *owned;
        QCOMPARE(routeOf(revealer, [&] { revealer.showItem(file); }), RevealRoute::FileManager1);
        const auto uri = QUrl::fromLocalFile(file).toString(QUrl::FullyEncoded);
        QVERIFY(uri.contains(u"01%20a%20b%23.mp3"_s));
        QCOMPARE(manager.items, QStringList{uri});
        QCOMPARE(manager.startupId, QString());
        QCOMPARE(routeOf(revealer, [&] { revealer.showFolder(folder); }),
                 RevealRoute::FileManager1);
        QCOMPARE(manager.folders,
                 QStringList{QUrl::fromLocalFile(folder).toString(QUrl::FullyEncoded)});
        QVERIFY(opened.isEmpty());
    }

    void portalWithoutFileManager() {
        FakeOpenUri openUri;
        QVERIFY(server.registerObject(u"/org/freedesktop/portal/desktop"_s, &openUri,
                                      QDBusConnection::ExportAllSlots));
        QVERIFY(server.registerService(portal));
        auto owned = reveal();
        auto &revealer = *owned;
        QCOMPARE(routeOf(revealer, [&] { revealer.showItem(file); }), RevealRoute::Portal);
        QCOMPARE(routeOf(revealer, [&] { revealer.showFolder(folder); }), RevealRoute::Portal);
        QCOMPARE(openUri.targets, (QStringList{file, folder}));
        QVERIFY(opened.isEmpty());
    }

    void openerWithoutEither() {
        auto owned = reveal();
        auto &revealer = *owned;
        QCOMPARE(routeOf(revealer, [&] { revealer.showItem(file); }), RevealRoute::Opener);
        QCOMPARE(routeOf(revealer, [&] { revealer.showFolder(folder); }), RevealRoute::Opener);
        // An item opens its folder; the opener cannot select it.
        QCOMPARE(opened, (QList<QUrl>{QUrl::fromLocalFile(folder), QUrl::fromLocalFile(folder)}));
        openerWorks = false;
        QCOMPARE(routeOf(revealer, [&] { revealer.showFolder(folder); }), RevealRoute::Failed);
        QCOMPARE(routeOf(revealer, [&] { revealer.showFolder(u"relative"_s); }),
                 RevealRoute::Failed);
    }

    void fileManagerErrorFallsBack() {
        FakeFileManager manager;
        manager.fails = true;
        QVERIFY(server.registerObject(u"/org/freedesktop/FileManager1"_s, &manager,
                                      QDBusConnection::ExportAllSlots));
        QVERIFY(server.registerService(fileManager));
        auto owned = reveal();
        QCOMPARE(routeOf(*owned, [&] { owned->showFolder(folder); }), RevealRoute::Opener);
        QCOMPARE(opened, QList<QUrl>{QUrl::fromLocalFile(folder)});
    }

    void portalAcceptanceIsNotSuccess() {
        FakeOpenUri openUri;
        openUri.responseCode = 2;
        QVERIFY(server.registerObject(u"/org/freedesktop/portal/desktop"_s, &openUri,
                                      QDBusConnection::ExportAllSlots));
        QVERIFY(server.registerService(portal));
        auto owned = reveal();
        QCOMPARE(routeOf(*owned, [&] { owned->showFolder(folder); }), RevealRoute::Opener);
        QCOMPARE(opened, QList<QUrl>{QUrl::fromLocalFile(folder)});
    }

    void portalWithoutOpenUriFallsBack() {
        FakeFileManager wrongInterface;
        QVERIFY(server.registerObject(u"/org/freedesktop/portal/desktop"_s, &wrongInterface,
                                      QDBusConnection::ExportAllSlots));
        QVERIFY(server.registerService(portal));
        auto owned = reveal();
        QCOMPARE(routeOf(*owned, [&] { owned->showFolder(folder); }), RevealRoute::Opener);
        QCOMPARE(opened, QList<QUrl>{QUrl::fromLocalFile(folder)});
    }

    void pendingPortalIsClosedBeforeAbandonment_data() {
        QTest::addColumn<bool>("lateHandle");
        QTest::newRow("accepted") << false;
        QTest::newRow("late-handle") << true;
    }

    void pendingPortalIsClosedBeforeAbandonment() {
        QFETCH(bool, lateHandle);
        FakeOpenUri openUri;
        openUri.respond = false;
        openUri.lateHandle = lateHandle;
        QVERIFY(server.registerObject(u"/org/freedesktop/portal/desktop"_s, &openUri,
                                      QDBusConnection::ExportAllSlots));
        QVERIFY(server.registerService(portal));
        auto owned = reveal();
        QSignalSpy finished(owned.get(), &FileManagerReveal::finished);
        QCOMPARE(routeOf(*owned, [&] { owned->showFolder(folder); }), RevealRoute::Opener);
        QTRY_COMPARE(openUri.request.closes, 1);
        QCOMPARE(finished.size(), 1);
        QCOMPARE(opened, QList<QUrl>{QUrl::fromLocalFile(folder)});
    }

    void defaultOpener_data() {
        QTest::addColumn<int>("exitCode");
        QTest::newRow("opened") << 0;
        QTest::newRow("handler-failed") << 1;
    }

    void defaultOpener() {
        QFETCH(int, exitCode);
        QFile script(dir.filePath(u"xdg-open"_s));
        QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
        script.write("#!/bin/sh\nprintf '%s' \"$1\" > \"$IPUT_REVEAL_TEST_RESULT\"\nexit " +
                     QByteArray::number(exitCode) + '\n');
        script.close();
        QVERIFY(script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto oldPath = qgetenv("PATH");
        const auto oldResult = qgetenv("IPUT_REVEAL_TEST_RESULT");
        const auto restore = qScopeGuard([&] {
            qputenv("PATH", oldPath);
            qputenv("IPUT_REVEAL_TEST_RESULT", oldResult);
        });
        qputenv("PATH", QFile::encodeName(dir.path()) + ':' + oldPath);
        const auto resultPath = dir.filePath(u"opened-path"_s);
        qputenv("IPUT_REVEAL_TEST_RESULT", QFile::encodeName(resultPath));
        FileManagerReveal revealer;
        QCOMPARE(routeOf(revealer, [&] { revealer.showFolder(folder); }),
                 exitCode == 0 ? RevealRoute::Opener : RevealRoute::Failed);
        QFile result(resultPath);
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), folder.toUtf8());
    }
};

QTEST_GUILESS_MAIN(FileManagerRevealTest)
#include "tst_file_manager_reveal.moc"
