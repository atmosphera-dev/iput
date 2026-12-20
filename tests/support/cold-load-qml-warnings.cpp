// SPDX-License-Identifier: GPL-3.0-or-later
#include "qml-warnings.h"

#include <QCoreApplication>

namespace {
void watchColdLoadWarnings() {
    if (qEnvironmentVariableIntValue("IPUT_TEST_QML_WARNINGS") == 1) {
        static iput::test::QmlWarnings warnings(iput::test::QmlWarnings::Output::Stderr);
    }
}
} // namespace

Q_COREAPP_STARTUP_FUNCTION(watchColdLoadWarnings)
