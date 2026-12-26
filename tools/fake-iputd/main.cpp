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
        QStringLiteral("idle, syncing, backup, first-sync, disconnected, "
                       "null, wizard, wizard-checking, failed-import, "
                       "first-import, first-import-off, first-import-long, "
                       "first-import-long-off, or "
                       "scanning-library"),
        QStringLiteral("state"), QStringLiteral("idle"));
    parser.addOption(mode);
    const QCommandLineOption audio(QStringLiteral("preview-audio"),
                                   QStringLiteral("Real audio file for the preview fixture"),
                                   QStringLiteral("path"));
    const QCommandLineOption video(QStringLiteral("preview-video"),
                                   QStringLiteral("Real video file for the preview fixture"),
                                   QStringLiteral("path"));
    parser.addOptions({audio, video});
    const QCommandLineOption cliFixture(QStringLiteral("cli-fixture"),
                                        QStringLiteral("Seed the CLI handle test fixture"));
    const QCommandLineOption folderError(QStringLiteral("fail-folder-browse"),
                                         QStringLiteral("Fail the folders browse request"));
    const QCommandLineOption stageTerminal(QStringLiteral("stage-terminal"),
                                           QStringLiteral("Force cancelled or unknown Stage"),
                                           QStringLiteral("outcome"));
    const QCommandLineOption ejectError(QStringLiteral("fail-eject"),
                                        QStringLiteral("Fail the eject operation"));
    const QCommandLineOption removalOrder(QStringLiteral("job-removal-order"),
                                          QStringLiteral("Test Stage/GetAll removal ordering"),
                                          QStringLiteral("before, after, or finished"));
    parser.addOptions({cliFixture, folderError, stageTerminal, ejectError, removalOrder});
    const QCommandLineOption battery(QStringLiteral("battery"),
                                     QStringLiteral("Attached battery: 0-100, charging, or unknown "
                                                    "(default: 82% charging)"),
                                     QStringLiteral("reading"));
    parser.addOption(battery);
    parser.process(app);
    const auto state = parser.value(mode);
    if (state != "idle" && state != "syncing" && state != "backup" && state != "first-sync" &&
        state != "disconnected" && state != "null" && state != "wizard" &&
        state != "failed-import" && state != "scanning-library" && state != "wizard-checking" &&
        state != "first-import" && state != "first-import-off" && state != "first-import-long" &&
        state != "first-import-long-off")
        parser.showHelp(2);

    qDBusRegisterMetaType<Rows>();
    qDBusRegisterMetaType<QList<QDBusObjectPath>>();
    auto bus = QDBusConnection::sessionBus();
    FakeService service(bus);
    const auto terminal = parser.value(stageTerminal);
    if (!terminal.isEmpty() && terminal != "cancelled" && terminal != "unknown")
        parser.showHelp(2);
    const auto removal = parser.value(removalOrder);
    if (parser.isSet(removalOrder) && removal != "before" && removal != "after" &&
        removal != "finished")
        parser.showHelp(2);
    if (parser.isSet(battery)) {
        const auto reading = parseBatteryOption(parser.value(battery));
        if (!reading)
            parser.showHelp(2);
        service.setBattery(*reading);
    }
    service.setCliFixture({parser.isSet(cliFixture), parser.isSet(folderError), terminal,
                           parser.isSet(ejectError), removal});
    if (!service.setPreviewFiles(parser.value(audio), parser.value(video))) {
        qCritical("fake-iputd: preview fixture is not a playable local file of the expected kind");
        return 2;
    }
    if (!bus.isConnected() || !service.start(state) || !bus.registerService(iput::dbus::Service)) {
        qCritical("fake-iputd: could not claim the session service");
        return 1;
    }
    return app.exec();
}
