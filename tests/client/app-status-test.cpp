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
};

QTEST_GUILESS_MAIN(AppStatusTest)
#include "app-status-test.moc"
