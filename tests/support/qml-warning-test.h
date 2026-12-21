// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "app-font.h"
#include "qml-warnings.h"

#include <QRegularExpression>
#include <QtTest>
#include <optional>

namespace iput::test {

class QmlWarningTest : public QObject {
    Q_OBJECT

protected:
    virtual void setUpTestCase() {}

private slots:
    void initTestCase() {
        // GUI tests measure text in the app font; fail at once when it is missing.
        if (QCoreApplication::instance()->inherits("QGuiApplication")) {
            const auto problem = appFontProblem();
            QVERIFY2(problem.isEmpty(), qPrintable(problem));
        }
        m_warnings.emplace(QmlWarnings::Output::Test);
        init();
        setUpTestCase();
        cleanup();
    }

    void init() {
        static const QRegularExpression warning(QStringLiteral("^") +
                                                QString::fromLatin1(QmlWarnings::prefix));
        QTest::failOnWarning(warning);
    }

    void cleanup() { m_warnings->report(); }

    void cleanupTestCase() {
        init();
        cleanup();
        m_warnings.reset();
    }

private:
    std::optional<QmlWarnings> m_warnings;
};

} // namespace iput::test
