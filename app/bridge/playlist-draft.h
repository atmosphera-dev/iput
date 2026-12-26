// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"

#include <QObject>
#include <QSet>
#include <QtQmlIntegration/qqmlintegration.h>
#include <functional>

// App-private policy owner. The transport is injected; neither QML nor the draft reads files.
class PlaylistDraft final : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Use BrowserModel.playlistDraft")
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY changed)
    Q_PROPERTY(bool saving READ saving NOTIFY changed)
    Q_PROPERTY(bool editable READ editable NOTIFY changed)
    Q_PROPERTY(bool dirty READ dirty NOTIFY changed)
    Q_PROPERTY(bool canSave READ canSave NOTIFY changed)
    Q_PROPERTY(bool canRetry READ canRetry NOTIFY changed)
    Q_PROPERTY(bool picking READ picking NOTIFY changed)
    Q_PROPERTY(bool confirmDiscard READ confirmDiscard NOTIFY changed)
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(QString search READ search NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString destination READ destination NOTIFY changed)
    Q_PROPERTY(QString orderTitle READ orderTitle NOTIFY changed)
    Q_PROPERTY(QString emptyOrderText READ emptyOrderText NOTIFY changed)
    Q_PROPERTY(QString emptyCandidateText READ emptyCandidateText NOTIFY changed)
    Q_PROPERTY(QVariantList entries READ entries NOTIFY entriesChanged)
    Q_PROPERTY(QVariantList candidates READ candidates NOTIFY candidatesChanged)
    Q_PROPERTY(QVariantList playlists READ playlists NOTIFY changed)
    Q_PROPERTY(int selectedCount READ selectedCount NOTIFY changed)
public:
    struct Transport {
        std::function<quint64(const QString &, const QString &)> list;
        std::function<quint64(const QString &, const QString &)> read;
        std::function<quint64(const QString &, const QString &, const QString &, const QString &,
                              const QStringList &)>
            save;
    };
    explicit PlaylistDraft(Transport transport, QObject *parent = nullptr);
    void begin(const QString &device, int generation, const QString &deviceName,
               const QString &stagingPath, const QString &id = {}, const QString &add = {});
    void revalidate(const QString &device, int generation, bool ready, bool busy);
    void refreshStaging(const QString &device);
    void completeRead(quint64 request, const QVariant &reply, const QString &error,
                      const QString &message);
    void completeSave(quint64 request, const IPut::Client::OperationOutcome &outcome);
    bool active() const { return m_active; }
    bool loading() const { return !m_reads.isEmpty(); }
    bool saving() const { return m_saveRequest != 0; }
    bool editable() const {
        return m_active && m_valid && (m_loaded || m_picking) && !loading() &&
               !m_waitingForStaging && !saving() && !m_busy;
    }
    bool dirty() const;
    bool canSave() const;
    bool canRetry() const;
    bool picking() const { return m_picking; }
    bool confirmDiscard() const { return m_confirmDiscard; }
    QString name() const { return m_name; }
    QString search() const { return m_search; }
    QString error() const { return m_error.isEmpty() ? m_inventoryError : m_error; }
    QString destination() const;
    QString orderTitle() const;
    QString emptyOrderText() const;
    QString emptyCandidateText() const;
    QVariantList entries() const;
    QVariantList candidates() const;
    QVariantList playlists() const { return m_playlists; }
    int selectedCount() const { return int(m_selected.size()); }
    QStringList entryIds() const { return m_entries; }
    Q_INVOKABLE void setName(const QString &name);
    Q_INVOKABLE void setSearch(const QString &search);
    Q_INVOKABLE void toggleCandidate(const QString &id);
    Q_INVOKABLE void addSelected();
    Q_INVOKABLE void removeEntry(int index);
    Q_INVOKABLE void moveEntry(int from, int to);
    Q_INVOKABLE void choosePlaylist(const QString &id);
    Q_INVOKABLE void retry();
    Q_INVOKABLE void save();
    Q_INVOKABLE void requestDismiss();
    Q_INVOKABLE void keepEditing();
    Q_INVOKABLE void discard();
    Q_INVOKABLE bool requestClose();
signals:
    void changed();
    void entriesChanged();
    void candidatesChanged();
    void closeApproved();
    void focusEntry(int index);
    void focusCandidate(int index);

private:
    QVariantMap presentEntry(const QString &id) const;
    void readCandidates();
    bool inventoryReading() const;
    bool inventoryReady() const;
    void replaceCandidates(const QString &view, const QList<IPut::Client::Item> &rows);
    void readPlaylist();
    void appendPending();
    void clear();
    Transport m_transport;
    QHash<quint64, QString> m_reads;
    QMap<QString, IPut::Client::Item> m_tracks;
    QStringList m_trackOrder, m_entries, m_initialEntries;
    QSet<QString> m_selected;
    QSet<QString> m_readyViews;
    QVariantList m_playlists;
    QString m_device, m_deviceName, m_stagingPath, m_id, m_revision, m_name, m_initialName;
    QString m_search, m_error, m_inventoryError, m_pendingAdd;
    int m_generation = 0;
    quint64 m_saveRequest = 0;
    bool m_active = false, m_valid = false, m_busy = false, m_picking = false;
    bool m_loaded = false, m_confirmDiscard = false, m_closeAfterDiscard = false;
    bool m_waitingForStaging = false, m_refreshRequested = false;
};
