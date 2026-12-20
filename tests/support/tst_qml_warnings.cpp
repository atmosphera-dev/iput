// SPDX-License-Identifier: GPL-3.0-or-later
#include "qml-warning-test.h"

#include <QGuiApplication>
#include <QLoggingCategory>
#include <QQmlComponent>
#include <QQmlEngine>
#include <memory>

Q_LOGGING_CATEGORY(qmlProbe, "qt.quick.iput-test")

namespace {
bool loadFixture() {
    QQmlEngine engine;
    QQmlComponent component(&engine, QUrl::fromLocalFile(QStringLiteral(IPUT_DEAD_CONNECTION)));
    const std::unique_ptr<QObject> instance(component.create());
    return bool(instance);
}
} // namespace

class WarningGuardTest : public iput::test::QmlWarningTest {
    Q_OBJECT

private slots:
    void deadConnection() { QVERIFY(loadFixture()); }

    void categoryOnly() { qCWarning(qmlProbe, "category-only probe"); }

    void resourceLocation() { qWarning("qrc:/fixture.qml:3:5: resource-location probe"); }

    void unrelated() {
        qWarning("ordinary warning probe");
        qCInfo(qmlProbe, "informational probe");
    }
};

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    if (app.arguments().value(1) == QStringLiteral("--stderr"))
        return loadFixture() ? 0 : 2;
    WarningGuardTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_qml_warnings.moc"
