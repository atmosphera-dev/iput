// SPDX-License-Identifier: GPL-3.0-or-later
#include "file-manager-reveal.h"

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QDBusUnixFileDescriptor>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace iput::app;
using namespace Qt::StringLiterals;

class FakeFileManager : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.FileManager1")

public:
    QStringList items, folders;
    QString startupId = u"unset"_s;

public slots:
    void ShowItems(const QStringList &uris, const QString &startup) {
        items += uris;
        startupId = startup;
    }
    void ShowFolders(const QStringList &uris, const QString &startup) {
        folders += uris;
        startupId = startup;
    }
};

class FakeOpenUri : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.OpenURI")

public:
    QStringList targets;

public slots:
    QDBusObjectPath OpenDirectory(const QString &, const QDBusUnixFileDescriptor &fd,
                                  const QVariantMap &) {
        // Both ends run in this process, so the received descriptor names the same file.
        targets.append(QFile::symLinkTarget(u"/proc/self/fd/%1"_s.arg(fd.fileDescriptor())));
        return QDBusObjectPath(u"/org/freedesktop/portal/desktop/request/1_1/reveal"_s);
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
        if (!finished.wait(5000))
            return RevealRoute::Failed;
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
};

QTEST_GUILESS_MAIN(FileManagerRevealTest)
#include "tst_file_manager_reveal.moc"
