// SPDX-License-Identifier: GPL-3.0-or-later
#include "device/plug_action.h"

#include <QtTest/QtTest>

using namespace iput::core;

class PlugActionTest : public QObject {
    Q_OBJECT

private slots:
    void doNothingStaysMounted() {
        QCOMPARE(decidePlugBehavior(PlugAction::DoNothing, true, false), PlugBehavior::StayMounted);
    }

    void openRequiresAGraphicalSessionButCanShowProblems() {
        QCOMPARE(decidePlugBehavior(PlugAction{}, true, true), PlugBehavior::OpenIPut);
        QCOMPARE(decidePlugBehavior(PlugAction::OpenIPut, false, false), PlugBehavior::StayMounted);
        QCOMPARE(decidePlugBehavior(PlugAction::OpenIPut, true, false, true),
                 PlugBehavior::OpenIPut);
    }

    void syncAndEjectOnlyForKnownDevicesWithoutProblems() {
        QCOMPARE(decidePlugBehavior(PlugAction::SyncAndEject, false, false),
                 PlugBehavior::SyncThenEject);
        QCOMPARE(decidePlugBehavior(PlugAction::SyncAndEject, true, true),
                 PlugBehavior::StayMounted);
        QCOMPARE(decidePlugBehavior(PlugAction::SyncAndEject, true, false, true),
                 PlugBehavior::StayMounted);
    }
};

QTEST_APPLESS_MAIN(PlugActionTest)

#include "tst_plug_action.moc"
