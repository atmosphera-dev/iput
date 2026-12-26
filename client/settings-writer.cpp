// SPDX-License-Identifier: GPL-3.0-or-later
#include "settings-writer.h"
#include "service-connection.h"
#include "iput-dbus-contract.h"

#include <QJsonDocument>
#include <algorithm>
#include <array>

namespace IPut::Client {

QString settingsWriteError(const QString &error, const QString &message) {
    static constexpr std::array allowed{"Busy",
                                        "NotConnected",
                                        "DeviceDatabaseMissing",
                                        "DeviceDatabaseUnreadable",
                                        "DeviceUnsupportedLayout",
                                        "DeviceWriteFailed",
                                        "DeviceMountNotReady",
                                        "DevicePermissionDenied",
                                        "DeviceIdentityUnavailable",
                                        "DeviceUnsafePath",
                                        "DeviceInvalidMedia",
                                        "DeviceInvalidRequest",
                                        "DeviceVerificationFailed",
                                        "DeviceBackupFailed",
                                        "DeviceRestoreFailed",
                                        "DeviceRecordsUnreadable",
                                        "DeviceRecordsWriteFailed",
                                        "DeviceFileUnavailable",
                                        "DeviceBackupMediaMissing",
                                        "DevicePowerOffFailed",
                                        "DeviceEjectFailed"};
    const QLatin1StringView prefix(iput::dbus::ErrorPrefix);
    if (error.startsWith(prefix) && !message.trimmed().isEmpty()) {
        const auto code = QStringView(error).sliced(prefix.size());
        if (std::any_of(allowed.begin(), allowed.end(),
                        [&](const char *key) { return code == QLatin1StringView(key); }))
            return message;
    }
    return QStringLiteral("Could not save that change.");
}

SettingsWriter::SettingsWriter(ServiceConnection &service, const QString &device, QObject *parent)
    : QObject(parent), m_service(service), m_device(device) {
    connect(&m_service, &ServiceConnection::changed, this, &SettingsWriter::onConnectionChanged);
    connect(&m_service, &ServiceConnection::intentFinished, this, &SettingsWriter::onIntent);
    connect(&m_service, &ServiceConnection::settingsSnapshotRefreshed, this,
            &SettingsWriter::onSnapshot);
}

bool SettingsWriter::ready() const {
    return !m_service.owner().isEmpty() &&
           m_service.snapshot().root.value("ApiVersion").toUInt() == 1 &&
           !m_service.settingsRevision(m_device).isEmpty();
}

bool SettingsWriter::pending() const {
    return m_phase != Phase::Idle;
}

void SettingsWriter::enqueue(const QJsonObject &patch) {
    if (!ready())
        return;
    m_queue.enqueue(QString::fromUtf8(QJsonDocument(patch).toJson(QJsonDocument::Compact)));
    if (pending())
        return;
    m_error.clear();
    m_owner = m_service.owner();
    m_revision = m_service.settingsRevision(m_device);
    writeNext();
    emit changed();
}

void SettingsWriter::writeNext() {
    if (m_queue.isEmpty()) {
        readSnapshot(Phase::Drain);
        return;
    }
    const auto patch = m_queue.dequeue();
    m_phase = Phase::Write;
    m_request = m_device.isEmpty() ? m_service.updateSettings(m_revision, patch)
                                   : m_service.updateDeviceSettings(m_device, m_revision, patch);
}

void SettingsWriter::readSnapshot(Phase phase) {
    m_phase = phase;
    m_request = m_service.refreshSettingsSnapshot(m_device);
}

void SettingsWriter::onIntent(quint64 id, const QVariant &value, const QString &error,
                              const QString &message) {
    if (id != m_request || m_owner != m_service.owner())
        return;
    if (m_phase == Phase::RecoverSettings) {
        m_revision = error.isEmpty() ? value.toMap().value("revision").toString() : QString();
        readSnapshot(Phase::RecoverSnapshot);
    } else if (m_phase == Phase::Write) {
        if (error.isEmpty() && !value.toString().isEmpty()) {
            m_revision = value.toString();
            writeNext();
        } else {
            m_error = settingsWriteError(error, message);
            m_phase = Phase::RecoverSettings;
            m_request = m_device.isEmpty() ? m_service.getSettings()
                                           : m_service.getDeviceSettings(m_device);
            emit changed();
        }
    }
}

void SettingsWriter::onSnapshot(quint64 id, bool ok) {
    if (id != m_request || m_owner != m_service.owner() ||
        (m_phase != Phase::Drain && m_phase != Phase::RecoverSnapshot))
        return;
    if (!ok || (m_phase == Phase::RecoverSnapshot && m_revision.isEmpty())) {
        failReload();
    } else if (!m_queue.isEmpty()) {
        writeNext();
    } else {
        settle();
    }
}

void SettingsWriter::onConnectionChanged() {
    if (pending() && (m_owner != m_service.owner() ||
                      (!m_device.isEmpty() && !m_service.snapshot().devices.contains(m_device)))) {
        m_queue.clear();
        m_error = QStringLiteral("Could not confirm all changes.");
        settle();
    } else {
        emit changed();
    }
}

void SettingsWriter::failReload() {
    m_error = m_queue.isEmpty()
                  ? QStringLiteral("Could not reload settings.")
                  : QStringLiteral("Could not reload settings. Remaining changes were not saved.");
    m_queue.clear();
    settle();
}

void SettingsWriter::settle() {
    m_phase = Phase::Idle;
    m_request = 0;
    m_owner.clear();
    m_revision.clear();
    const auto message = m_error;
    emit changed();
    if (!message.isEmpty())
        emit notice(message);
}

} // namespace IPut::Client
