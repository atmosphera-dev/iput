// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QDBusMessage>
#include <QProcessEnvironment>
#include <QVariant>
#include <memory>

class QProcess;

namespace iput::test {

class LaunchedDaemon {
public:
    LaunchedDaemon(LaunchedDaemon &&) noexcept;
    ~LaunchedDaemon();

    const QString &owner() const { return m_owner; }
    QDBusMessage call(const QString &path, const QString &interface, const QString &method,
                      const QVariantList &args = {}) const;
    QVariant property(const QString &path, const QString &interface, const QString &name) const;
    void stop();

private:
    friend LaunchedDaemon launchDaemon(const QStringList &, const QProcessEnvironment &);
    LaunchedDaemon();

    QDBusConnection m_bus;
    std::unique_ptr<QProcess> m_process;
    QString m_owner;
};

// args contains the executable followed by its arguments.
LaunchedDaemon launchDaemon(const QStringList &args, const QProcessEnvironment &env);

// The client connection can be separate from the exporting connection for in-process tests.
QDBusMessage waitForLibrary(const QDBusConnection &client, const QString &owner,
                            const QString &view = QStringLiteral("folders"));
QDBusMessage waitForStaging(const QDBusConnection &client, const QString &owner,
                            const QString &path);

} // namespace iput::test
