// SPDX-License-Identifier: GPL-3.0-or-later
#include "iput-dbus-contract.h"
#include "job-tracker.h"
#include "service-connection.h"

#include <QDBusError>
#include <QDBusConnectionInterface>
#include <QDBusReply>
#include <QDBusVirtualObject>
#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;
namespace contract = iput::dbus;

namespace {
const auto device = QString::fromLatin1(contract::Devices) + u"000A270001020304"_s;
const auto missingJob = QString::fromLatin1(contract::Jobs) + u"1"_s;
const auto deniedJob = QString::fromLatin1(contract::Jobs) + u"2"_s;
const auto activeJob = QString::fromLatin1(contract::Jobs) + u"3"_s;
const auto name = QString::fromLatin1(contract::Service);

class Stub : public QDBusVirtualObject {
public:
    QString introspect(const QString &) const override { return {}; }

    bool handleMessage(const QDBusMessage &message, const QDBusConnection &bus) override {
        if (message.member() != u"GetAll"_s)
            return false;
        const auto path = message.path();
        if (path == missingJob)
            return bus.send(message.createErrorReply(QDBusError::UnknownObject, u"Expired"_s));
        if (path == deniedJob)
            return bus.send(message.createErrorReply(QDBusError::AccessDenied, u"Denied"_s));

        QVariantMap properties;
        if (path == QString::fromLatin1(contract::Root)) {
            properties = {
                {u"ApiVersion"_s, 1u},
                {u"Devices"_s, QVariant::fromValue(QList{QDBusObjectPath(device)})},
                {u"Jobs"_s, QVariant::fromValue(listJob ? QList{QDBusObjectPath(activeJob)}
                                                        : QList<QDBusObjectPath>{})}};
        } else if (path == device) {
            properties.insert(u"State"_s, state);
        } else if (path == activeJob) {
            if (!jobExported)
                return bus.send(message.createErrorReply(QDBusError::UnknownObject, u"Expired"_s));
            properties.insert(u"State"_s, jobState);
            properties.insert(u"ErrorCode"_s, QString());
            properties.insert(u"Message"_s, jobMessage);
        } else {
            return false;
        }
        return bus.send(message.createReply(QVariant::fromValue(properties)));
    }

    QString state = u"ready"_s;
    QString jobState = u"running"_s;
    QString jobMessage;
    bool listJob = false;
    bool jobExported = true;
};
} // namespace

class ClientJobsTest : public QObject {
    Q_OBJECT

private slots:
    void removalResolvesOnceAndRejectsStaleReply() {
        JobTracker job;
        QVariantMap running{{"State", "running"}};
        QVERIFY(job.applyReply(running));
        QVERIFY(job.result().state.isEmpty());
        QVERIFY(job.onRemoved({}));
        QVERIFY(job.removed());
        QCOMPARE(job.result().state, unknownJobResult().state);
        QVERIFY(!job.applyReply(running));
        QVERIFY(!job.onRemoved({{"State", "done"}}));
        job.observeResult({u"done"_s, {}, {}});
        QCOMPARE(job.result().state, unknownJobResult().state);
    }

    void removalPreservesTerminalResult() {
        JobTracker fromState;
        QVERIFY(fromState.onRemoved({{"State", "done"}, {"SkippedCount", 2u}}));
        QCOMPARE(fromState.result().state, u"done"_s);
        QCOMPARE(fromState.result().skippedCount, 2u);

        JobTracker fromFinished;
        fromFinished.observeResult({u"cancelled"_s, u"Cancelled"_s, u"Original result"_s});
        QVariantMap running{{"State", "running"}};
        QVERIFY(fromFinished.applyReply(running));
        QCOMPARE(running.value("State").toString(), u"cancelled"_s);
        QVERIFY(fromFinished.onRemoved({}));
        QCOMPARE(fromFinished.result().message, u"Original result"_s);
    }

    void terminalResultSurvivesExpiryWhileExported_data() {
        QTest::addColumn<bool>("ownerLoss");
        QTest::newRow("interface-removed") << false;
        QTest::newRow("owner-lost") << true;
    }

    void terminalResultSurvivesExpiryWhileExported() {
        QFETCH(bool, ownerLoss);
        const auto serverName = u"iput-long-lived-job"_s;
        auto server = QDBusConnection::connectToBus(QDBusConnection::SessionBus, serverName);
        const auto root = QString::fromLatin1(contract::Root);
        Stub stub;
        stub.listJob = true; // The client still has a cached inventory entry for this job.
        stub.jobState = u"done"_s;
        stub.jobMessage = u"Saved result"_s;
        QVERIFY(server.registerVirtualObject(root, &stub, QDBusConnection::SubPath));
        QVERIFY(server.registerService(name));
        const auto owner = server.baseService();
        ServiceConnection client(QDBusConnection::sessionBus(), nullptr, 0);
        QSignalSpy outcomes(&client, &ServiceConnection::operationFinished);
        client.start();
        QVERIFY(outcomes.wait());
        // Process the zero-duration cache timer while the daemon still exports the job.
        QCoreApplication::processEvents();
        QVERIFY(client.snapshot().jobs.contains(activeJob));
        const auto whileExported = client.jobResult(activeJob, owner);

        bool observedLoss = false;
        JobResult atLoss;
        connect(&client, &ServiceConnection::changed, &client, [&] {
            if (!observedLoss && (ownerLoss ? client.owner().isEmpty()
                                            : !client.snapshot().jobs.contains(activeJob))) {
                observedLoss = true;
                atLoss = client.jobResult(activeJob, owner);
            }
        });
        stub.listJob = false;
        stub.jobExported = false;
        if (ownerLoss) {
            QVERIFY(server.unregisterService(name));
        } else {
            auto removed = QDBusMessage::createSignal(root, u"org.freedesktop.DBus.ObjectManager"_s,
                                                      u"InterfacesRemoved"_s);
            removed << QVariant::fromValue(QDBusObjectPath(activeJob))
                    << QStringList{QString::fromLatin1(contract::JobInterface)};
            QVERIFY(server.send(removed));
        }
        QTRY_VERIFY(observedLoss);
        QCOMPARE(atLoss.state, u"done"_s);
        QCOMPARE(atLoss.message, stub.jobMessage);
        QCOMPARE(whileExported.state, u"done"_s);
        QCOMPARE(whileExported.message, stub.jobMessage);
        QCOMPARE(outcomes.size(), 1);
        QTRY_VERIFY(client.jobResult(activeJob, owner).state.isEmpty());
        server.unregisterService(name);
        QDBusConnection::disconnectFromBus(serverName);
    }

    void missingJobRefreshesDevices() {
        auto server = QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"iput-stub"_s);
        QVERIFY(server.isConnected());
        Stub stub;
        QVERIFY(server.registerVirtualObject(QString::fromLatin1(contract::Root), &stub,
                                             QDBusConnection::SubPath));
        QVERIFY(server.registerService(name));
        ServiceConnection client;
        QSignalSpy finished(&client, &ServiceConnection::jobFinished);
        QSignalSpy failed(&client, &ServiceConnection::jobReadFailed);
        client.start();
        QTRY_VERIFY(client.ready());
        QCOMPARE(client.snapshot().devices.value(device).value(u"State"_s).toString(), u"ready"_s);

        stub.state = u"safe-to-unplug"_s;
        client.watchJob(missingJob);
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(client.jobResult(missingJob).state, unknownJobResult().state);
        QCOMPARE(failed.size(), 0);
        QTRY_COMPARE(client.snapshot().devices.value(device).value(u"State"_s).toString(),
                     stub.state);

        client.watchJob(deniedJob);
        QTRY_COMPARE(failed.size(), 1);
        QCOMPARE(finished.size(), 1);

        client.watchJob(activeJob);
        QTRY_VERIFY(client.snapshot().jobs.contains(activeJob));
        QVERIFY(server.unregisterService(name));
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(client.jobResult(activeJob).state, unknownJobResult().state);
        QVERIFY(client.snapshot().devices.isEmpty());
        QCOMPARE(failed.size(), 1);
        QDBusConnection::disconnectFromBus(u"iput-stub"_s);
    }

    void ownerReplacementDoesNotReuseJobResults() {
        using Bus = QDBusConnectionInterface;
        auto first = QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"iput-first"_s);
        auto second = QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"iput-second"_s);
        Stub original, replacement;
        const auto root = QString::fromLatin1(contract::Root);
        QVERIFY(first.registerVirtualObject(root, &original, QDBusConnection::SubPath));
        QVERIFY(second.registerVirtualObject(root, &replacement, QDBusConnection::SubPath));
        QCOMPARE(first.interface()
                     ->registerService(name, Bus::DontQueueService, Bus::AllowReplacement)
                     .value(),
                 Bus::ServiceRegistered);
        ServiceConnection client;
        QSignalSpy finished(&client, &ServiceConnection::jobFinished);
        client.start();
        QTRY_VERIFY(client.ready());
        const auto oldOwner = client.owner();
        client.watchJob(activeJob);
        QTRY_VERIFY(client.snapshot().jobs.contains(activeJob));
        QCOMPARE(second.interface()
                     ->registerService(name, Bus::ReplaceExistingService, Bus::DontAllowReplacement)
                     .value(),
                 Bus::ServiceRegistered);
        QTRY_VERIFY(client.owner() == second.baseService() && client.ready());
        QCOMPARE(finished.size(), 1);
        QCOMPARE(client.jobResult(activeJob, oldOwner).state, unknownJobResult().state);
        QVERIFY(client.jobResult(activeJob).state.isEmpty());
        replacement.jobState = u"done"_s;
        client.watchJob(activeJob);
        QTRY_COMPARE(client.jobResult(activeJob).state, u"done"_s);
        QCOMPARE(client.jobResult(activeJob, oldOwner).state, unknownJobResult().state);
        const auto newOwner = client.owner();
        QVERIFY(QMetaObject::invokeMethod(&client, "disconnected"));
        QCOMPARE(client.jobResult(activeJob, newOwner).state, u"done"_s);
        QDBusConnection::disconnectFromBus(u"iput-first"_s);
        QDBusConnection::disconnectFromBus(u"iput-second"_s);
    }
};

QTEST_GUILESS_MAIN(ClientJobsTest)
#include "client-jobs-test.moc"
