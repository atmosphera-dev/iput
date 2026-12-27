// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-session.h"

#include <QtTest>

using namespace IPut::Client;
using namespace Qt::StringLiterals;

class AppStatusTest final : public QObject {
    Q_OBJECT

private slots:
    void existingDeviceEmitsNameAndStatusChanges() {
        ServiceConnection service(QDBusConnection(u"app-status-unit"_s));
        AppSession session(service);
        auto *devices = session.devices();
        Snapshot snapshot;
        const auto path = u"/devices/1"_s;
        snapshot.devices[path] = {{"Guid", "1"}, {"Name", "Old"}};
        devices->update(snapshot, false);
        const auto roles = devices->roleNames();
        const auto name = roles.key("deviceName"), status = roles.key("deviceStatus");
        QSignalSpy changed(devices, &QAbstractItemModel::dataChanged);
        snapshot.devices[path]["Name"] = u"New"_s;
        snapshot.devices[path]["StatusText"] = u"Searching"_s;
        devices->update(snapshot, false);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(changed.first()[0].value<QModelIndex>(), devices->index(0));
        QCOMPARE(changed.first()[1].value<QModelIndex>(), devices->index(0));
        QCOMPARE(changed.first()[2].value<QList<int>>(), (QList<int>{name, status}));
        QCOMPARE(devices->data(devices->index(0), name).toString(), u"New"_s);
    }

    void preservesDeviceOrderAndProgressPriority() {
        ServiceConnection service(QDBusConnection(u"app-status-unit"_s));
        AppSession session(service);
        auto *devices = session.devices();
        auto *status = session.status();
        const auto first = u"/devices/1"_s, second = u"/devices/2"_s;
        const auto one = u"/jobs/1"_s, two = u"/jobs/2"_s;
        Snapshot snapshot;
        snapshot.devices[first] = {{"Guid", "1"},        {"Name", "First"},
                                   {"ActiveJob", one},   {"StatusText", "Backing up iPod..."},
                                   {"NeedsSetup", true}, {"SuggestedName", "My iPod"}};
        snapshot.devices[second] = {{"Guid", "2"},
                                    {"Name", "Second"},
                                    {"ActiveJob", two},
                                    {"StatusText", "Syncing..."},
                                    {"UnplugWarning", "Do not unplug"}};
        snapshot.jobs[one] = {{"Kind", "backup"}, {"State", "running"}, {"Progress", 0.529}};
        snapshot.jobs[two] = {{"Kind", "sync"}, {"State", "running"}, {"Progress", 0.8}};
        devices->update(snapshot, false);
        QCOMPARE(devices->paths(), (QStringList{first, second}));
        auto *firstHandle = devices->selected(u"not found"_s);
        QCOMPARE(firstHandle, devices->deviceAt(first));
        QCOMPARE(firstHandle->sidebarName(), u"My iPod"_s);
        QCOMPARE(firstHandle->sidebarStatus(), u"Backing up (52%)"_s);
        QVERIFY(!firstHandle->showShortStatus());
        QCOMPARE(status->text(), u"First: Backing up iPod..."_s);
        QCOMPARE(status->backupHint(), u"Safe to finish setup while this runs"_s);
        status->setPageDevice(devices->deviceAt(second));
        QCOMPARE(status->text(), u"Syncing..."_s);
        QCOMPARE(status->fraction(), 0.8);
        QCOMPARE(status->unplugWarning(), u"Do not unplug"_s);
        for (const auto &kind : {u"cleanup"_s, u"edit"_s, u"save-to-library"_s}) {
            snapshot.jobs[two]["Kind"] = kind;
            devices->update(snapshot, false);
            QVERIFY(devices->deviceAt(second)->showBackgroundProgress());
            QCOMPARE(status->fraction(), 0.8);
        }
        // A fix on the shown iPod never hides that the other one must stay connected.
        snapshot.jobs[two]["Kind"] = u"cleanup"_s;
        snapshot.devices[second]["UnplugWarning"] = QString();
        devices->update(snapshot, false);
        QVERIFY(status->unplugWarning().isEmpty());
        snapshot.devices[first]["UnplugWarning"] = u"Do not unplug"_s;
        devices->update(snapshot, false);
        QCOMPARE(status->text(), u"Syncing..."_s);
        QCOMPARE(status->unplugWarning(), u"Do not unplug First"_s);
        snapshot.devices[first]["UnplugWarning"] = QString();
        snapshot.jobs[two]["Kind"] = u"eject"_s; // The header shows it.
        devices->update(snapshot, false);
        QVERIFY(!devices->deviceAt(second)->showBackgroundProgress());
        snapshot.jobs[two]["Kind"] = u"sync"_s;
        snapshot.jobs[two]["State"] = u"done"_s;
        devices->update(snapshot, false);
        QCOMPARE(status->text(), u"First: Backing up iPod..."_s);
        QCOMPARE(firstHandle, devices->deviceAt(first));
        snapshot.jobs[one]["State"] = u"done"_s;
        snapshot.devices[first]["RecoveryAction"] = u"retry-prepare"_s;
        devices->update(snapshot, false);
        QVERIFY(firstHandle->canRetry());
        QVERIFY(!status->running()); // Retry is displayed with the problem, not in the strip.
    }

    void noticeDismissUsesStableId() {
        NoticeModel notices;
        notices.collect({{}, u"failed"_s, {}, u"Reason"_s}, {u"Operation"_s}, {});
        QCOMPARE(notices.count(), 1);
        const auto row = notices.index(0);
        const auto roles = notices.roleNames();
        QCOMPARE(notices.data(row, roles.key("message")).toString(), u"Operation: Reason"_s);
        const auto id = notices.data(row, roles.key("noticeId")).toULongLong();
        QVERIFY(id != 0);
        notices.dismiss(id);
        QCOMPARE(notices.count(), 0);
    }

    void unknownOutcomeDoesNotReactivateTheService() {
        ServiceConnection service(QDBusConnection(u"app-status-unit"_s));
        AppSession session(service);
        QSignalSpy generations(&session, &AppSession::generationChanged);
        session.watchIntent(1, u"Set up iPod"_s, u"/devices/blue"_s);
        service.operationFinished(1, jobOutcome(u"/jobs/setup"_s, unknownJobResult()), u":1.2"_s);
        service.changed();
        QCoreApplication::processEvents();
        QCOMPARE(generations.size(), 0); // No outcome-driven reconnect or service activation.
        session.reconnect();             // The explicit user action still initiates a connection.
        QCOMPARE(generations.size(), 1);
    }

    void successNoticeDismissesItself() {
        NoticeModel notices;
        QList<std::pair<int, std::function<void()>>> scheduled;
        notices.setSchedule(
            [&](int ms, std::function<void()> done) { scheduled.append({ms, std::move(done)}); });
        const IPut::Client::NoticeSource kind{u"Change folder kind"_s, u"/music"_s, u"scan"_s,
                                              true};
        notices.collect({u"/job/1"_s, u"failed"_s, {}, u"No room"_s}, kind, {});
        QVERIFY(scheduled.isEmpty()); // Errors stay until dismissed.
        notices.collect({u"/job/2"_s, u"done"_s, {}, {}, 0}, kind, {});
        QCOMPARE(notices.count(), 1);
        const auto row = notices.index(0);
        const auto roles = notices.roleNames();
        QCOMPARE(notices.data(row, roles.key("message")).toString(),
                 u"Change folder kind finished."_s);
        QVERIFY(!notices.data(row, roles.key("persistent")).toBool());
        QCOMPARE(scheduled.size(), 1);
        QCOMPARE(scheduled.first().first, IPut::Client::successNoticeMs);
        QCOMPARE(IPut::Client::successNoticeMs, 5000);
        // A repeat restarts the countdown: the earlier timer no longer dismisses.
        notices.collect({u"/job/3"_s, u"done"_s, {}, {}, 0}, kind, {});
        QCOMPARE(scheduled.size(), 2);
        scheduled.first().second();
        QCOMPARE(notices.count(), 1);
        scheduled.last().second();
        QCOMPARE(notices.count(), 0);

        // Partial results stay: no dismissal is scheduled for them.
        notices.collect({u"/job/4"_s, u"done"_s, {}, u"7 files skipped"_s, 7}, kind, {});
        QCOMPARE(scheduled.size(), 2);
        QCOMPARE(notices.count(), 1);
        // A success that later turns into an error for the subject is not dismissed by its timer.
        const IPut::Client::NoticeSource other{u"Add library folder"_s, u"/b"_s, u"scan"_s, true};
        notices.collect({u"/job/5"_s, u"done"_s, {}, {}, 0}, other, {});
        QCOMPARE(scheduled.size(), 3);
        notices.collect({u"/job/6"_s, u"failed"_s, {}, u"Gone"_s}, other, {});
        scheduled.last().second();
        QCOMPARE(notices.count(), 2);
    }

    void noticeRolesCountRepeats() {
        NoticeModel notices;
        const IPut::Client::NoticeSource source{u"Scan"_s, {}, u"scan"_s};
        for (int i = 0; i < 3; ++i)
            notices.collect({{}, u"failed"_s, {}, u"Reason"_s}, source, {});
        QCOMPARE(notices.count(), 1);
        const auto row = notices.index(0);
        const auto roles = notices.roleNames();
        QCOMPARE(notices.data(row, roles.key("count")).toUInt(), 3u);
        QCOMPARE(notices.data(row, roles.key("text")).toString(), u"Reason"_s);
        QCOMPARE(notices.data(row, roles.key("message")).toString(), u"Scan: Reason (3 times)"_s);
        notices.collect({u"/job/1"_s, u"done"_s, {}, u"7 files skipped"_s, 7}, source, {});
        QCOMPARE(notices.count(), 1);
        QCOMPARE(notices.data(row, roles.key("text")).toString(), u"7 files skipped"_s);
        QVERIFY(notices.data(row, roles.key("persistent")).toBool());
        QCOMPARE(notices.data(row, roles.key("action")).toString(), u"show-files"_s);
        QCOMPARE(notices.data(row, roles.key("jobPath")).toString(), u"/job/1"_s);
        notices.collect({u"/job/2"_s, u"done"_s, {}, {}, 0}, source, {});
        QCOMPARE(notices.count(), 0);
    }

    void deviceNoticeLifetimeIsScoped() {
        NoticeModel notices;
        const auto first = u"/devices/first"_s, second = u"/devices/second"_s;
        const OperationOutcome error{
            {}, u"failed"_s, u"DeviceWriteFailed"_s, u"RAW-LIBRARY-MARKER /private/mount"_s};
        notices.collectDevice(error, {u"Prepare"_s, first, u"prepare"_s, true, true}, {},
                              u"First iPod"_s, true, true);
        notices.collectDevice(error, {u"Prepare"_s, second, u"prepare"_s, true, true}, {},
                              u"Second iPod"_s, false, true);
        QCOMPARE(notices.count(), 2);
        QSignalSpy removals(&notices, &QAbstractItemModel::rowsRemoved);
        notices.clearDevice(u"/devices/unknown"_s);
        QCOMPARE(removals.size(), 0);
        notices.clearDevice(first);
        QCOMPARE(notices.count(), 1);
        QCOMPARE(removals.size(), 1);
        notices.clearDevice(first);
        QCOMPARE(removals.size(), 1);
        notices.collectDevice(error, {u"Prepare"_s, first, u"prepare"_s, true, true}, {},
                              u"First iPod"_s, true, false);
        QCOMPARE(notices.count(), 1); // Late work cannot revive a detached device's error.
        const auto id =
            notices.data(notices.index(0), notices.roleNames().key("noticeId")).toULongLong();
        QCOMPARE(notices.notice(id)->subject, second);
        QVERIFY(!notices.notice(id)->message.contains(u"RAW-LIBRARY-MARKER"));
        notices.collectDevice({{}, u"done"_s, {}, {}},
                              {u"Retry prepare"_s, second, u"prepare"_s, true}, {},
                              u"Second iPod"_s, true, true);
        QCOMPARE(notices.count(), 0); // A successful retry clears the earlier error.
    }

    void offlineStagingOutcomesStillNotify() {
        NoticeModel notices;
        const auto device = u"/devices/offline"_s;
        notices.collectDevice(
            {u"/jobs/offline-stage"_s, u"failed"_s, {}, u"Could not read this file"_s},
            {u"Add to iPod"_s, device, u"stage"_s, true}, {}, u"Blue iPod"_s, true, false);
        QCOMPARE(notices.count(), 1);
        QCOMPARE(notices.data(notices.index(0), notices.roleNames().key("text")).toString(),
                 u"Could not read this file"_s);
        notices.collectDevice({u"/jobs/late-prepare"_s, u"failed"_s, {}, u"Old attachment error"_s},
                              {u"Prepare"_s, device, u"prepare"_s, true, true}, {}, u"Blue iPod"_s,
                              true, false);
        QCOMPARE(notices.count(),
                 1); // Late device work cannot erase a new offline operation's result.
        notices.collectDevice({u"/jobs/late-eject"_s, u"done"_s, {}, {}},
                              {u"Eject"_s, device, u"eject"_s, true}, {}, u"Blue iPod"_s, true,
                              false);
        QCOMPARE(notices.count(), 1); // Departure cleanup belongs to the attachment transition.
    }

    void deviceNoticeOwnership() {
        NoticeModel notices;
        const auto owner = u":1.2"_s;
        const auto device = u"/devices/1"_s;
        for (const auto &kind : {u"eject"_s, u"prepare"_s, u"sync"_s}) {
            notices.collectDevice({u"/jobs/"_s + kind, u"done"_s, {}, {}},
                                  {kind, device, kind, true}, owner, u"Blue iPod"_s, true, true);
            QCOMPARE(notices.count(), 0);
            notices.collectDevice({u"/jobs/"_s + kind, u"done"_s, {}, {}},
                                  {kind, device, kind, true}, owner, u"Blue iPod"_s, false, true);
            QCOMPARE(notices.count(), 0); // Moving away cannot replay a visible outcome.
        }
        const auto reason = u"This iPod's music database wasn't found."_s;
        notices.collectDevice({u"/jobs/error"_s, u"failed"_s, u"DeviceWriteFailed"_s, reason},
                              {u"Prepare"_s, device, u"prepare"_s, true, true}, owner,
                              u"Blue iPod"_s, true, true);
        QCOMPARE(notices.count(), 1);
        const auto *notice = notices.notice(
            notices.data(notices.index(0), notices.roleNames().key("noticeId")).toULongLong());
        QVERIFY(notice);
        QVERIFY(!notice->message.contains(reason));
        QCOMPARE(notice->action, u"show-device"_s);
        QCOMPARE(notice->subject, device);
        notices.clearDevice(device); // The attachment transition precedes its eject result.
        notices.collectDevice({u"/jobs/eject2"_s, u"done"_s, {}, {}},
                              {u"Eject"_s, device, u"eject"_s, true}, owner, u"Blue iPod"_s, true,
                              false);
        QCOMPARE(notices.count(), 0);
        notices.collectDevice({u"/jobs/partial"_s, u"done"_s, {}, u"2 songs skipped"_s, 2},
                              {u"Sync"_s, device, u"sync"_s, true}, owner, u"Blue iPod"_s, true,
                              true);
        QCOMPARE(notices.count(), 1);
        notices.clearDevice(device);
        QCOMPARE(notices.count(), 1); // Partial results survive attachment departure.
        notices.dismiss(notices.current().value("noticeId").toULongLong());
        notices.collectDevice({u"/jobs/elsewhere"_s, u"done"_s, {}, {}},
                              {u"Sync"_s, device, u"sync"_s, true}, owner, u"Blue iPod"_s, false,
                              true);
        QCOMPARE(notices.count(), 1);
        QCOMPARE(notices.data(notices.index(0), notices.roleNames().key("message")).toString(),
                 u"Blue iPod synced."_s);
        notices.clearDevice(device);
        QCOMPARE(notices.count(), 1); // A completion elsewhere keeps its own timer.
    }

    void unknownDeviceOutcomeIsContextualEvenAfterDeparture() {
        NoticeModel notices;
        OperationOutcome unknown = jobOutcome(u"/jobs/setup"_s, unknownJobResult());
        unknown.jobKind = u"setup"_s;
        unknown.deviceName = u"Blue iPod"_s;
        unknown.effectObserved = true;
        const NoticeSource source{u"Set up iPod"_s, u"/devices/blue"_s, u"setup"_s};
        notices.collectDevice(unknown, source, u":1.2"_s, u"Blue iPod"_s, true, true);
        QCOMPARE(notices.count(), 0);
        unknown.effectObserved = false;
        notices.collectDevice(unknown, source, u":1.2"_s, u"Blue iPod"_s, true, false);
        QCOMPARE(notices.count(), 1);
        QCOMPARE(notices.current().value("text").toString(),
                 u"Couldn't confirm that Blue iPod was set up. Check it and try again."_s);
        QCOMPARE(notices.current().value("severity").toInt(), int(Notice::Error));
    }

    void noticeActionsDispatchByKind() {
        NoticeModel notices;
        QSignalSpy devices(&notices, &NoticeModel::deviceRequested);
        QSignalSpy files(&notices, &NoticeModel::filesRequested);
        notices.observeDeviceStates({{u"/devices/1"_s, {{"State", "database-missing"}}}});
        const auto deviceId = notices.current().value("noticeId").toULongLong();
        QCOMPARE(notices.current().value("actionText").toString(), u"Show iPod"_s);
        notices.requestAction(deviceId);
        QCOMPARE(devices.size(), 1);
        QCOMPARE(devices.first().first().toULongLong(), deviceId);
        QCOMPARE(files.size(), 0);
        notices.clearDevice(u"/devices/1"_s);
        notices.requestAction(deviceId);
        QCOMPARE(devices.size(), 1);
        notices.collect({{}, u"done"_s, {}, u"7 files skipped"_s, 7}, {u"Scan"_s, {}, u"scan"_s},
                        {});
        const auto filesId = notices.current().value("noticeId").toULongLong();
        notices.requestAction(filesId);
        QCOMPARE(files.size(), 1);
        QCOMPARE(files.first().first().toULongLong(), filesId);
        QCOMPARE(devices.size(), 1);
        notices.dismiss(filesId);
        notices.collect({{}, u"failed"_s, {}, u"No action"_s}, {u"Edit"_s}, {});
        notices.requestAction(notices.current().value("noticeId").toULongLong());
        QCOMPARE(files.size(), 1);
        QCOMPARE(devices.size(), 1);
    }

    void noticePriorityAndStableControls() {
        NoticeModel notices;
        notices.setSchedule([](int, std::function<void()>) {});
        notices.collect({{}, u"done"_s, {}, u"Added"_s}, {u"Add"_s, {}, {}, true}, {});
        notices.collect({{}, u"done"_s, {}, u"7 files skipped"_s, 7}, {u"Scan"_s, {}, u"scan"_s},
                        {});
        QCOMPARE(notices.current().value("severity").toInt(), int(Notice::Partial));
        QCOMPARE(notices.current().value("actionText").toString(), u"Show 7 skipped files"_s);
        const auto partial = notices.current().value("noticeId").toULongLong();
        notices.setInteracting(true);
        notices.collect({{}, u"failed"_s, {}, u"Failed"_s}, {u"Sync"_s}, {});
        QCOMPARE(notices.count(), 2); // Disclosure and dismissal keep their positions.
        QCOMPARE(notices.current().value("noticeId").toULongLong(), partial);
        notices.setInteracting(false);
        QCOMPARE(notices.count(), 3);
        QCOMPARE(notices.current().value("severity").toInt(), int(Notice::Error));
        QCOMPARE(notices.current().value("text").toString(), u"Failed"_s);
        notices.setExpanded(true);
        notices.collect({{}, u"failed"_s, {}, u"New failure"_s}, {u"Edit"_s}, {});
        QCOMPARE(notices.current().value("text").toString(), u"Failed"_s);
        notices.setExpanded(false);
        QCOMPARE(notices.current().value("text").toString(), u"New failure"_s);
        notices.dismiss(notices.current().value("noticeId").toULongLong());
        QCOMPARE(notices.current().value("text").toString(), u"Failed"_s);
    }

    void successUsesActiveUninterruptedInspectionTime() {
        NoticeModel notices;
        qint64 now = 0;
        notices.setClock([&] { return now; });
        QList<std::pair<int, std::function<void()>>> scheduled;
        notices.setSchedule(
            [&](int ms, std::function<void()> done) { scheduled.append({ms, std::move(done)}); });
        notices.collect({{}, u"done"_s, {}, u"Added"_s}, {u"Add"_s, {}, {}, true}, {});
        QCOMPARE(scheduled.last().first, 5000);
        now = 1200;
        notices.setInteracting(true);
        scheduled.last().second();
        QCOMPARE(notices.count(), 1);
        now = 9000;
        notices.setInteracting(false);
        QCOMPARE(scheduled.last().first, 3800);
        now = 10000;
        notices.setExpanded(true);
        notices.setExpanded(false);
        QCOMPARE(scheduled.last().first, 2800);
        notices.setWindowActive(false);
        scheduled.last().second();
        QCOMPARE(notices.count(), 1);
        notices.setWindowActive(true);
        scheduled.last().second();
        QCOMPARE(notices.count(), 0);
    }

    void showingFilesAcknowledgesOnlyTheOpenedNotice() {
        NoticeModel notices;
        notices.collect({{}, u"done"_s, {}, u"7 files skipped"_s, 7}, {u"Scan"_s, {}, u"scan"_s},
                        {});
        const auto id = notices.current().value("noticeId").toULongLong();
        notices.openFiles(id, {});
        QVERIFY(!notices.filesOpen());
        QCOMPARE(notices.count(), 1);
        notices.openFiles(id, {QVariantMap{{"path", "/song.flac"}, {"reason", "Invalid file"}}});
        QVERIFY(notices.filesOpen());
        QCOMPARE(notices.count(), 1);
        notices.filesShown();
        QCOMPARE(notices.count(), 0);
        QCOMPARE(notices.files().size(), 1);
        notices.closeFiles();
        QVERIFY(!notices.filesOpen());
    }

    void undoRepresentsItsOwnSuccessWithoutAnExtraNotice() {
        NoticeModel notices;
        const IPut::Client::NoticeSource trash{u"Move to Trash"_s, {}, {}, true};
        notices.collect({{}, u"failed"_s, {}, u"Could not delete"_s}, trash, {});
        notices.collect({{}, u"done"_s, {}, u"7 files skipped"_s, 7}, {u"Scan"_s, {}, u"scan"_s},
                        {});
        notices.collect({u"/delete/job"_s, u"done"_s, {}, u"1 file"_s, 0, u"undo-token"_s}, trash,
                        {});
        QCOMPARE(notices.count(), 1);
        QCOMPARE(notices.current().value("text").toString(), u"7 files skipped"_s);
    }

    void anEmptySurfaceHasNoControlsToHold() {
        NoticeModel notices;
        notices.setInteracting(true);
        notices.collect({{}, u"failed"_s, {}, u"Reason"_s}, {u"Sync"_s}, {});
        QCOMPARE(notices.count(), 1);
        QCOMPARE(notices.current().value("text").toString(), u"Reason"_s);
    }
};

QTEST_GUILESS_MAIN(AppStatusTest)
#include "app-status-test.moc"
