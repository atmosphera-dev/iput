// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"
#include "settings-writer.h"
#include "setup.h"

#include <QVariantMap>
#include <QtQmlIntegration/qqmlintegration.h>

class AppSession;

class DeviceHandle final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Device handles are provided by AppSession")

#define IPUT_DEVICE_ROLE(Type, name) Q_PROPERTY(Type name READ name NOTIFY changed)
    Q_PROPERTY(QString objectPath READ objectPath CONSTANT)
    IPUT_DEVICE_ROLE(bool, ready)
    IPUT_DEVICE_ROLE(QString, guid)
    IPUT_DEVICE_ROLE(QString, name)
    IPUT_DEVICE_ROLE(QString, ipodName)
    IPUT_DEVICE_ROLE(bool, canRenameIpod)
    IPUT_DEVICE_ROLE(bool, renamingIpod)
    IPUT_DEVICE_ROLE(bool, hasClock)
    IPUT_DEVICE_ROLE(QString, clockState)
    IPUT_DEVICE_ROLE(QString, clockText)
    IPUT_DEVICE_ROLE(QString, clockSeenText)
    IPUT_DEVICE_ROLE(bool, canSetClock)
    IPUT_DEVICE_ROLE(bool, settingClock)
    IPUT_DEVICE_ROLE(QString, suggestedName)
    IPUT_DEVICE_ROLE(QString, modelName)
    IPUT_DEVICE_ROLE(QString, connectionState)
    IPUT_DEVICE_ROLE(QString, statusText)
    IPUT_DEVICE_ROLE(QString, shortStatus)
    IPUT_DEVICE_ROLE(QString, sidebarName)
    IPUT_DEVICE_ROLE(QString, sidebarStatus)
    IPUT_DEVICE_ROLE(QString, addingToLabel)
    IPUT_DEVICE_ROLE(bool, connected)
    IPUT_DEVICE_ROLE(QString, railConnectionLabel)
    IPUT_DEVICE_ROLE(QString, batteryDetail)
    IPUT_DEVICE_ROLE(QString, lcdArtwork)
    IPUT_DEVICE_ROLE(QString, lcdIcon)
    IPUT_DEVICE_ROLE(QString, lcdText)
    IPUT_DEVICE_ROLE(int, lcdCharge)
    IPUT_DEVICE_ROLE(QString, capacityText)
    IPUT_DEVICE_ROLE(QString, storageHeadline)
    IPUT_DEVICE_ROLE(QString, musicText)
    IPUT_DEVICE_ROLE(QString, videoText)
    IPUT_DEVICE_ROLE(double, capacityBytes)
    IPUT_DEVICE_ROLE(double, musicBytes)
    IPUT_DEVICE_ROLE(double, videoBytes)
    IPUT_DEVICE_ROLE(QString, planSummary)
    IPUT_DEVICE_ROLE(QString, undoText)
    IPUT_DEVICE_ROLE(QString, undoToken)
    IPUT_DEVICE_ROLE(QString, unplugWarning)
    IPUT_DEVICE_ROLE(double, conversionProgress)
    IPUT_DEVICE_ROLE(double, syncProgress)
    IPUT_DEVICE_ROLE(bool, showBackgroundProgress)
    IPUT_DEVICE_ROLE(bool, showShortStatus)
    IPUT_DEVICE_ROLE(bool, canCleanUp)
    IPUT_DEVICE_ROLE(bool, canEject)
    IPUT_DEVICE_ROLE(bool, canSync)
    IPUT_DEVICE_ROLE(bool, canSyncAndEject)
    IPUT_DEVICE_ROLE(bool, syncing)
    IPUT_DEVICE_ROLE(bool, canStopSync)
    IPUT_DEVICE_ROLE(bool, canBackup)
    IPUT_DEVICE_ROLE(bool, backingUp)
    IPUT_DEVICE_ROLE(bool, canStopBackup)
    IPUT_DEVICE_ROLE(QString, backupPolicy)
    IPUT_DEVICE_ROLE(QVariantMap, firstSyncDialog)
    IPUT_DEVICE_ROLE(bool, firstSyncOpen)
    IPUT_DEVICE_ROLE(QVariantMap, firstImportDialog)
    IPUT_DEVICE_ROLE(bool, firstImportOpen)
    IPUT_DEVICE_ROLE(bool, syncEjectLinked)
    IPUT_DEVICE_ROLE(QString, fixAllLabel)
    IPUT_DEVICE_ROLE(int, needsInfoCount)
    IPUT_DEVICE_ROLE(bool, needsSetup)
    IPUT_DEVICE_ROLE(QString, setupBlockedReason)
    IPUT_DEVICE_ROLE(QString, bodyColor)
    IPUT_DEVICE_ROLE(QString, wheelColor)
    IPUT_DEVICE_ROLE(QString, accentColor)
    IPUT_DEVICE_ROLE(QString, secondaryAccentColor)
    IPUT_DEVICE_ROLE(bool, lightAccentText)
    IPUT_DEVICE_ROLE(QString, addText)
    IPUT_DEVICE_ROLE(QString, accent)
    IPUT_DEVICE_ROLE(QVariantMap, appearanceLabels)
    IPUT_DEVICE_ROLE(QString, plugAction)
    IPUT_DEVICE_ROLE(QString, videoFraming)
    IPUT_DEVICE_ROLE(QString, audioFormat)
    IPUT_DEVICE_ROLE(QString, recoveryAction)
    IPUT_DEVICE_ROLE(QVariantList, problems)
    IPUT_DEVICE_ROLE(QString, restoreHint)
    IPUT_DEVICE_ROLE(bool, canRetry)
    IPUT_DEVICE_ROLE(bool, settingsReady)
    IPUT_DEVICE_ROLE(QString, settingsError)
    IPUT_DEVICE_ROLE(QString, stagingPath)
    IPUT_DEVICE_ROLE(bool, stagingBusy)
#undef IPUT_DEVICE_ROLE

public:
    DeviceHandle(AppSession &session, const QString &path, quint64 incarnation);

    QString objectPath() const { return m_path; }
    quint64 incarnation() const { return m_incarnation; }
    void update(const QVariantMap &device, const QVariantMap &job);
    void retire();
    AppSession &session() const { return m_session; }
    bool ready() const;
    QString sidebarName() const;
    QString sidebarStatus() const;
    QString addingToLabel() const;
    bool connected() const;
    QString railConnectionLabel() const;
    double syncProgress() const;
    bool showBackgroundProgress() const;
    bool showShortStatus() const;
    double backgroundProgress() const;
    QString backgroundText() const;
    bool showBackupHint() const;
    QVariantList problems() const;
    QString restoreHint() const;
    bool canRetry() const;
    bool settingsReady() const { return ready() && m_settings.ready(); }
    bool hasPendingSettings() const { return m_settings.pending(); }
    QString settingsError() const { return m_settings.error(); }
    QString stagingPath() const { return string("StagingPath"); }
    bool stagingBusy() const {
        return m_job.value("State") == QStringLiteral("running") ||
               m_job.value("State") == QStringLiteral("queued");
    }
    const IPut::Client::SetupProgress &setupProgress() const { return m_setupProgress; }
    IPut::Client::SettingsContext settingsContext() const;
    QVariantMap appearanceLabels() const { return m_device.value("AppearanceLabels").toMap(); }
    QString suggestedName() const { return string("SuggestedName", name()); }
    QString connectionState() const { return string("State", QStringLiteral("disconnected")); }

#define IPUT_DEVICE_STRING(name, key)                                                              \
    QString name() const {                                                                         \
        return string(key);                                                                        \
    }
    IPUT_DEVICE_STRING(guid, "Guid")
    IPUT_DEVICE_STRING(name, "Name")
    IPUT_DEVICE_STRING(ipodName, "IpodName")
    IPUT_DEVICE_STRING(clockState, "ClockState")
    IPUT_DEVICE_STRING(clockText, "ClockText")
    IPUT_DEVICE_STRING(clockSeenText, "ClockSeenText")
    IPUT_DEVICE_STRING(modelName, "ModelName")
    IPUT_DEVICE_STRING(statusText, "StatusText")
    IPUT_DEVICE_STRING(shortStatus, "ShortStatusText")
    IPUT_DEVICE_STRING(capacityText, "CapacityText")
    IPUT_DEVICE_STRING(storageHeadline, "StorageHeadline")
    IPUT_DEVICE_STRING(musicText, "MusicText")
    IPUT_DEVICE_STRING(videoText, "VideoText")
    IPUT_DEVICE_STRING(planSummary, "PlanSummary")
    IPUT_DEVICE_STRING(undoText, "UndoText")
    IPUT_DEVICE_STRING(undoToken, "UndoToken")
    IPUT_DEVICE_STRING(unplugWarning, "UnplugWarning")
    IPUT_DEVICE_STRING(fixAllLabel, "FixAllLabel")
    IPUT_DEVICE_STRING(bodyColor, "BodyColor")
    IPUT_DEVICE_STRING(wheelColor, "WheelColor")
    IPUT_DEVICE_STRING(accentColor, "AccentColor")
    IPUT_DEVICE_STRING(secondaryAccentColor, "SecondaryAccentColor")
    IPUT_DEVICE_STRING(addText, "AddText")
    IPUT_DEVICE_STRING(accent, "Accent")
    IPUT_DEVICE_STRING(plugAction, "PlugAction")
    IPUT_DEVICE_STRING(videoFraming, "VideoFraming")
    IPUT_DEVICE_STRING(audioFormat, "AudioFormat")
    IPUT_DEVICE_STRING(recoveryAction, "RecoveryAction")
    IPUT_DEVICE_STRING(setupBlockedReason, "SetupBlockedReason")
    IPUT_DEVICE_STRING(backupPolicy, "BackupPolicy")
#undef IPUT_DEVICE_STRING
    QString batteryDetail() const { return m_lcd.detail; }
    QString lcdArtwork() const { return m_lcd.artwork; }
    QString lcdIcon() const { return m_lcd.icon; }
    QString lcdText() const { return m_lcd.text; }
    int lcdCharge() const { return m_lcd.battery.percent; }
    double capacityBytes() const { return m_device.value("CapacityBytes").toDouble(); }
    double musicBytes() const { return m_device.value("MusicBytes").toDouble(); }
    double videoBytes() const { return m_device.value("VideoBytes").toDouble(); }
    double conversionProgress() const {
        return m_device.value("ConversionProgress", -1.0).toDouble();
    }
    int needsInfoCount() const { return m_device.value("NeedsInfoCount").toInt(); }
    bool needsSetup() const { return m_device.value("NeedsSetup").toBool(); }
    bool canSync() const { return m_device.value("CanSync").toBool(); }
    bool canRenameIpod() const { return ready() && m_device.value("CanRenameIpod").toBool(); }
    bool renamingIpod() const;
    bool hasClock() const { return ready() && !clockState().isEmpty(); }
    bool canSetClock() const { return ready() && m_device.value("CanSetClock").toBool(); }
    bool settingClock() const;
    bool canSyncAndEject() const { return IPut::Client::canSyncAndEject(m_device); }
    bool syncing() const { return IPut::Client::deviceSyncing(m_device, m_job); }
    bool canStopSync() const { return m_device.value("CanStopSync").toBool(); }
    bool syncEjectLinked() const { return IPut::Client::syncEjectLinked(m_device); }
    bool canEject() const { return m_device.value("CanEject").toBool(); }
    bool canBackup() const { return m_device.value("CanBackup").toBool(); }
    bool backingUp() const { return IPut::Client::deviceBackingUp(m_device, m_job); }
    bool canStopBackup() const;
    QVariantMap firstSyncDialog() const { return IPut::Client::firstSyncDialog(m_device); }
    bool firstSyncOpen() const { return m_firstSyncRequested && !firstSyncDialog().isEmpty(); }
    // Sync was answered with the first-sync choice: show it until it is chosen or dismissed.
    void offerFirstSync();
    QVariantMap firstImportDialog() const { return m_device.value("FirstImportChoice").toMap(); }
    bool firstImportOpen() const { return ready() && m_firstImportPrompt.open(); }
    void offerFirstImport();
    bool canCleanUp() const { return m_device.value("CanCleanUp").toBool(); }
    bool lightAccentText() const { return m_device.value("LightAccentText").toBool(); }

    Q_INVOKABLE void sync();
    void renameIpod(const QString &name);
    Q_INVOKABLE void setClock();
    Q_INVOKABLE void syncAndEject();
    Q_INVOKABLE void stopSync();
    Q_INVOKABLE void eject();
    Q_INVOKABLE void backup();
    Q_INVOKABLE void stopBackup();
    Q_INVOKABLE void chooseFirstSync(const QString &choice);
    Q_INVOKABLE void dismissFirstSync();
    Q_INVOKABLE void chooseFirstImport(const QString &choice);
    Q_INVOKABLE void dismissFirstImport();
    Q_INVOKABLE void setBackupPolicy(const QString &value);
    Q_INVOKABLE void prepare();
    Q_INVOKABLE void restore(const QString &backupId);
    Q_INVOKABLE void retry();
    void stage(const QStringList &ids);
    void unstage(const QStringList &ids);
    void undo(const QString &token, const QString &label);
    void cleanUp(const QString &scope, const QStringList &ids, const QString &label,
                 const QString &fix);
    void editItem(const QString &id, const QVariantMap &changes, const QString &label);
    void saveToLibrary(const QString &id, const QString &folder);

    void writeSettings(const QJsonObject &patch);
    Q_INVOKABLE void setAccent(const QString &value);
    Q_INVOKABLE void setPlugAction(const QString &value);
    Q_INVOKABLE void setVideoFraming(const QString &value);
    Q_INVOKABLE void setAudioFormat(const QString &value);
    Q_INVOKABLE void setSyncEjectLinked(bool linked);

signals:
    void changed();

private:
    void submitRenameIpod();
    QString string(const QString &key, const QString &fallback = {}) const;
    AppSession &m_session;
    const QString m_path;
    const quint64 m_incarnation;
    IPut::Client::SettingsWriter m_settings;
    QVariantMap m_device, m_job;
    IPut::Client::DeviceLcd m_lcd;
    IPut::Client::SetupProgress m_setupProgress;
    bool m_current = true;
    bool m_firstSyncRequested = false;
    IPut::Client::FirstImportPrompt m_firstImportPrompt;
    struct PendingRename {
        QString name;
        bool waitsForSettings;
    };
    std::optional<PendingRename> m_pendingRename;
    quint64 m_renameIntent = 0;
    quint64 m_clockIntent = 0;
};
