// SPDX-License-Identifier: GPL-3.0-or-later
#include "cli-arguments.h"
#include "service-connection.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QProcess>
#include <QTextStream>
#include <QTimer>
#include <cstdio>

namespace {
using namespace IPut::Cli;
using namespace IPut::Client;

void printUsage(FILE *stream) {
    QTextStream(stream)
        << "usage: iput status [--verbose] | devices | log\n"
        << "       iput sync <dev> | eject <dev>\n"
        << "       iput plug-action <dev> nothing|open|sync-eject\n"
        << "       iput library add <folder> [--kind music|music-videos|all]\n"
        << "       iput library remove <folder>\n"
        << "       iput stage <dev> <paths...>\n"
        << "       iput fix-metadata <dev> [--all | --category <cat> | <staging-ids...>]\n"
        << "       iput edit <dev> <staging-id> [--title ...] [--artist ...]\n"
        << "           [--album ...] [--album-artist ...] [--track N] [--disc N]\n"
        << "           [--cover <path>] [--remember-alias]\n"
        << "       iput backup <dev> | backups <dev> | restore <dev> <backup-id>\n"
        << "       iput prepare <dev>\n"
        << "<dev> is a GUID or an exact device name.\n";
}

int failure(const QString &error, const QString &message = {}) {
    QTextStream out(stderr);
    out << "iput: " << error;
    if (!message.isEmpty())
        out << ": " << message;
    out << '\n';
    return 1;
}

int showLog() {
    const auto result =
        QProcess::execute("journalctl", {"--user", "--unit=iputd.service", "--no-pager"});
    if (result == -2)
        return failure("Could not start journalctl");
    if (result < 0)
        return failure("journalctl did not exit normally");
    return result;
}

QString waitForSnapshot(ServiceConnection &service) {
    QEventLoop loop;
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&service, &ServiceConnection::changed, &loop, [&] {
        if (service.ready() || !service.errorName().isEmpty())
            loop.quit();
    });
    service.start();
    if (!service.ready() && service.errorName().isEmpty()) {
        deadline.start(40000);
        loop.exec();
    }
    if (service.ready())
        return {};
    const auto error = service.errorName();
    return error.isEmpty() ? QString("Timed out waiting for the iPut snapshot") : error;
}

struct IntentReply {
    QVariant result;
    QString error, message;
};

IntentReply await(ServiceConnection &service, quint64 id) {
    QEventLoop loop;
    IntentReply reply;
    QObject::connect(&service, &ServiceConnection::intentFinished, &loop,
                     [&](quint64 finished, const QVariant &result, const QString &error,
                         const QString &message) {
                         if (finished == id) {
                             reply = {result, error, message};
                             loop.quit();
                         }
                     });
    loop.exec();
    return reply;
}

int waitForJob(ServiceConnection &service, const QString &owner, const QString &path) {
    QEventLoop loop;
    QTextStream out(stdout);
    QString lastLine;
    int exitCode = 1;
    bool finished = false;
    const auto complete = [&](const JobResult &result) {
        if (finished)
            return;
        finished = true;
        loop.quit();
        exitCode = jobExitCode(result);
        if (exitCode == 0)
            out << jobCompletionLine(path, result) << Qt::endl;
        else
            QTextStream(stderr) << jobErrorLine(path, result) << Qt::endl;
    };
    const auto update = [&] {
        if (finished)
            return;
        const auto result = service.jobResult(path, owner);
        if (!result.state.isEmpty()) {
            complete(result);
            return;
        }
        if (service.owner() != owner || owner.isEmpty()) {
            complete(unknownJobResult());
            return;
        }
        const auto job = service.snapshot().jobs.value(path);
        if (job.isEmpty() || isTerminalJobState(job.value("State").toString()))
            return;
        const auto line = jobProgressLine(path, job);
        if (line != lastLine) {
            lastLine = line;
            out << line << Qt::endl;
        }
    };
    QObject::connect(&service, &ServiceConnection::changed, &loop, update);
    QObject::connect(&service, &ServiceConnection::jobFinished, &loop, [&](const QString &job) {
        if (job == path)
            update();
    });
    QObject::connect(&service, &ServiceConnection::jobReadFailed, &loop,
                     [&](const QString &job, const QString &error, const QString &message) {
                         if (job == path && service.owner() == owner)
                             complete({"failed", error, message});
                     });
    update();
    if (!finished)
        loop.exec();
    return exitCode;
}

void printDevices(QTextStream &out, const Snapshot &snapshot, bool verbose, bool status) {
    const auto &devices = snapshot.devices;
    for (const auto &path : sortedDevicePaths(devices)) {
        const auto row = devices.value(path);
        out << row.value("Guid").toString() << '\t' << row.value("Name").toString() << '\t'
            << row.value("StatusText").toString() << '\n';
        if (const auto warning = row.value("UnplugWarning").toString();
            status && !warning.isEmpty())
            out << "  " << warning << '\n';
        if (!verbose)
            continue;
        out << "  " << row.value("ModelName").toString() << " ("
            << row.value("ModelNumber").toString() << ")\n"
            << "  Free: " << row.value("FreeText").toString() << '/'
            << row.value("CapacityText").toString()
            << "; music: " << row.value("MusicText").toString()
            << "; video: " << row.value("VideoText").toString() << '\n'
            << "  Staging: " << row.value("StagingPath").toString() << '\n'
            << "  Plan: " << row.value("PlanSummary").toString() << '\n'
            << "  Plug action: " << row.value("PlugAction").toString() << '\n'
            << "  Last sync: " << row.value("LastSyncText").toString() << '\n';
        if (const auto battery = decodeDeviceBattery(row); !battery.detail.isEmpty())
            out << "  Battery: " << battery.detail << '\n';
        for (const auto &problem : row.value("Problems").toList()) {
            const auto detail = problem.toMap();
            out << "  Problem: " << detail.value("code").toString() << " ("
                << detail.value("count").toUInt() << ") " << detail.value("detail").toString()
                << '\n';
        }
    }
}

int runCommand(const Arguments &args, ServiceConnection &service) {
    const auto &snapshot = service.snapshot();
    const auto owner = service.owner();
    QString path;
    if (!args.device.isEmpty()) {
        const auto device = resolveDevice(snapshot.devices, args.device);
        if (device.match == DeviceMatch::Ambiguous)
            return failure("Device name is ambiguous; specify a GUID", args.device);
        if (device.match == DeviceMatch::NotFound)
            return failure("Device not found", args.device);
        path = device.path;
    }

    quint64 id = 0;
    bool returnsJob = false;
    switch (args.command) {
    case Command::Status:
    case Command::Devices: {
        QTextStream out(stdout);
        if (args.command == Command::Status)
            out << "iPut: " << snapshot.root.value("State").toString() << '\n'
                << "Library: " << snapshot.root.value("LibrarySummary").toString() << '\n';
        const auto discovery = snapshot.root.value("DiscoveryText").toString();
        if (!discovery.isEmpty())
            out << discovery << '\n';
        printDevices(out, snapshot, args.verbose, args.command == Command::Status);
        if (args.verbose) {
            out << "API version: " << snapshot.root.value("ApiVersion").toUInt() << '\n';
            for (const auto &job : snapshot.root.value("Jobs").toStringList())
                out << jobProgressLine(job, snapshot.jobs.value(job)) << '\n';
        }
        return 0;
    }
    case Command::PlugAction: {
        const auto settings = await(service, service.getDeviceSettings(path));
        if (!settings.error.isEmpty())
            return failure(settings.error, settings.message);
        if (service.owner() != owner)
            return failure("The iPut service owner changed");
        const auto revision = settings.result.toMap().value("revision").toString();
        id = service.updateDeviceSettings(path, revision, plugActionPatch(args.values.first()));
        break;
    }
    case Command::Sync:
        returnsJob = true;
        id = service.sync(path);
        break;
    case Command::Eject:
        returnsJob = true;
        id = service.eject(path);
        break;
    case Command::AddLibrary:
        returnsJob = true;
        id = service.addLibraryFolder(QDir::current().absoluteFilePath(args.values.first()),
                                      args.videoKind);
        break;
    case Command::RemoveLibrary:
        id = service.removeLibraryFolder(QDir::current().absoluteFilePath(args.values.first()));
        break;
    case Command::Stage:
        returnsJob = true;
        id = service.stagePaths(path, absolutePaths(args.values, QDir::current()));
        break;
    case Command::FixMetadata:
        returnsJob = true;
        id = service.cleanUp(path, args.cleanupScope, args.values);
        break;
    case Command::Edit: {
        returnsJob = true;
        auto fields = args.fields;
        if (fields.contains("coverPath"))
            fields["coverPath"] =
                QDir::current().absoluteFilePath(fields.value("coverPath").toString());
        id = service.editItem(path, args.values.first(), fields);
        break;
    }
    case Command::Backup:
        returnsJob = true;
        id = service.backup(path);
        break;
    case Command::Prepare:
        returnsJob = true;
        id = service.prepare(path);
        break;
    case Command::ListBackups: {
        const auto reply = await(service, service.listBackups(path));
        if (!reply.error.isEmpty())
            return failure(reply.error, reply.message);
        QTextStream out(stdout);
        for (const auto &line : backupLines(reply.result.toList()))
            out << line << '\n';
        return 0;
    }
    case Command::Restore:
        returnsJob = true;
        id = service.restore(path, args.values.first());
        break;
    default:
        return 2;
    }
    const auto reply = await(service, id);
    if (!reply.error.isEmpty())
        return failure(reply.error, reply.message);
    if (returnsJob)
        return waitForJob(service, owner, reply.result.toString());
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    const auto args = parseArguments(app.arguments().mid(1));
    if (args.command == Command::Invalid || args.command == Command::Help) {
        printUsage(args.command == Command::Help ? stdout : stderr);
        return args.command == Command::Help ? 0 : 2;
    }
    if (args.command == Command::Log)
        return showLog();

    ServiceConnection service;
    const auto error = waitForSnapshot(service);
    return error.isEmpty() ? runCommand(args, service) : failure(error);
}
