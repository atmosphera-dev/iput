// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QJsonObject>
#include <QObject>
#include <QQueue>

namespace IPut::Client {
class ServiceConnection;

QString settingsWriteError(const QString &error, const QString &message);

// One queue for one root or device settings object. Each drain is scoped to
// the owner and device instance on which the first patch was requested.
class SettingsWriter final : public QObject {
    Q_OBJECT
public:
    explicit SettingsWriter(ServiceConnection &service, const QString &device = {},
                            QObject *parent = nullptr);

    bool ready() const;
    bool pending() const;
    QString error() const { return m_error; }
    void enqueue(const QJsonObject &patch);

signals:
    void changed();
    void notice(const QString &message);

private:
    enum class Phase { Idle, Write, Drain, RecoverSettings, RecoverSnapshot };
    void writeNext();
    void readSnapshot(Phase phase);
    void onIntent(quint64 id, const QVariant &value, const QString &error, const QString &message);
    void onSnapshot(quint64 id, bool ok);
    void onConnectionChanged();
    void failReload();
    void settle();

    ServiceConnection &m_service;
    const QString m_device;
    QQueue<QString> m_queue;
    QString m_owner, m_revision, m_error;
    Phase m_phase = Phase::Idle;
    quint64 m_request = 0;
};
} // namespace IPut::Client
