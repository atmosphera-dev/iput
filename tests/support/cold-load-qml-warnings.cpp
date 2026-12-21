// SPDX-License-Identifier: GPL-3.0-or-later
#include "app-font.h"
#include "qml-warnings.h"

#include <QCoreApplication>
#include <QTimer>
#include <cstdio>

namespace {
void watchColdLoadWarnings() {
    if (qEnvironmentVariableIntValue("IPUT_TEST_QML_WARNINGS") == 1) {
        static iput::test::QmlWarnings warnings(iput::test::QmlWarnings::Output::Stderr);
        // Fonts are available once the platform is up, so check on the first event loop turn.
        QTimer::singleShot(0, QCoreApplication::instance(), [] {
            const auto problem = iput::test::appFontProblem();
            if (problem.isEmpty())
                return;
            std::fprintf(stderr, "%s\n", qPrintable(problem));
            QCoreApplication::exit(1);
        });
    }
}
} // namespace

Q_COREAPP_STARTUP_FUNCTION(watchColdLoadWarnings)
