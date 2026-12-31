// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "device-handle.h"
#include "choices.h"
#include "notice-center.h"
#include "service-connection.h"

#include <QAbstractListModel>
#include <QElapsedTimer>
#include <functional>
#include <QPointer>
#include <QtQmlIntegration/qqmlintegration.h>

class QQmlEngine;
class QJSEngine;
class ChooserBridge;
class BrowserModel;

class NoticeModel final : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use AppSession.notices")
    Q_PROPERTY(int count READ count NOTIFY changed)
    Q_PROPERTY(QVariantMap current READ current NOTIFY changed)
    Q_PROPERTY(bool expanded READ expanded WRITE setExpanded NOTIFY changed)
    Q_PROPERTY(bool windowActive READ windowActive WRITE setWindowActive NOTIFY changed)
    Q_PROPERTY(bool interacting READ interacting WRITE setInteracting NOTIFY changed)
    Q_PROPERTY(BrowserModel *undoSource READ undoSource WRITE setUndoSource NOTIFY changed)
    Q_MOC_INCLUDE("browser-model.h")
    Q_PROPERTY(QString undoMessage READ undoMessage NOTIFY changed)
    Q_PROPERTY(bool undoEnabled READ undoEnabled NOTIFY changed)
    Q_PROPERTY(QVariantList files READ files NOTIFY filesChanged)
    Q_PROPERTY(bool filesOpen READ filesOpen NOTIFY filesChanged)
public:
    explicit NoticeModel(QObject *parent = nullptr);
    int count() const;
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    void collect(const IPut::Client::OperationOutcome &outcome,
                 const IPut::Client::NoticeSource &source, const QString &owner);
    void collectSettingsProblem(const QString &text);
    void collectDevice(const IPut::Client::OperationOutcome &outcome,
                       IPut::Client::NoticeSource source, const QString &owner, const QString &name,
                       bool visible, bool attached);
    void clearDevice(const QString &path);
    void observeDeviceStates(const QMap<QString, QVariantMap> &devices);
    QVariantMap current() const;
    bool expanded() const { return m_expanded; }
    void setExpanded(bool value);
    bool windowActive() const { return m_windowActive; }
    void setWindowActive(bool value);
    bool interacting() const { return m_interacting; }
    void setInteracting(bool value);
    BrowserModel *undoSource() const;
    void setUndoSource(BrowserModel *source);
    QString undoMessage() const;
    bool undoEnabled() const;
    Q_INVOKABLE void undo();
    Q_INVOKABLE void requestFiles(quint64 id);
    Q_INVOKABLE void requestAction(quint64 id);
    void openFiles(quint64 id, const QVariantList &rows);
    Q_INVOKABLE void filesShown();
    Q_INVOKABLE void closeFiles();
    QVariantList files() const { return m_files; }
    bool filesOpen() const { return m_filesId != 0; }
    Q_INVOKABLE void dismiss(quint64 id);
    const IPut::Client::Notice *notice(quint64 id) const;
    // Runs `done` after `ms`; tests replace it to control time.
    using Schedule = std::function<void(int ms, std::function<void()> done)>;
    void setSchedule(Schedule schedule) { m_schedule = std::move(schedule); }
    using Clock = std::function<qint64()>;
    void setClock(Clock clock) { m_clock = std::move(clock); }
signals:
    void changed();
    void filesChanged();
    void filesRequested(quint64 id);
    void deviceRequested(quint64 id);
    void clockRequested(quint64 id);
    void announced(const QString &text);

private:
    void scheduleDismiss(quint64 id);
    void syncRows();
    void updateTimers();
    QVariantMap describe(const IPut::Client::Notice &notice) const;
    IPut::Client::NoticeCenter m_center;
    QList<quint64> m_rows;
    QHash<quint64, quint64> m_recency;
    quint64 m_sequence = 0;
    struct Countdown {
        qint64 remaining, started = 0;
        bool running = false;
    };
    QHash<quint64, Countdown> m_countdowns;
    QHash<quint64, quint64> m_dismissals;
    QHash<QString, QSet<QString>> m_visibleDeviceJobs;
    quint64 m_nextDismissal = 0;
    Schedule m_schedule;
    QElapsedTimer m_elapsed;
    Clock m_clock;
    bool m_expanded = false, m_windowActive = true, m_interacting = false;
    QVariantMap m_heldCurrent;
    QPointer<BrowserModel> m_undoSource;
    QVariantList m_files;
    quint64 m_filesId = 0;
};

class DeviceListModel final : public QAbstractListModel {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use AppSession.devices")
    Q_PROPERTY(QStringList paths READ paths NOTIFY changed)
    Q_PROPERTY(QVariantList choices READ choices NOTIFY choicesChanged)
public:
    explicit DeviceListModel(AppSession &session);
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    QStringList paths() const;
    QVariantList choices() const;
    Q_INVOKABLE int choiceIndex(const QString &path) const;
    Q_INVOKABLE QString choicePath(int index) const;
    DeviceHandle *deviceAt(const QString &path) const;
    DeviceHandle *selected(const QString &guid) const;
    DeviceHandle *firstProgressDevice() const;
    void update(const IPut::Client::Snapshot &snapshot, bool reset);
signals:
    void changed();
    void choicesChanged();

private:
    AppSession &m_session;
    QList<DeviceHandle *> m_handles;
    QList<IPut::Client::DeviceChoice> m_choices;
    quint64 m_nextIncarnation = 0;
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
    QVariantMap libraryActivity() const;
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
    Q_PROPERTY(ChooserBridge *chooser READ chooser CONSTANT)
    Q_MOC_INCLUDE("chooser-bridge.h")
    Q_PROPERTY(DeviceListModel *devices READ devices CONSTANT)
    Q_PROPERTY(NoticeModel *notices READ notices CONSTANT)
    Q_PROPERTY(StatusModel *status READ status CONSTANT)
    Q_PROPERTY(QString librarySummary READ librarySummary NOTIFY changed)
    Q_PROPERTY(QString appIconStyle READ appIconStyle NOTIFY changed)
    Q_PROPERTY(DeviceHandle *firstImportDevice READ firstImportDevice NOTIFY changed)
    Q_PROPERTY(bool appSettingsReady READ appSettingsReady NOTIFY changed)
    Q_PROPERTY(bool foldersLoaded MEMBER m_foldersLoaded NOTIFY startupInputsChanged)
    Q_PROPERTY(bool selectedPageLoaded MEMBER m_selectedPageLoaded NOTIFY startupInputsChanged)
    Q_PROPERTY(bool nullPageVisible MEMBER m_nullPageVisible NOTIFY startupInputsChanged)
    Q_PROPERTY(bool devicePageVisible MEMBER m_devicePageVisible)
    Q_PROPERTY(bool loaded READ loaded NOTIFY loadedChanged)
public:
    explicit AppSession(IPut::Client::ServiceConnection &service,
                        QDBusConnection portalBus = QDBusConnection::sessionBus());
    ~AppSession() override;
    static AppSession *create(QQmlEngine *, QJSEngine *);
    static AppSession &current();
    IPut::Client::ServiceConnection &connection() const { return m_service; }
    bool ready() const;
    bool available() const;
    bool loaded() const;
    int generation() const { return m_generation; }
    QString error() const;
    QString librarySummary() const;
    QString appIconStyle() const;
    DeviceHandle *firstImportDevice() const;
    bool appSettingsReady() const;
    QVariantMap libraryActivity() const;
    DeviceListModel *devices() { return &m_devices; }
    NoticeModel *notices() { return &m_notices; }
    StatusModel *status() { return &m_status; }
    ChooserBridge *chooser() { return m_chooser.get(); }

    Q_INVOKABLE DeviceHandle *deviceAt(const QString &path) const;
    Q_INVOKABLE DeviceHandle *selectedDevice(const QString &guid) const;
    // Library and iPod Problems rows behind a notice's "show files" action.
    Q_INVOKABLE QVariantList noticeFiles(quint64 noticeId) const;
    Q_INVOKABLE void showNoticeDevice(quint64 noticeId);
    void setNoticeClock(quint64 noticeId);
    Q_INVOKABLE void reconnect();
    Q_INVOKABLE void setAppIconStyle(const QString &style);
    void notify(const QString &label, const QString &message);
    void addFolder(const QString &path, const QString &kind);
    void removeFolder(const QString &path);
    void changeFolderKind(const QString &path, const QString &kind);
    QString listSort(bool library) const;
    void setListSort(bool library, const QString &order);
    // `fix` names the Fix button that asked for it: that button is busy until the intent finishes.
    void watchIntent(quint64 id, const QString &label, const QString &target = {},
                     const QString &fix = {});
    bool fixing(const QString &fix) const;

signals:
    void changed();
    void loadedChanged();
    void startupInputsChanged();
    void generationChanged();
    void listsInvalidated(const QString &device);
    void foldersInvalidated();
    void fixesChanged();

private:
    void update();
    void operationFinished(quint64 id, const IPut::Client::OperationOutcome &outcome,
                           const QString &owner);
    void advanceGeneration();
    void refreshListSort(bool force = false);
    void completeListSort(quint64 id, const QVariant &value, const QString &error);
    struct Intent {
        QString label, target, fix;
    };
    IPut::Client::ServiceConnection &m_service;
    IPut::Client::SettingsWriter m_rootSettings;
    DeviceListModel m_devices;
    NoticeModel m_notices;
    StatusModel m_status;
    std::unique_ptr<ChooserBridge> m_chooser;
    QHash<quint64, Intent> m_intents;
    QString m_owner, m_settingsRevision;
    QString m_sortRevision, m_sortReadRevision;
    QString m_librarySort = QStringLiteral("name"), m_deviceSort = QStringLiteral("name");
    quint64 m_sortRead = 0;
    bool m_sortReadObsolete = false;
    int m_generation = 0;
    bool m_foldersLoaded = false, m_selectedPageLoaded = false, m_nullPageVisible = false;
    bool m_devicePageVisible = false;
    QSet<QString> m_noticeDevices;
};
