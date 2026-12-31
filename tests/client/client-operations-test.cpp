// SPDX-License-Identifier: GPL-3.0-or-later
#include "iput-dbus-contract.h"
#include "notice-center.h"
#include "service-connection.h"
#include "settings-writer.h"

#include <QDBusArgument>
#include <QDBusError>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVirtualObject>
#include <QtTest>
#include <utility>

using namespace IPut::Client;
using namespace Qt::StringLiterals;
namespace contract = iput::dbus;

namespace {
const auto root = QString::fromLatin1(contract::Root);
const auto name = QString::fromLatin1(contract::Service);
const auto device = QString::fromLatin1(contract::Devices) + u"000A270001020304"_s;
const auto job = QString::fromLatin1(contract::Jobs) + u"1"_s;
const auto summary = u"  3 items \u00b7 8 min  "_s;

class Stub final : public QDBusVirtualObject {
public:
    QString introspect(const QString &) const override { return {}; }

    bool handleMessage(const QDBusMessage &request, const QDBusConnection &bus) override {
        const auto path = request.path();
        const auto method = request.member();
        if (method == "GetAll") {
            QVariantMap values;
            if (path == root) {
                values = {{"ApiVersion", 1u},
                          {"Devices", QVariant::fromValue(QList{QDBusObjectPath(device)})},
                          {"Jobs", QVariant::fromValue(rootJob ? QList{QDBusObjectPath(job)}
                                                               : QList<QDBusObjectPath>{})}};
            } else if (path == device) {
                if (deferDevice) {
                    pendingDevices.append(request);
                    return true;
                }
                values = {
                    {"Guid", "000A270001020304"},
                    {"Name", "Blue iPod"},
                    {"State", deviceState},
                    {"NeedsSetup", deviceState != u"ready"},
                    {"ActiveJob", QVariant::fromValue(QDBusObjectPath(deviceJob ? job : u"/"_s))}};
            } else if (path == job) {
                if (missingJob)
                    return bus.send(
                        request.createErrorReply(QDBusError::UnknownObject, u"Job was removed"_s));
                if (deferJob) {
                    pendingJob = request;
                    return true;
                }
                values = {{"State", jobRunning ? "running" : "done"},
                          {"Kind", jobKind},
                          {"Device", QVariant::fromValue(QDBusObjectPath(device))},
                          {"ErrorCode", ""},
                          {"Message", "Skipped a file"},
                          {"SkippedCount", 1u}};
            } else {
                return false;
            }
            if (path == root || path == device) {
                values.insert("SettingsRevision", revision);
                snapshotPaths.append(path);
            }
            return bus.send(request.createReply(QVariant::fromValue(values)));
        }
        if (method == "BrowseLibrary" || method == "BrowseStaging") {
            browseEndpoint = path;
            browseView = request.arguments().first().toString();
            browseQuery = qdbus_cast<QVariantMap>(request.arguments().last());
            const QVariantMap song{{"id", "same"},
                                   {"kind", "song"},
                                   {"image", "file:///art.png"},
                                   {"canPreview", true},
                                   {"previewPath", "/track.mp3"},
                                   {"stageIds", QStringList{"copy-a", "copy-b"}},
                                   {"memberIds", QStringList{"one", "one", "two"}},
                                   {"add", true},
                                   {"remove", true},
                                   {"save", true},
                                   {"undoToken", "token"},
                                   {"canUndo", true},
                                   {"canEdit", true},
                                   {"canCleanUp", true},
                                   {"needsInfoLabel", "Missing info"},
                                   {"videoResolution", "1920x1080"},
                                   {"sizeText", "42 MB"},
                                   {"subtitle", "Artist"},
                                   {"editDialogTitle", "Edit song"}};
            const DictionaryList rows{song, {{"id", "between"}, {"kind", "music-video"}}, song};
            return bus.send(request.createReply({QVariant::fromValue(rows), summary}));
        }
        if (method == "Prepare" || method == "Backup")
            return bus.send(request.createReply(QVariant::fromValue(QDBusObjectPath(job))));
        if (method == "Cancel" && path == job) {
            ++cancelCalls;
            return bus.send(request.createReply());
        }
        if (method == "UpdateSettings") {
            requestPaths.append(path);
            expectedRevisions.append(request.arguments().first().toString());
            patches.append(request.arguments().last().toString());
            if (failWrite || expectedRevisions.last() != revision) {
                failWrite = false;
                revision = u"external"_s;
                return bus.send(request.createErrorReply(writeError, writeMessage));
            }
            revision = QString::number(patches.size());
            return bus.send(request.createReply(revision));
        }
        if (method == "GetSettings") {
            recoveryPaths.append(path);
            if (failRecovery)
                return bus.send(request.createErrorReply(QDBusError::Failed, u"Unavailable"_s));
            return bus.send(request.createReply({QStringLiteral("{}"), revision}));
        }
        return false;
    }

    QString revision = u"initial"_s;
    QString deviceState = u"new"_s;
    QString jobKind = u"setup"_s;
    QString writeError = contract::ErrorPrefix + u"Conflict"_s;
    QString writeMessage = u"Stale revision"_s;
    QStringList requestPaths, snapshotPaths, recoveryPaths, expectedRevisions, patches;
    QString browseEndpoint, browseView;
    QVariantMap browseQuery;
    bool rootJob = false, deviceJob = false, failWrite = false, failRecovery = false;
    bool deferJob = false, jobRunning = false, missingJob = false, deferDevice = false;
    int cancelCalls = 0;
    QDBusMessage pendingJob;
    QList<QDBusMessage> pendingDevices;
};
} // namespace

class ClientOperationsTest : public QObject {
    Q_OBJECT
private slots:
    void init() {
        m_server = QDBusConnection::connectToBus(QDBusConnection::SessionBus, u"operations-stub"_s);
        m_stub = std::make_unique<Stub>();
        QVERIFY(m_server.registerVirtualObject(root, m_stub.get(), QDBusConnection::SubPath));
        QVERIFY(m_server.registerService(name));
    }

    void cleanup() {
        m_server.unregisterService(name);
        QDBusConnection::disconnectFromBus(u"operations-stub"_s);
        m_server = QDBusConnection(u"operations-disconnected"_s);
        m_stub.reset();
    }

    void browseDecodesPageInOrder() {
        ServiceConnection service;
        QSignalSpy replies(&service, &ServiceConnection::intentFinished);
        service.start();
        QTRY_VERIFY(service.ready());
        const auto id = service.browse({BrowseTarget::Surface::Library, QDBusObjectPath(device)},
                                       u"members"_s, {u"playlist"_s, 0, 5});
        QTRY_COMPARE(replies.size(), 1);
        const auto reply = replies.takeFirst();
        QCOMPARE(reply[0].toULongLong(), id);
        QVERIFY(reply[2].toString().isEmpty());
        const auto browse = reply[1].value<BrowseResult>();
        QCOMPARE(browse.summary, summary);
        QCOMPARE(m_stub->browseEndpoint, root);
        QCOMPARE(m_stub->browseView, u"members"_s);
        QCOMPARE(m_stub->browseQuery,
                 (QVariantMap{{"device", QVariant::fromValue(QDBusObjectPath(device))},
                              {"parent", "playlist"},
                              {"offset", 0u},
                              {"limit", 5u}}));
        QCOMPARE(browse.rows.size(), 3);
        QCOMPARE(browse.rows[0].id, u"same"_s);
        QCOMPARE(browse.rows[1].id, u"between"_s);
        QCOMPARE(browse.rows[2].id, u"same"_s);
        const auto &row = browse.rows[0];
        QCOMPARE(row.kind, u"song"_s);
        QCOMPARE(row.image, u"file:///art.png"_s);
        QCOMPARE(row.previewPath, u"/track.mp3"_s);
        QCOMPARE(row.stageIds, (QStringList{u"copy-a"_s, u"copy-b"_s}));
        QCOMPARE(row.memberIds, (QStringList{u"one"_s, u"one"_s, u"two"_s}));
        QVERIFY(row.canPreview && row.add && row.remove && row.save && row.canUndo && row.canEdit &&
                row.canCleanUp);
        QCOMPARE(row.undoToken, u"token"_s);
        QCOMPARE(row.needsInfoLabel, u"Missing info"_s);
        QCOMPARE(row.videoResolution, u"1920x1080"_s);
        QCOMPARE(row.sizeText, u"42 MB"_s);
        QCOMPARE(row.subtitle, u"Artist"_s);
        QCOMPARE(row.editDialogTitle, u"Edit song"_s);
        service.browse({BrowseTarget::Surface::Staging, QDBusObjectPath(device)}, u"songs"_s);
        QTRY_COMPARE(replies.size(), 1);
        QVERIFY(replies.first()[2].toString().isEmpty());
        QCOMPARE(replies.first()[1].value<BrowseResult>().summary, summary);
        QCOMPARE(m_stub->browseEndpoint, device);
        QVERIFY(m_stub->browseQuery.isEmpty());
    }

    void cancelBeforeJobProperties_data() {
        QTest::addColumn<bool>("rootReference");
        QTest::newRow("active-device-job") << false;
        QTest::newRow("root-job-list") << true;
    }

    void cancelBeforeJobProperties() {
        QFETCH(bool, rootReference);
        m_stub->deviceState = u"ready"_s;
        m_stub->rootJob = rootReference;
        m_stub->deviceJob = !rootReference;
        m_stub->jobRunning = m_stub->deferJob = true;
        ServiceConnection client;
        QSignalSpy replies(&client, &ServiceConnection::intentFinished);
        client.start();
        QTRY_VERIFY(client.snapshot().devices.contains(device));
        QTRY_VERIFY(m_stub->pendingJob.type() == QDBusMessage::MethodCallMessage);
        QCOMPARE(client.snapshot().root.value("Jobs").toStringList().contains(job), rootReference);
        QCOMPARE(client.ready(), !rootReference); // A root-listed job delays readiness.
        QVERIFY(!client.snapshot().jobs.contains(job));
        const auto id = client.cancel(job);
        QTRY_COMPARE(replies.size(), 1);
        QCOMPARE(replies.first()[0].toULongLong(), id);
        QVERIFY2(replies.first()[2].toString().isEmpty(),
                 qPrintable(replies.first()[2].toString()));
        QCOMPARE(m_stub->cancelCalls, 1);
        QVERIFY(!client.snapshot().jobs.contains(job)); // The delayed GetAll is still held.
        replies.clear();
        client.cancel(QString::fromLatin1(contract::Jobs) + u"unknown"_s);
        QTRY_COMPARE(replies.size(), 1);
        QCOMPARE(replies.first()[2].toString(), QString::fromLatin1(contract::Unavailable));
        QCOMPARE(m_stub->cancelCalls, 1);
    }

    void matchingQtReplySender() {
        auto request = QDBusMessage::createMethodCall(
            m_server.baseService(), device, u"org.freedesktop.DBus.Properties"_s, u"GetAll"_s);
        request.setAutoStartService(false);
        request << QString::fromLatin1(contract::DeviceInterface);
        QDBusPendingCallWatcher pending(QDBusConnection::sessionBus().asyncCall(request));
        QTRY_VERIFY(pending.isFinished());
        const auto message = pending.reply();
        const QDBusPendingReply<QVariantMap> reply(message);
        QVERIFY(!reply.isError());
        QCOMPARE(message.type(), QDBusMessage::ReplyMessage);
        QCOMPARE(reply.value().value("Guid").toString(), u"000A270001020304"_s);
        qInfo().noquote() << QStringLiteral("Matching Qt reply sender='%1', requested owner='%2'")
                                 .arg(message.service(), m_server.baseService());
        QVERIFY(message.service().isEmpty() || message.service() == m_server.baseService());
    }

    void prepareIntentSurvivesWireKind_data() {
        QTest::addColumn<bool>("prepare");
        QTest::newRow("prepare") << true;
        QTest::newRow("backup-is-not-prepare") << false;
    }

    void prepareIntentSurvivesWireKind() {
        QFETCH(bool, prepare);
        m_stub->jobRunning = true;
        m_stub->jobKind = u"backup"_s;
        ServiceConnection client;
        QSignalSpy outcomes(&client, &ServiceConnection::operationFinished);
        client.start();
        QTRY_VERIFY(client.ready());
        const auto id = prepare ? client.prepare(device) : client.backup(device);
        QTRY_VERIFY(client.snapshot().jobs.contains(job));
        QCOMPARE(client.snapshot().jobs.value(job).value("Kind").toString(), u"backup"_s);
        m_stub->deviceState = u"ready"_s;
        auto removed = QDBusMessage::createSignal(root, u"org.freedesktop.DBus.ObjectManager"_s,
                                                  u"InterfacesRemoved"_s);
        removed << QVariant::fromValue(QDBusObjectPath(job))
                << QStringList{QString::fromLatin1(contract::JobInterface)};
        QVERIFY(m_server.send(removed));
        QTRY_COMPARE(outcomes.size(), 1);
        QCOMPARE(outcomes.first()[0].toULongLong(), id);
        const auto outcome = outcomes.first()[1].value<OperationOutcome>();
        QCOMPARE(outcome.jobKind,
                 u"backup"_s); // Wire kind still drives progress/skipped-file policy.
        QCOMPARE(outcome.effectObserved, prepare);
        NoticeCenter notices;
        notices.collect(outcome, {prepare ? u"Prepare iPod"_s : u"Backup"_s, device, u"backup"_s},
                        client.owner());
        QCOMPARE(notices.notices().isEmpty(), prepare);
    }

    void operationOutcomes_data() {
        QTest::addColumn<bool>("fromRoot");
        QTest::addColumn<bool>("fromDevice");
        QTest::newRow("root job") << true << false;
        QTest::newRow("active job") << false << true;
        QTest::newRow("both") << true << true;
        QTest::newRow("client job") << false << false;
    }

    void operationOutcomes() {
        QFETCH(bool, fromRoot);
        QFETCH(bool, fromDevice);
        m_stub->rootJob = fromRoot;
        m_stub->deviceJob = fromDevice;
        ServiceConnection service;
        QSignalSpy outcomes(&service, &ServiceConnection::operationFinished);
        service.start();
        QTRY_VERIFY(service.ready());
        const auto id = fromRoot || fromDevice ? 0 : service.prepare(device);
        QTRY_COMPARE(outcomes.size(), 1);
        const auto result = outcomes.first()[1].value<OperationOutcome>();
        QCOMPARE(outcomes.first()[0].toULongLong(), id);
        QCOMPARE(outcomes.first()[2].toString(), service.owner());
        QCOMPARE(result.jobPath, job);
        QCOMPARE(result.state, u"done"_s);
        QCOMPARE(result.skippedCount, 1u);
        QCOMPARE(result.message, u"Skipped a file"_s);
        service.refresh();
        QTRY_VERIFY(m_stub->snapshotPaths.count(device) > 1);
        QCOMPARE(outcomes.size(), 1);
    }

    void deferredTerminalOutcome_data() {
        QTest::addColumn<QString>("event");
        for (const auto &event :
             {"owner retired", "GetAll error", "GetAll result", "PropertiesChanged"})
            QTest::newRow(event) << QString::fromLatin1(event);
    }

    void deferredTerminalOutcome() {
        QFETCH(QString, event);
        const bool changed = event == u"PropertiesChanged"_s;
        m_stub->rootJob = true;
        m_stub->jobRunning = changed;
        m_stub->deferJob = !changed;
        ServiceConnection client;
        QSignalSpy outcomes(&client, &ServiceConnection::operationFinished);
        QSignalSpy finished(&client, &ServiceConnection::jobFinished);
        client.start();
        QTRY_COMPARE(client.owner(), m_server.baseService());
        const auto owner = client.owner();
        if (changed) {
            QTRY_VERIFY(client.snapshot().jobs.contains(job));
            m_stub->deferJob = true;
        } else
            QTRY_COMPARE(m_stub->pendingJob.type(), QDBusMessage::MethodCallMessage);
        auto signal = QDBusMessage::createSignal(job, iput::dbus::JobInterface, u"Finished"_s);
        signal << u"done"_s << QString{} << u"Completed from Finished"_s;
        QVERIFY(m_server.send(signal));
        QTRY_COMPARE(finished.size(), 1);
        QTRY_COMPARE(m_stub->pendingJob.type(), QDBusMessage::MethodCallMessage);
        QCOMPARE(outcomes.size(), 0);
        const QVariantMap props{{"State", "done"},
                                {"ErrorCode", ""},
                                {"Message", "Completed from Finished"},
                                {"SkippedCount", 5u},
                                {"UndoToken", "kept token"}};
        if (event == u"owner retired"_s) {
            QVERIFY(m_server.unregisterService(name));
            QTRY_VERIFY(client.owner().isEmpty());
        } else if (event == u"GetAll error"_s) {
            QVERIFY(m_server.send(
                m_stub->pendingJob.createErrorReply(QDBusError::AccessDenied, u"Read failed"_s)));
        } else if (changed) {
            auto updates = QDBusMessage::createSignal(job, u"org.freedesktop.DBus.Properties"_s,
                                                      u"PropertiesChanged"_s);
            updates << QString(iput::dbus::JobInterface) << props << QStringList{};
            QVERIFY(m_server.send(updates));
        } else {
            QVERIFY(m_server.send(m_stub->pendingJob.createReply(QVariant::fromValue(props))));
        }
        QTRY_COMPARE_WITH_TIMEOUT(outcomes.size(), 1, 1500);
        const auto result = outcomes.first()[1].value<OperationOutcome>();
        QCOMPARE(outcomes.first()[2].toString(), owner);
        QCOMPARE(result.state, u"done"_s);
        QCOMPARE(result.message, u"Completed from Finished"_s);
        if (changed || event == u"GetAll result"_s) {
            QCOMPARE(result.skippedCount, 5u);
            QCOMPARE(client.jobResult(job, owner).skippedCount, 5u);
            QCOMPARE(client.jobResult(job, owner).undoToken, u"kept token"_s);
            QVERIFY(m_server.unregisterService(name));
            QTRY_VERIFY(client.owner().isEmpty());
            QCOMPARE(client.jobResult(job, owner).undoToken, u"kept token"_s);
            QCOMPARE(outcomes.size(), 1);
        }
    }

    void noticesDeduplicateAndDismissById() {
        const OperationOutcome outcome{u"/jobs/failure"_s, u"failed"_s, u"DeviceWriteFailed"_s,
                                       u"Safe reason"_s};
        const QVariantMap problem{{"job", outcome.jobPath}, {"code", outcome.errorCode}};
        QVERIFY(hasDeviceFailureProblem(outcome, {problem}));
        QVERIFY(!hasDeviceFailureProblem(outcome, {}));
        auto other = problem;
        other["job"] = u"/jobs/earlier"_s;
        QVERIFY(!hasDeviceFailureProblem(outcome, {other}));
        other = problem;
        other["code"] = u"DeviceEjectFailed"_s;
        QVERIFY(!hasDeviceFailureProblem(outcome, {other}));
        NoticeCenter notices;
        notices.collect(jobOutcome(job, {u"done"_s, {}, {}, 0}), {u"Prepare"_s}, u":1.2"_s);
        QVERIFY(notices.notices().isEmpty());
        const auto skipped = jobOutcome(job, {u"done"_s, {}, u"Named track reason"_s, 1});
        notices.collect(skipped, {u"Prepare"_s}, u":1.2"_s);
        notices.collect(skipped, {u"Retry"_s}, u":1.2"_s);
        QCOMPARE(notices.notices().size(), 1);
        QCOMPARE(notices.notices().first().message, u"Named track reason"_s);
        const auto id = notices.notices().first().id;
        const auto unknown = intentOutcome(u"org.freedesktop.DBus.Error.NoReply"_s, {}, true);
        QCOMPARE(unknown.state, unknownJobResult().state);
        notices.collect(unknown, {u"Remove"_s}, u":1.2"_s);
        notices.dismiss(id);
        notices.collect(skipped, {u"Prepare"_s}, u":1.2"_s);
        QCOMPARE(notices.notices().size(), 1);
        QCOMPARE(notices.notices().first().message,
                 u"Couldn't confirm Remove. Check it and try again."_s);
        notices.collect(skipped, {u"Prepare"_s}, u":1.3"_s);
        QCOMPARE(notices.notices().size(), 2);
        const auto failed =
            intentOutcome(iput::dbus::ErrorPrefix + u"Busy"_s, u"A job is busy"_s, true);
        notices.collect(failed, {u"Retry"_s}, u":1.3"_s);
        QCOMPARE(notices.notices().last().message, u"A job is busy"_s);
    }

    void missingJobReconcilesBeforeNotice_data() {
        QTest::addColumn<bool>("effect");
        QTest::addColumn<bool>("ownerLost");
        QTest::newRow("ready-after-setup") << true << false;
        QTest::newRow("still-new") << false << false;
        QTest::newRow("owner-lost-ready") << true << true;
        QTest::newRow("owner-lost-new") << false << true;
    }

    void jobMissingBeforeFirstRead_data() {
        QTest::addColumn<bool>("effect");
        QTest::newRow("prepared") << true;
        QTest::newRow("not-prepared") << false;
    }

    void jobMissingBeforeFirstRead() {
        QFETCH(bool, effect);
        ServiceConnection client;
        QSignalSpy outcomes(&client, &ServiceConnection::operationFinished);
        client.start();
        QTRY_VERIFY(client.ready());
        m_stub->missingJob = true;
        m_stub->deviceState = effect ? u"ready"_s : u"problem"_s;
        const auto id = client.prepare(device);
        QTRY_COMPARE(outcomes.size(), 1);
        QCOMPARE(outcomes.first()[0].toULongLong(), id);
        const auto outcome = outcomes.first()[1].value<OperationOutcome>();
        QCOMPARE(outcome.jobKind, u"prepare"_s);
        QCOMPARE(outcome.devicePath, device);
        QCOMPARE(outcome.deviceName, u"Blue iPod"_s);
        QCOMPARE(outcome.effectObserved, effect);
        NoticeCenter notices;
        notices.collect(outcome, {u"Prepare iPod"_s, device, u"prepare"_s}, client.owner());
        if (effect)
            QVERIFY(notices.notices().isEmpty());
        else
            QCOMPARE(notices.notices().first().message,
                     u"Couldn't confirm that Blue iPod was prepared. Check it and try again."_s);
    }

    void unobservedRemovalDoesNotBecomeAnOperationOnOwnerLoss() {
        ServiceConnection client;
        QSignalSpy outcomes(&client, &ServiceConnection::operationFinished);
        client.start();
        QTRY_VERIFY(client.ready());
        auto removed = QDBusMessage::createSignal(root, u"org.freedesktop.DBus.ObjectManager"_s,
                                                  u"InterfacesRemoved"_s);
        removed << QVariant::fromValue(QDBusObjectPath(job))
                << QStringList{QString::fromLatin1(contract::JobInterface)};
        QVERIFY(m_server.send(removed));
        QSignalSpy changed(&client, &ServiceConnection::changed);
        QVERIFY(changed.wait());
        QCOMPARE(outcomes.size(), 0);
        QVERIFY(m_server.unregisterService(name));
        QTRY_VERIFY(client.owner().isEmpty());
        QCOMPARE(outcomes.size(), 0);
    }

    void missingJobReconcilesBeforeNotice() {
        QFETCH(bool, effect);
        QFETCH(bool, ownerLost);
        m_stub->rootJob = true;
        m_stub->jobRunning = true;
        ServiceConnection client;
        NoticeCenter notices;
        QSignalSpy outcomes(&client, &ServiceConnection::operationFinished);
        connect(&client, &ServiceConnection::operationFinished, &notices,
                [&](quint64, const OperationOutcome &outcome, const QString &owner) {
                    notices.collect(outcome, {u"Set up iPod"_s, device, u"setup"_s}, owner);
                });
        bool uncertaintyAtOwnerLoss = false;
        connect(&client, &ServiceConnection::changed, &client, [&] {
            if (client.owner().isEmpty())
                uncertaintyAtOwnerLoss = outcomes.size() == 1;
        });
        client.start();
        QTRY_VERIFY(client.ready());
        QCOMPARE(client.snapshot().devices.value(device).value("State"), u"new"_s);
        // No state signal: reconciliation must read the device, not trust the snapshot.
        m_stub->deviceState = effect ? u"ready"_s : u"new"_s;
        if (ownerLost) {
            m_stub->rootJob = false;
            QVERIFY(m_server.unregisterService(name));
            QVERIFY(m_server.registerService(name));
        } else {
            auto removed = QDBusMessage::createSignal(root, u"org.freedesktop.DBus.ObjectManager"_s,
                                                      u"InterfacesRemoved"_s);
            removed << QVariant::fromValue(QDBusObjectPath(job))
                    << QStringList{QString::fromLatin1(contract::JobInterface)};
            QVERIFY(m_server.send(removed));
        }
        QTRY_COMPARE(outcomes.size(), 1);
        if (ownerLost)
            QVERIFY(uncertaintyAtOwnerLoss);
        if (effect && !ownerLost) {
            QVERIFY(notices.notices().isEmpty());
        } else {
            QCOMPARE(notices.notices().size(), 1);
            QCOMPARE(notices.notices().first().message,
                     u"Couldn't confirm that Blue iPod was set up. Check it and try again."_s);
            QCOMPARE(notices.notices().first().severity, Notice::Error);
        }
    }

    void recoveryRejectsReplyFromRetiredOwner_data() {
        QTest::addColumn<bool>("reacquire");
        QTest::newRow("owner-lost") << false;
        QTest::newRow("same-unique-owner-new-generation") << true;
    }

    void recoveryRejectsReplyFromRetiredOwner() {
        QFETCH(bool, reacquire);
        m_stub->rootJob = true;
        m_stub->jobRunning = true;
        ServiceConnection client;
        QSignalSpy outcomes(&client, &ServiceConnection::operationFinished);
        client.start();
        QTRY_VERIFY(client.ready());
        const auto owner = client.owner();
        m_stub->deferDevice = true;
        auto removed = QDBusMessage::createSignal(root, u"org.freedesktop.DBus.ObjectManager"_s,
                                                  u"InterfacesRemoved"_s);
        removed << QVariant::fromValue(QDBusObjectPath(job))
                << QStringList{QString::fromLatin1(contract::JobInterface)};
        QVERIFY(m_server.send(removed));
        QTRY_VERIFY(!m_stub->pendingDevices.isEmpty());
        QCOMPARE(outcomes.size(), 0);
        QVERIFY(m_server.unregisterService(name));
        QTRY_VERIFY(client.owner().isEmpty());
        if (reacquire) {
            QVERIFY(m_server.registerService(name));
            QTRY_COMPARE(client.owner(), owner);
        }
        const QVariantMap stale{{"Guid", "000A270001020304"},
                                {"Name", "Stale iPod"},
                                {"State", "ready"},
                                {"NeedsSetup", false}};
        for (const auto &request : std::as_const(m_stub->pendingDevices))
            QVERIFY(m_server.send(request.createReply(QVariant::fromValue(stale))));
        QTRY_COMPARE(outcomes.size(), 1);
        const auto outcome = outcomes.first()[1].value<OperationOutcome>();
        QCOMPARE(outcomes.first()[2].toString(), owner);
        QCOMPARE(outcome.state, unknownJobResult().state);
        QVERIFY(!outcome.effectObserved);
        QCOMPARE(outcome.deviceName, u"Blue iPod"_s);
        QCoreApplication::processEvents();
        QCOMPARE(outcomes.size(), 1);
    }

    void noticePolicy() {
        NoticeCenter notices;
        const NoticeSource kind{u"Change folder kind"_s, u"/music"_s, u"scan"_s};
        const auto busy = intentOutcome(iput::dbus::ErrorPrefix + u"Failed"_s, u"No room"_s, true);
        for (int i = 0; i < 3; ++i)
            notices.collect(busy, kind, u":1.2"_s);
        QCOMPARE(notices.notices().size(), 1);
        QCOMPARE(notices.notices().first().count, 3u);
        QVERIFY(notices.notices().first().persistent);
        // The same operation on another subject is its own entry.
        notices.collect(busy, {kind.label, u"/videos"_s, kind.jobKind}, u":1.2"_s);
        QCOMPARE(notices.notices().size(), 2);
        // A success clears that operation's entry for the subject.
        notices.collect(jobOutcome(job, {u"done"_s, {}, {}, 0}), kind, u":1.2"_s);
        QCOMPARE(notices.notices().size(), 1);
        QCOMPARE(notices.notices().first().subject, u"/videos"_s);
        // An announced success replaces the error for its subject and is not kept.
        const auto announced =
            notices.collect(jobOutcome(u"/announced"_s, {u"done"_s, {}, {}, 0}),
                            {kind.label, u"/videos"_s, kind.jobKind, true}, u":1.2"_s);
        QCOMPARE(notices.notices().size(), 1);
        QCOMPARE(announced, std::optional(notices.notices().first().id));
        QCOMPARE(notices.notices().first().message, kind.label + u" finished."_s);
        QVERIFY(!notices.notices().first().persistent);
        // Only problems are counted: the same success again is still one plain message.
        QCOMPARE(notices.collect(jobOutcome(u"/announced/2"_s, {u"done"_s, {}, {}, 0}),
                                 {kind.label, u"/videos"_s, kind.jobKind, true}, u":1.2"_s),
                 announced);
        QCOMPARE(notices.notices().size(), 1);
        QCOMPARE(notices.notices().first().count, 1u);

        NoticeCenter partial;
        const auto skipped = jobOutcome(job, {u"done"_s, {}, u"7 files skipped"_s, 7});
        partial.collect(skipped, {u"Scan"_s, {}, u"scan"_s}, u":1.2"_s);
        QCOMPARE(partial.notices().size(), 1);
        const auto entry = partial.notices().first();
        QCOMPARE(entry.message, u"7 files skipped"_s);
        QVERIFY(entry.persistent);
        QCOMPARE(entry.action, QString::fromLatin1(showFilesAction));
        QCOMPARE(entry.jobPath, job);
        QCOMPARE(entry.problemCode, u"LibraryScanSkipped"_s);
        QCOMPARE(skippedProblemCode(u"backup"_s), u"ImportSkipped"_s);
        QCOMPARE(skippedProblemCode(u"stage"_s), u"StageSkipped"_s);
        QCOMPARE(skippedProblemCode(u"save-to-library"_s), u"SaveSkipped"_s);
        QCOMPARE(skippedProblemCode(u"sync"_s), u"DeviceAdmissionSkipped"_s);
        QVERIFY(skippedProblemCode(u"edit-library-item"_s).isEmpty());
        // Files skipped by an item job are listed in its message, not in Problems.
        partial.collect(jobOutcome(u"/other"_s, {u"done"_s, {}, u"Skipped 1: x"_s, 1}),
                        {u"Edit"_s, {}, u"edit-library-item"_s}, u":1.2"_s);
        QVERIFY(partial.notices().last().action.isEmpty());
    }

    void newIpodNoticesHaveAttachmentLifetime() {
        NoticeCenter notices;
        QMap<QString, QVariantMap> devices{
            {u"/new-ipod"_s,
             {{u"State"_s, u"new"_s},
              {u"StatusText"_s, u"New iPod: finish setup to prepare it"_s}}}};
        QCOMPARE(notices.observeDeviceStates(devices).size(), 1);
        QCOMPARE(notices.notices().size(), 1);
        QVERIFY(!notices.notices().first().persistent); // Info, never an error notice.
        QCOMPARE(notices.notices().first().severity, Notice::Info);
        QCOMPARE(notices.notices().first().message, u"New iPod: finish setup to prepare it"_s);
        QCOMPARE(deviceLcd(devices.first(), {}).icon, u"sparkles"_s);
        QVERIFY(notices.observeDeviceStates(devices).isEmpty());
        QCOMPARE(notices.notices().first().count, 1u);
        devices.first().insert(u"State"_s, u"ready"_s);
        notices.observeDeviceStates(devices);
        QVERIFY(notices.notices().isEmpty()); // Setup success is silent.
        for (const auto &state : {u"database-missing"_s, u"database-unreadable"_s}) {
            devices.first().insert(u"State"_s, state);
            devices.first().insert(u"StatusText"_s, u"Restore a backup to recover it."_s);
            notices.observeDeviceStates(devices);
            notices.collect({u"/job/prepare"_s, u"failed"_s,
                             state == u"database-missing"_s ? u"DeviceDatabaseMissing"_s
                                                            : u"DeviceDatabaseUnreadable"_s,
                             u"Restore a backup to recover it."_s},
                            {u"Prepare"_s}, {});
            QCOMPARE(notices.notices().size(), 1);
            QVERIFY(notices.notices().first().persistent);
            QCOMPARE(notices.notices().first().action, u"show-device"_s);
            QCOMPARE(notices.notices().first().subject, u"/new-ipod"_s);
            QVERIFY(!notices.notices().first().message.contains(u"Restore a backup"_s));
            devices.first().insert(u"State"_s, u"ejecting"_s);
            notices.observeDeviceStates(devices);
            QVERIFY(notices.notices().isEmpty());
            devices.first().insert(u"State"_s, state);
            notices.observeDeviceStates(devices);
            notices.observeDeviceStates({});
            QVERIFY(notices.notices().isEmpty());
        }
    }

    void clockNoticeIsOncePerConnectionAndKeepsJobNotices() {
        NoticeCenter notices;
        QMap<QString, QVariantMap> devices{
            {u"/ipod"_s, {{"State", "ready"}, {"Name", "Blue iPod"}, {"ClockState", "unknown"}}}};
        QVERIFY(notices.observeDeviceStates(devices).isEmpty());
        devices.first().insert(u"ClockState"_s, u"different"_s);
        QCOMPARE(notices.observeDeviceStates(devices).size(), 1);
        QCOMPARE(notices.notices().first().action, u"set-clock"_s);
        QCOMPARE(notices.notices().first().severity, Notice::Info);
        QCOMPARE(notices.notices().first().message, u"Blue iPod has a different date and time"_s);
        QVERIFY(notices.notices().first().persistent);
        const auto clock = notices.notices().first().id;
        notices.collect({u"/job/clock"_s, u"failed"_s, u"ClockFailed"_s, u"Clock failed"_s},
                        {u"Set iPod clock"_s, u"/ipod"_s, u"set-clock"_s}, u":1.2"_s);
        QCOMPARE(notices.notices().size(), 2);
        notices.dismiss(clock);
        QVERIFY(notices.observeDeviceStates(devices).isEmpty());
        devices.first().insert(u"ClockState"_s, u"matches"_s);
        notices.observeDeviceStates(devices);
        devices.first().insert(u"ClockState"_s, u"different"_s);
        QVERIFY(notices.observeDeviceStates(devices).isEmpty());
        QCOMPARE(notices.notices().size(), 1);
        devices.first().insert(u"State"_s, u"disconnected"_s);
        notices.observeDeviceStates(devices);
        devices.first().insert(u"State"_s, u"ready"_s);
        QCOMPARE(notices.observeDeviceStates(devices).size(), 1);
        devices.first().insert(u"ClockState"_s, u"set"_s);
        notices.observeDeviceStates(devices);
        QCOMPARE(notices.notices().size(), 1); // The job failure is not a clock-state notice.
        devices.first().insert(u"State"_s, u"disconnected"_s);
        notices.observeDeviceStates(devices);
        devices.first().insert(u"State"_s, u"ready"_s);
        devices.first().insert(u"ClockState"_s, u"different"_s);
        notices.observeDeviceStates(devices);
        QCOMPARE(notices.notices().size(), 2);
        notices.observeDeviceStates({});
        QCOMPARE(notices.notices().size(), 1);
    }

    void showFilesListsOnlyThatJobsRows() {
        NoticeCenter notices;
        const auto first = QString::fromLatin1(contract::Jobs) + u"7"_s;
        const auto second = QString::fromLatin1(contract::Jobs) + u"8"_s;
        notices.collect(jobOutcome(first, {u"done"_s, {}, u"2 files skipped"_s, 2}),
                        {u"Scan"_s, u"/a"_s, u"scan"_s}, u":1.2"_s);
        notices.collect(jobOutcome(second, {u"done"_s, {}, u"1 file skipped"_s, 1}),
                        {u"Scan"_s, u"/b"_s, u"scan"_s}, u":1.2"_s);
        QCOMPARE(notices.notices().size(), 2);
        const auto row = [](const QString &path, const QString &job) {
            QVariantMap row{{u"code"_s, u"LibraryScanSkipped"_s}, {u"path"_s, path}};
            if (!job.isEmpty())
                row.insert(u"job"_s, job);
            return QVariant(row);
        };
        const QVariantList problems{row(u"/a/1.mp3"_s, first), row(u"/b/1.mp3"_s, second),
                                    row(u"/a/2.mp3"_s, first), row(u"/c/old.mp3"_s, {})};
        const auto paths = [](const QVariantList &rows) {
            QStringList result;
            for (const auto &entry : rows)
                result.append(entry.toMap().value(u"path"_s).toString());
            return result;
        };
        QCOMPARE(paths(noticeProblemRows(notices.notices().at(0), problems)),
                 (QStringList{u"/a/1.mp3"_s, u"/a/2.mp3"_s}));
        QCOMPARE(paths(noticeProblemRows(notices.notices().at(1), problems)),
                 QStringList{u"/b/1.mp3"_s});
        Notice failure{1, u"Scan"_s, u"Failed"_s};
        failure.jobPath = first;
        QVERIFY(noticeProblemRows(failure, problems).isEmpty());
    }

    void settingsProblemsAppearOncePerDistinctText() {
        NoticeCenter notices;
        notices.collectSettingsProblem({});
        notices.collectSettingsProblem(u"Loaded the last good copy"_s);
        notices.collectSettingsProblem(u"Loaded the last good copy"_s);
        QCOMPARE(notices.notices().size(), 1);
        notices.dismiss(notices.notices().first().id);
        notices.collectSettingsProblem(u"Loaded the last good copy"_s);
        QVERIFY(notices.notices().isEmpty());
        notices.collectSettingsProblem(u"Started with defaults"_s);
        QCOMPARE(notices.notices().size(), 1);
        QCOMPARE(notices.notices().first().message, u"Started with defaults"_s);
    }

    void settingsQueue_data() {
        QTest::addColumn<QString>("target");
        QTest::addColumn<bool>("failedWrite");
        QTest::addColumn<bool>("failedReload");
        for (const auto &target : {QString(), device}) {
            const auto label = target.isEmpty() ? QByteArray("root ") : QByteArray("device ");
            QTest::newRow(label + "success") << target << false << false;
            QTest::newRow(label + "recovery") << target << true << false;
            QTest::newRow(label + "abandon") << target << true << true;
        }
    }

    void settingsErrorMessages() {
        const auto safe = u"iPut is still checking this iPod. This takes a few seconds."_s;
        const auto fallback = u"Could not save that change."_s;
        const QStringList allowed{u"Busy"_s,
                                  u"NotConnected"_s,
                                  u"DeviceDatabaseMissing"_s,
                                  u"DeviceDatabaseUnreadable"_s,
                                  u"DeviceUnsupportedLayout"_s,
                                  u"DeviceWriteFailed"_s,
                                  u"DeviceMountNotReady"_s,
                                  u"DevicePermissionDenied"_s,
                                  u"DeviceIdentityUnavailable"_s,
                                  u"DeviceUnsafePath"_s,
                                  u"DeviceInvalidMedia"_s,
                                  u"DeviceInvalidRequest"_s,
                                  u"DeviceVerificationFailed"_s,
                                  u"DeviceBackupFailed"_s,
                                  u"DeviceRestoreFailed"_s,
                                  u"DeviceRecordsUnreadable"_s,
                                  u"DeviceRecordsWriteFailed"_s,
                                  u"DeviceFileUnavailable"_s,
                                  u"DeviceBackupMediaMissing"_s,
                                  u"DevicePowerOffFailed"_s,
                                  u"DeviceEjectFailed"_s};
        for (const auto &code : allowed) {
            const auto error = contract::ErrorPrefix + code;
            QCOMPARE(settingsWriteError(error, safe), safe);
            QCOMPARE(settingsWriteError(error, {}), fallback);
            QCOMPARE(settingsWriteError(error, u" \t\n "_s), fallback);
            QCOMPARE(settingsWriteError(code, safe), fallback);
            QCOMPARE(settingsWriteError(u"org.example.Error."_s + code, safe), fallback);
        }
        for (const auto &code : {u"Conflict"_s, u"InvalidArgument"_s, u"Failed"_s,
                                 u"DeviceUnrecognized"_s, u"DeviceWriteFailed.extra"_s}) {
            QCOMPARE(settingsWriteError(contract::ErrorPrefix + code,
                                        u"raw diagnostic: sqlite /private/path"_s),
                     fallback);
        }
        QCOMPARE(
            settingsWriteError(u"org.freedesktop.DBus.Error.Disconnected"_s, u"raw socket error"_s),
            fallback);
        QCOMPARE(settingsWriteError({}, safe), fallback);
    }

    void settingsReasonRecovery_data() {
        QTest::addColumn<QString>("target");
        QTest::addColumn<QString>("error");
        QTest::addColumn<bool>("safe");
        for (const auto &target : {QString(), device}) {
            const auto prefix = target.isEmpty() ? QByteArray("root-") : QByteArray("device-");
            for (const auto &code :
                 {u"Busy"_s, u"NotConnected"_s, u"DeviceWriteFailed"_s, u"Conflict"_s}) {
                QTest::newRow(prefix + code.toUtf8())
                    << target << contract::ErrorPrefix + code << (code != u"Conflict");
            }
        }
    }

    void settingsReasonRecovery() {
        QFETCH(QString, target);
        QFETCH(QString, error);
        QFETCH(bool, safe);
        ServiceConnection service;
        SettingsWriter writer(service, target);
        QSignalSpy notices(&writer, &SettingsWriter::notice);
        service.start();
        QTRY_VERIFY(writer.ready());
        m_stub->writeError = error;
        m_stub->writeMessage = u"iPut is still checking this iPod. This takes a few seconds."_s;
        m_stub->failWrite = true;
        writer.enqueue({{"key", "first"}});
        QTRY_VERIFY(!writer.pending());
        const auto expected = safe ? m_stub->writeMessage : u"Could not save that change."_s;
        QCOMPARE(writer.error(), expected);
        QCOMPARE(notices.size(), 1);
        QCOMPARE(notices.first().first().toString(), expected);
        QCOMPARE(m_stub->recoveryPaths, QStringList{target.isEmpty() ? root : target});
        QCOMPARE(service.settingsRevision(target), u"external"_s);
        writer.enqueue({{"key", "retry"}});
        QTRY_VERIFY(!writer.pending());
        QVERIFY(writer.error().isEmpty());
        QCOMPARE(service.settingsRevision(target), u"2"_s);
        QCOMPARE(m_stub->expectedRevisions.last(), u"external"_s);
        QCOMPARE(notices.size(), 1);
    }

    void settingsQueue() {
        QFETCH(QString, target);
        QFETCH(bool, failedWrite);
        QFETCH(bool, failedReload);
        const auto path = target.isEmpty() ? root : target;
        ServiceConnection service;
        SettingsWriter writer(service, target);
        QSignalSpy notices(&writer, &SettingsWriter::notice);
        service.start();
        QTRY_VERIFY(writer.ready());
        m_stub->failWrite = failedWrite;
        m_stub->failRecovery = failedReload;
        const auto snapshots = m_stub->snapshotPaths.count(path);
        writer.enqueue({{"key", "first"}});
        writer.enqueue({{"key", "second"}});
        QVERIFY(writer.pending());
        QTRY_VERIFY(!writer.pending());
        QCOMPARE(m_stub->patches.first(), u"{\"key\":\"first\"}"_s);
        QCOMPARE(m_stub->expectedRevisions.first(), u"initial"_s);
        QCOMPARE(m_stub->recoveryPaths, failedWrite ? QStringList{path} : QStringList{});
        QVERIFY(m_stub->snapshotPaths.count(path) > snapshots);
        QCOMPARE(notices.size(), failedWrite ? 1 : 0);
        if (failedReload) {
            QCOMPARE(m_stub->patches.size(), 1);
            QCOMPARE(m_stub->requestPaths, QStringList{path});
            QCOMPARE(writer.error(),
                     u"Could not reload settings. Remaining changes were not saved."_s);
        } else {
            QCOMPARE(m_stub->patches.size(), 2);
            QCOMPARE(m_stub->requestPaths, (QStringList{path, path}));
            QCOMPARE(m_stub->patches.last(), u"{\"key\":\"second\"}"_s);
            QCOMPARE(m_stub->expectedRevisions.last(), failedWrite ? u"external"_s : u"1"_s);
            QCOMPARE(service.settingsRevision(target), u"2"_s);
        }
    }

private:
    QDBusConnection m_server{u"operations-disconnected"_s};
    std::unique_ptr<Stub> m_stub;
};

QTEST_GUILESS_MAIN(ClientOperationsTest)
#include "client-operations-test.moc"
