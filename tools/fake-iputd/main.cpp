// SPDX-License-Identifier: GPL-3.0-or-later
#include "fixture.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDBusMetaType>
#include <QDebug>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption mode(
        QStringLiteral("state"),
        QStringLiteral("idle, syncing, backup, disconnected, null, or wizard"),
        QStringLiteral("state"), QStringLiteral("idle"));
    parser.addOption(mode);
    parser.process(app);
    const auto state = parser.value(mode);
    if (state != "idle" && state != "syncing" && state != "backup" && state != "disconnected" &&
        state != "null" && state != "wizard")
        parser.showHelp(2);

    qDBusRegisterMetaType<Rows>();
    qDBusRegisterMetaType<QList<QDBusObjectPath>>();
    auto bus = QDBusConnection::sessionBus();
    FakeService service(bus);
    if (!bus.isConnected() || !service.start(state) || !bus.registerService(iput::dbus::Service)) {
        qCritical("fake-iputd: could not claim the session service");
        return 1;
    }
    return app.exec();
}
