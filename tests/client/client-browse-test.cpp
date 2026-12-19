// SPDX-License-Identifier: GPL-3.0-or-later
#include "fixture.h"
#include "iput-dbus-contract.h"
#include "service-connection.h"

#include <QDBusMetaType>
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
    }
};

QTEST_GUILESS_MAIN(ClientBrowseTest)
#include "client-browse-test.moc"
