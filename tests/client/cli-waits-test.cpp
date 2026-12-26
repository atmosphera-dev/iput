// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the actual CLI adapters as well as their shared wait contract.
#define main iputMain
#include "../../cli/main.cpp"
#undef main
#include "wait-until.h"

#include <QAbstractEventDispatcher>
#include <QDBusVirtualObject>
#include <QJsonDocument>
#include <QtTest>

namespace {
const auto rootPath = QString::fromLatin1(iput::dbus::Root);
const auto serviceName = QString::fromLatin1(iput::dbus::Service);
const auto jobPath = QString::fromLatin1(iput::dbus::Jobs) + u"1"_s;

class OrderedServer final : public QDBusVirtualObject {
public:
    QString introspect(const QString &) const override { return {}; }

    bool handleMessage(const QDBusMessage &request, const QDBusConnection &bus) override {
        if (request.member() == u"GetAll") {
            if (request.path() == jobPath) {
                heldJob = request;
                return true;
            }
            if (request.path() != rootPath)
                return false;
            const QVariantMap properties{{"ApiVersion", 1u},
                                         {"State", "idle"},
                                         {"LibrarySummary", "Ordered snapshot"},
                                         {"SettingsRevision", QString::number(patches.size())},
                                         {"Devices", QVariant::fromValue(QList<QDBusObjectPath>{})},
                                         {"Jobs", QVariant::fromValue(jobs)}};
            return bus.send(request.createReply(QVariant::fromValue(properties)));
        }
        if (request.member() == u"UpdateSettings") {
            patches.append(request.arguments().last().toString());
            return bus.send(request.createReply(QString::number(patches.size())));
        }
        return false;
    }

    bool announceJob(const QDBusConnection &bus) {
        jobs = {QDBusObjectPath(jobPath)};
        auto signal = QDBusMessage::createSignal(rootPath, u"org.freedesktop.DBus.Properties"_s,
                                                 u"PropertiesChanged"_s);
        signal << serviceName << QVariantMap{{"Jobs", QVariant::fromValue(jobs)}} << QStringList{};
        return bus.send(signal);
    }

    bool jobHeld() const { return heldJob.type() == QDBusMessage::MethodCallMessage; }

    bool releaseJob(const QDBusConnection &bus) {
        return bus.send(heldJob.createReply(
            QVariant::fromValue(QVariantMap{{"State", "running"}, {"Kind", "scan"}})));
    }

    QList<QDBusObjectPath> jobs;
    QDBusMessage heldJob;
    QStringList patches;
};
} // namespace

class CliWaitsTest : public QObject {
    Q_OBJECT

private slots:
    void alreadyTrue() {
        QEventLoop loop;
        int checks = 0;
        QVERIFY(waitUntil([&] { return ++checks == 1; }, loop));
        QCOMPARE(checks, 1);
    }

    void severalWakeups() {
        QEventLoop loop;
        int wakeups = 0;
        QTimer wake;
        connect(&wake, &QTimer::timeout, &loop, [&] {
            ++wakeups;
            loop.quit();
        });
        wake.start(0);
        QVERIFY(waitUntil([&] { return wakeups == 3; }, loop));
        QCOMPARE(wakeups, 3);
    }

    void transientCompletion() {
        QEventLoop loop;
        QStringList events;
        bool done = false;
        QTimer wake;
        connect(&wake, &QTimer::timeout, &loop, [&] {
            done = true;
            events.append(u"wake"_s);
            loop.quit();
            if (events.size() == 1) {
                done = false;
                events.append(u"pending-again"_s);
            }
        });
        wake.start(0);
        QVERIFY(waitUntil([&] { return done; }, loop));
        QCOMPARE(events, (QStringList{u"wake"_s, u"pending-again"_s, u"wake"_s}));
    }

    void deadlineExpires() {
        QEventLoop loop;
        QTimer deadline;
        deadline.setSingleShot(true);
        connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
        deadline.start(0);
        QVERIFY(!waitUntil([] { return false; }, loop, &deadline));
        QVERIFY(!deadline.isActive());
    }

    void inactiveDeadline() {
        QEventLoop loop;
        QTimer deadline;
        QVERIFY(!waitUntil([] { return false; }, loop, &deadline));
    }

    void errorEndsWait() {
        QEventLoop loop;
        QString error, observed;
        QTimer::singleShot(0, &loop, [&] {
            error = u"Service unavailable"_s;
            loop.quit();
        });
        QVERIFY(waitUntil(
            [&] {
                observed = error;
                return !observed.isEmpty();
            },
            loop));
        QCOMPARE(observed, error);
    }

    void init() {
        m_server = QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"cli-waits"_s);
        m_stub = std::make_unique<OrderedServer>();
        QVERIFY(m_server.registerVirtualObject(rootPath, m_stub.get(), QDBusConnection::SubPath));
        QVERIFY(m_server.registerService(serviceName));
    }

    void cleanup() {
        m_server.unregisterService(serviceName);
        QDBusConnection::disconnectFromBus(u"cli-waits"_s);
        m_server = QDBusConnection(u"disconnected"_s);
        m_stub.reset();
    }

    void settingsPendingAgainAfterWakeup() {
        ServiceConnection service;
        service.start();
        QTRY_VERIFY(service.ready());
        SettingsWriter writer(service, {});
        bool enqueuedAgain = false;
        // Install after applySettings has installed its wake-up connection.
        QTimer::singleShot(0, &writer, [&] {
            connect(&writer, &SettingsWriter::changed, &writer, [&] {
                if (!writer.pending() && !enqueuedAgain) {
                    enqueuedAgain = true;
                    writer.enqueue({{"appIconStyle", "drawing"}});
                }
            });
        });
        QCOMPARE(applySettings(writer, {{"appIconStyle", "neon"}}), 0);
        QVERIFY(enqueuedAgain);
        QVERIFY2(!writer.pending(), "CLI reported a successful save while the writer was pending");
        QCOMPARE(m_stub->patches.size(), 2);
        QCOMPARE(QJsonDocument::fromJson(m_stub->patches[0].toUtf8()).object(),
                 (QJsonObject{{"appIconStyle", "neon"}}));
        QCOMPARE(QJsonDocument::fromJson(m_stub->patches[1].toUtf8()).object(),
                 (QJsonObject{{"appIconStyle", "drawing"}}));
        QCOMPARE(service.settingsRevision({}), u"2"_s);
    }

    void newJobAfterReadyWakeup() {
        ServiceConnection service;
        bool reordered = false;
        // Install after waitForSnapshot has installed its wake-up connection.
        QTimer::singleShot(0, &service, [&] {
            connect(&service, &ServiceConnection::changed, &service, [&] {
                if (reordered || !service.ready())
                    return;
                reordered = true;
                // The ready wake-up is already sent. Deliver a new job before the wait can
                // look, whatever the bus does with two separate messages.
                QVERIFY(m_stub->announceJob(m_server));
                QTRY_VERIFY(!service.ready() && m_stub->jobHeld());
                // The event loop starts again only when the wait has looked and goes on.
                connect(
                    QAbstractEventDispatcher::instance(), &QAbstractEventDispatcher::aboutToBlock,
                    &service, [&] { QVERIFY(m_stub->releaseJob(m_server)); },
                    Qt::SingleShotConnection);
            });
        });
        QCOMPARE(waitForSnapshot(service), QString());
        QVERIFY(reordered);
        QVERIFY(service.ready());
        QCOMPARE(service.snapshot().jobs.value(jobPath).value("State").toString(), u"running"_s);
    }

    void realCliWaitsForHeldJob() {
        // Listed from the start: a job announced later may come after the CLI has finished.
        m_stub->jobs = {QDBusObjectPath(jobPath)};
        QProcess cli;
        cli.start(QString::fromUtf8(IPUT_WAIT_CLI), {u"status"_s});
        QVERIFY(cli.waitForStarted());
        QTRY_VERIFY(m_stub->jobHeld() || cli.state() == QProcess::NotRunning);
        QVERIFY(m_stub->jobHeld());
        // Release by the observed GetAll event, never by sleeping for a reply.
        QVERIFY(m_stub->releaseJob(m_server));
        QTRY_COMPARE(cli.state(), QProcess::NotRunning);
        const auto error = cli.readAllStandardError();
        QVERIFY2(error.isEmpty(), error.constData());
        QCOMPARE(cli.exitStatus(), QProcess::NormalExit);
        QCOMPARE(cli.exitCode(), 0);
        QCOMPARE(cli.readAllStandardOutput(),
                 QByteArray("iPut: idle\nLibrary: Ordered snapshot\n\n"));
    }

private:
    QDBusConnection m_server{u"disconnected"_s};
    std::unique_ptr<OrderedServer> m_stub;
};

QTEST_GUILESS_MAIN(CliWaitsTest)
#include "cli-waits-test.moc"
