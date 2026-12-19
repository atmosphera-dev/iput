// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device-handle.h"
#include "notice-center.h"
#include "service-connection.h"

#include <QAbstractListModel>
#include <QPointer>
#include <QtQmlIntegration/qqmlintegration.h>

class QQmlEngine;
class QJSEngine;

class NoticeModel final : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use AppSession.notices")
    Q_PROPERTY(int count READ count NOTIFY changed)
public:
    explicit NoticeModel(QObject *parent = nullptr);
    int count() const;
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    void collect(const IPut::Client::OperationOutcome &outcome, const QString &label,
                 const QString &owner);
    Q_INVOKABLE void dismiss(quint64 id);
signals:
    void changed();

private:
    IPut::Client::NoticeCenter m_center;
};

class DeviceListModel final : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use AppSession.devices")
    Q_PROPERTY(QStringList paths READ paths NOTIFY changed)
public:
    explicit DeviceListModel(AppSession &session);
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    QStringList paths() const;
    DeviceHandle *deviceAt(const QString &path) const;
    DeviceHandle *selected(const QString &guid) const;
    DeviceHandle *firstProgressDevice() const;
    void update(const IPut::Client::Snapshot &snapshot, bool reset);
signals:
    void changed();

private:
    AppSession &m_session;
    QList<DeviceHandle *> m_handles;
};

class StatusModel final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use AppSession.status")
    Q_PROPERTY(DeviceHandle *pageDevice READ pageDevice WRITE setPageDevice NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(QString text READ text NOTIFY changed)
    Q_PROPERTY(double fraction READ fraction NOTIFY changed)
    Q_PROPERTY(QString unplugWarning READ unplugWarning NOTIFY changed)
    Q_PROPERTY(QString backupHint READ backupHint NOTIFY changed)
public:
    explicit StatusModel(AppSession &session);
    DeviceHandle *pageDevice() const { return m_pageDevice; }
    void setPageDevice(DeviceHandle *value);
    bool running() const;
    QString text() const;
    double fraction() const;
    QString unplugWarning() const;
    QString backupHint() const;
signals:
    void changed();

private:
    DeviceHandle *progressDevice() const;
    QVariantMap libraryScan() const;
    AppSession &m_session;
    QPointer<DeviceHandle> m_pageDevice;
};

class AppSession final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(int generation READ generation NOTIFY generationChanged)
    Q_PROPERTY(DeviceListModel *devices READ devices CONSTANT)
    Q_PROPERTY(NoticeModel *notices READ notices CONSTANT)
    Q_PROPERTY(StatusModel *status READ status CONSTANT)
    Q_PROPERTY(QString librarySummary READ librarySummary NOTIFY changed)
    Q_PROPERTY(QString appIconStyle READ appIconStyle NOTIFY changed)
    Q_PROPERTY(bool appSettingsReady READ appSettingsReady NOTIFY changed)
    Q_PROPERTY(bool foldersLoaded MEMBER m_foldersLoaded NOTIFY startupInputsChanged)
    Q_PROPERTY(bool selectedPageLoaded MEMBER m_selectedPageLoaded NOTIFY startupInputsChanged)
    Q_PROPERTY(bool nullPageVisible MEMBER m_nullPageVisible NOTIFY startupInputsChanged)
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
public:
    explicit AppSession(IPut::Client::ServiceConnection &service);
    ~AppSession() override;
    static AppSession *create(QQmlEngine *, QJSEngine *);
    IPut::Client::ServiceConnection &connection() const { return m_service; }
    bool ready() const;
    bool available() const;
    bool loaded() const;
    int generation() const { return m_generation; }
    QString error() const;
    QString librarySummary() const;
    QString appIconStyle() const;
    bool appSettingsReady() const;
    QVariantMap libraryScan() const;
    DeviceListModel *devices() { return &m_devices; }
    NoticeModel *notices() { return &m_notices; }
    StatusModel *status() { return &m_status; }

    Q_INVOKABLE DeviceHandle *deviceAt(const QString &path) const;
    Q_INVOKABLE DeviceHandle *selectedDevice(const QString &guid) const;
    Q_INVOKABLE void reconnect();
    Q_INVOKABLE void setAppIconStyle(const QString &style);
    Q_INVOKABLE void notify(const QString &label, const QString &message);
    Q_INVOKABLE void addFolder(const QString &path, const QString &kind);
    Q_INVOKABLE void removeFolder(const QString &path);
    Q_INVOKABLE void changeFolderKind(const QString &path, const QString &kind);
    void watchIntent(quint64 id, const QString &label, const QString &target = {});

signals:
    void changed();
    void loadedChanged();
    void startupInputsChanged();
    void generationChanged();
    void listsInvalidated(const QString &device);
    void foldersInvalidated();

private:
    void update();
    void operationFinished(quint64 id, const IPut::Client::OperationOutcome &outcome,
                           const QString &owner);
    void advanceGeneration();
    struct Intent {
        QString label, target;
    };
    IPut::Client::ServiceConnection &m_service;
    IPut::Client::SettingsWriter m_rootSettings;
    DeviceListModel m_devices;
    NoticeModel m_notices;
    StatusModel m_status;
    QHash<quint64, Intent> m_intents;
    QString m_owner, m_settingsRevision;
    int m_generation = 0;
    bool m_foldersLoaded = false, m_selectedPageLoaded = false, m_nullPageVisible = false;
    bool m_reactivate = false;
};
