// SPDX-License-Identifier: GPL-3.0-or-later
#include "service.h"

#include <QCoreApplication>
#include <QDir>
#include <QLockFile>
#include <sys/stat.h>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("iputd"));
    ::umask(0077);
    const auto paths = iput::daemon::Paths::standard();
    if (!QDir().mkpath(paths.config)) {
        qCritical("Cannot create iPut configuration directory");
        return 1;
    }
    QLockFile lock(paths.config + QStringLiteral("/iputd.lock"));
    lock.setStaleLockTime(0);
    if (!lock.tryLock(0)) {
        qCritical("Another iPut daemon owns this settings profile");
        return 1;
    }
    auto bus = QDBusConnection::sessionBus();
    iput::daemon::Service service(paths, bus);
    if (!service.start()) {
        qCritical("Cannot initialize the iPut daemon or take its D-Bus name");
        return 1;
    }
    bus.connect({}, {}, QStringLiteral("org.freedesktop.DBus.Local"),
                QStringLiteral("Disconnected"), &app, SLOT(quit()));
    return app.exec();
}
