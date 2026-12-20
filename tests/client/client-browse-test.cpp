// SPDX-License-Identifier: GPL-3.0-or-later
#include "fixture.h"
#include "iput-dbus-contract.h"
#include "service-connection.h"

#include <QDBusMetaType>
#include <QDir>
#include <QScopeGuard>
#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;

class ClientBrowseTest : public QObject {
    Q_OBJECT
private slots:
    void libraryAlbumsForDevice() {
        qDBusRegisterMetaType<Rows>();
        qDBusRegisterMetaType<QList<QDBusObjectPath>>();
        // Use a different connection so the client sends a marshalled D-Bus request.
        const auto connectionName = u"browse-fixture"_s;
        const auto disconnect =
            qScopeGuard([&] { QDBusConnection::disconnectFromBus(connectionName); });
        auto bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, connectionName);
        QVERIFY(bus.isConnected());
        FakeService fixture(bus);
        fixture.setCliFixture({true});
        QVERIFY(fixture.start(u"idle"_s));
        QVERIFY(bus.registerService(QString::fromLatin1(iput::dbus::Service)));

        const auto device = QString::fromLatin1(iput::dbus::Devices) + u"000A270021000001"_s;
        ServiceConnection service;
        QSignalSpy replies(&service, &ServiceConnection::intentFinished);
        service.start();
        QTRY_VERIFY(service.ready());
        QVERIFY(service.snapshot().devices.contains(device));

        const auto id =
            service.browse({BrowseTarget::Surface::Library, QDBusObjectPath(device)}, u"albums"_s);
        QTRY_COMPARE(replies.size(), 1);
        const auto &reply = replies.first();
        QCOMPARE(reply[0].toULongLong(), id);
        QCOMPARE(reply[2].toString(), QString());
        const auto result = reply[1].value<BrowseResult>();
        QVERIFY(!result.rows.isEmpty());
        QVERIFY(!result.summary.isEmpty());

        const auto folder = QDir::home().filePath(u"Other Music"_s);
        BrowseQuery query;
        query.folder = folder;
        for (const auto &target : {BrowseTarget{}, BrowseTarget{BrowseTarget::Surface::Library,
                                                                QDBusObjectPath(device)}}) {
            replies.clear();
            const auto scoped = service.browse(target, u"albums"_s, query);
            QTRY_COMPARE(replies.size(), 1);
            QCOMPARE(replies.first().at(0).toULongLong(), scoped);
            QCOMPARE(replies.first().at(2).toString(), QString());
            const auto albums = replies.first().at(1).value<BrowseResult>();
            QCOMPARE(albums.rows.size(), 2);
            QCOMPARE(albums.summary, u"2 albums"_s);
            QCOMPARE(albums.rows.last().title, u"Shared Album"_s);
            QCOMPARE(albums.rows.last().count, 1u);
            QCOMPARE(albums.rows.last().stageIds.size(), 1);
            auto group = query;
            group.groupKind = u"album"_s;
            group.groupId = albums.rows.last().id;
            replies.clear();
            service.browse(target, u"members"_s, group);
            QTRY_COMPARE(replies.size(), 1);
            QCOMPARE(replies.first().at(2).toString(), QString());
            const auto members = replies.first().at(1).value<BrowseResult>();
            QCOMPARE(members.rows.size(), 1);
            QCOMPARE(members.rows.first().title, u"Scoped remote"_s);
            QCOMPARE(members.summary, u"1 item"_s);
        }
    }
};

QTEST_GUILESS_MAIN(ClientBrowseTest)
#include "client-browse-test.moc"
