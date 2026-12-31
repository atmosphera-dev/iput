// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"
#include "job-tracker.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QHash>
#include <QObject>
#include <QSet>
#include <functional>

namespace IPut::Client {

// All requests and updates run on this object's thread. Only the initial
// connection (or explicit refresh) can activate the daemon; intents cannot.
class ServiceConnection final : public QObject {
    Q_OBJECT

public:
    explicit ServiceConnection(QDBusConnection bus = QDBusConnection::sessionBus(),
                               QObject *parent = nullptr,
                               int retiredJobRetentionMs = 10 * 60 * 1000);

    void start();
    void refresh();
    bool ready() const;
    QString errorName() const;
    QString owner() const { return m_owner; }
    const Snapshot &snapshot() const { return m_snapshot; }
    JobResult jobResult(const QString &path) const;
    JobResult jobResult(const QString &path, const QString &owner) const;

    // Job-returning intents observe their job automatically. This also allows
    // clients that saved a job path in this daemon run to re-read it explicitly.
    void watchJob(const QString &path);

    quint64 getSettings();
    quint64 getMemoryReport();
    quint64 updateSettings(const QString &revision, const QString &mergePatchJson);
    quint64 addLibraryFolder(const QString &path, const QString &videoKind);
    quint64 removeLibraryFolder(const QString &path);
    quint64 listLibrary(const QString &view, const QVariantMap &query = {});
    quint64 browse(const BrowseTarget &target, const QString &view, const BrowseQuery &query = {});
    quint64 rescanLibrary();
    quint64 removeLibraryItems(const QStringList &ids);
    quint64 restoreLibraryItems(const QStringList &paths);
    quint64 trashLibraryItems(const QStringList &ids);
    quint64 trashLibraryItemChecked(const QString &id, const QString &expectedPath);
    quint64 undoLibraryTrash(const QString &token);
    quint64 editLibraryItem(const QString &id, const QVariantMap &fields);
    quint64 fixLibraryMetadata(const QString &scope, const QStringList &ids,
                               const QVariantMap &context = {});
    quint64 getLibraryFixCounts(const QVariantMap &context);

    quint64 listStaging(const QString &device, const QString &view, const QVariantMap &query = {});
    quint64 stage(const QString &device, const QStringList &libraryItemIds);
    quint64 stagePaths(const QString &device, const QStringList &absolutePaths);
    quint64 unstage(const QString &device, const QStringList &stagingIds);
    quint64 undoUnstage(const QString &device, const QString &undoToken);
    quint64 cleanUp(const QString &device, const QString &scope, const QStringList &ids);
    quint64 editItem(const QString &device, const QString &stagingId, const QVariantMap &fields);
    quint64 getPlaylist(const QString &device, const QString &id);
    quint64 savePlaylist(const QString &device, const QString &id, const QString &revision,
                         const QString &name, const QStringList &entries);
    quint64 saveToLibrary(const QString &device, const QStringList &stagingIds,
                          const QString &folder);
    quint64 sync(const QString &device);
    quint64 renameIpod(const QString &device, const QString &name);
    quint64 setClock(const QString &device);
    quint64 syncAndEject(const QString &device);
    quint64 chooseFirstSync(const QString &device, const QString &choice);
    quint64 readFirstSyncChoice(const QString &device);
    quint64 readFirstImportChoice(const QString &device);
    quint64 startFirstImport(const QString &device);
    quint64 setBackupPolicy(const QString &device, const QString &policy);
    quint64 stopSync(const QString &device);
    quint64 eject(const QString &device);
    quint64 backup(const QString &device);
    quint64 prepare(const QString &device);
    quint64 listBackups(const QString &device);
    quint64 restore(const QString &device, const QString &backupId);
    quint64 getDeviceSettings(const QString &device);
    quint64 updateDeviceSettings(const QString &device, const QString &revision,
                                 const QString &mergePatchJson);
    quint64 forget(const QString &device);

    quint64 cancel(const QString &job);

    QString settingsRevision(const QString &device = {}) const;
    quint64 refreshSettingsSnapshot(const QString &device = {});

signals:
    void changed();
    // job -> QString path; settings -> map {json, revision}; lists -> QVariantList
    // of maps; browse -> BrowseResult; strings -> QString; void -> invalid QVariant.
    void intentFinished(quint64 id, const QVariant &result, const QString &errorName,
                        const QString &message);
    // id is 0 for a job not started by this connection. The owner identifies
    // the job namespace, including when reporting loss of that owner.
    void operationFinished(quint64 id, const OperationOutcome &outcome, const QString &owner);
    void settingsSnapshotRefreshed(quint64 id, bool ok);
    void libraryChanged();
    void stagingChanged(const QString &device);
    void jobFinished(const QString &job, const QString &state, const QString &errorCode,
                     const QString &message);
    void jobReadFailed(const QString &job, const QString &errorName, const QString &message);

private slots:
    void ownerChanged(const QString &name, const QString &oldOwner, const QString &newOwner);
    void disconnected();
    void propertiesChanged(const QString &interface, const QVariantMap &changed,
                           const QStringList &invalidated, const QDBusMessage &message);
    void settingsChanged(const QString &revision, const QDBusMessage &message);
    void inventoryChanged(const QDBusObjectPath &path, const QDBusMessage &message);
    void onLibraryChanged(const QDBusMessage &message);
    void onStagingChanged(const QDBusMessage &message);
    void onInterfacesRemoved(const QDBusObjectPath &path, const QStringList &interfaces,
                             const QDBusMessage &message);
    void onJobFinished(const QString &state, const QString &errorCode, const QString &text,
                       const QDBusMessage &message);

private:
    quint64 readDeviceChoice(const QString &path, const QString &property);
    struct Read {
        quint64 serial;
        QVariantMap changed;
        QStringList invalidated;
        bool again = false;
        QList<quint64> settingsRefreshes;
    };
    struct JobContext {
        QString jobKind, devicePath, deviceName, operationKind;
    };

    using Completion = std::function<void(const QDBusMessage &)>;
    void watch(const QDBusPendingCall &call, Completion complete);
    void discover(bool activate);
    void adopt(const QString &owner, const QString &error = {});
    QStringList retireJobNamespace(const QString &owner);
    bool fromOwner(const QDBusMessage &message) const;
    void readProperties(const QString &path);
    void refreshDeviceState();
    void removeJob(const QString &path, const QVariantMap &observed = {});
    void reconcileInventory();
    void observeDeviceJob(const QVariantMap &device);
    void rememberTerminal(const QString &path);
    void scheduleRemovedJobExpiry(const QString &path);
    void reportJobOutcome(const QString &path, const JobResult &result, const QString &owner);
    void rememberJobContext(const QString &path, const QVariantMap &properties);
    void deliverOperationOutcome(quint64 id, OperationOutcome outcome, const QString &owner,
                                 const QString &operationKind = {});
    void abandonSettingsRefreshes(const QString &path);
    void finish(quint64 id, const QVariant &value, const QString &error = {},
                const QString &text = {}, const QString &job = {});
    bool canInvokeJob(const QString &path) const;
    template <typename Proxy, typename Call>
    quint64 invoke(const QString &path, Call call, const QString &kind = {});

    QDBusConnection m_bus;
    const int m_retiredJobRetentionMs;
    QString m_owner, m_connectionError;
    Snapshot m_snapshot;
    QHash<QString, Read> m_reads;
    QMap<QString, QString> m_readErrors;
    // Terminal jobs remain tracked with their snapshots until removal. Removed
    // jobs have no live snapshot, but keep their outcomes until cache expiry.
    QSet<QString> m_followedJobs, m_retainedJobs;
    QSet<QString> m_reportedJobs;
    QHash<QString, QList<quint64>> m_jobIntents, m_settingsRefreshes;
    QHash<QString, JobTracker> m_jobs;
    QHash<QString, JobContext> m_jobContexts;
    QHash<QString, QHash<QString, JobResult>> m_retiredResults;
    QString m_lastOwner;
    QHash<quint64, bool> m_intents;
    QHash<quint64, OperationOutcome> m_intentContexts;
    quint64 m_generation = 0, m_nextIntent = 0, m_nextRead = 0;
    bool m_started = false, m_discovering = false;
};

} // namespace IPut::Client
