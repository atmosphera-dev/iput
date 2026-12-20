// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"

#include <QObject>
#include <QTimer>
#include <functional>

namespace IPut::Client {

class ServiceConnection;

struct BrowserDevice {
    QString path;
    quint64 incarnation = 0; // A device can leave and return at the same path.
    bool ready = false;
    bool disconnected = false;
};

struct BrowseLocation {
    QString kind, id, title;
    bool operator==(const BrowseLocation &) const = default;
};

QString libraryTarget(const QString &picked, const QStringList &paths, const QString &fallback);
const Item *indexedRow(const QList<Item> &rows, qsizetype index, const QString &id);
bool hasAvailableFolder(const QList<Item> &rows);
bool allRowsOffline(const QList<Item> &rows);
bool browseNotReady(const QString &error);

class Browser final : public QObject {
    Q_OBJECT
public:
    enum class State { Idle, Loading, Ready, Failed };
    using Read = std::function<quint64(const BrowseTarget &, const QString &, const BrowseQuery &)>;

    explicit Browser(ServiceConnection &service);
    explicit Browser(Read read);

    void setContext(BrowseTarget::Surface surface, quint64 session, bool sessionReady,
                    BrowserDevice device);
    void selectView(const QString &view); // Default view for dedicated list models.
    void selectTab(const QString &view);
    void invalidateLists(const QString &device);
    void invalidateFolders();
    void reload();
    void complete(quint64 request, BrowseResult result, bool ok, bool notReady = false);
    bool canOpenFolder(const Item &row) const;
    void openFolder(qsizetype index, const QString &id, const Browser &source);
    void openGroup(qsizetype index, const QString &id);
    void openGroup(qsizetype index, const QString &id, const Browser &source);
    void back();
    void navigateTo(qsizetype index);

    bool library() const { return m_surface == BrowseTarget::Surface::Library; }
    bool ready() const;
    bool hasTarget() const { return ready() && m_device.ready; }
    quint64 context() const { return m_context; }
    State state() const { return m_state; }
    static QString readError(State state);
    const QString &view() const { return m_view; }
    const QList<BrowseLocation> &path() const { return m_path; }
    QString folderScope() const;
    bool canBack() const { return m_path.size() > 1; }
    bool inGroup() const;
    QString groupTitle() const { return inGroup() ? m_path.last().title : QString(); }
    const QList<Item> &rows() const { return m_result.rows; }
    const QString &summary() const { return m_result.summary; }
    QString categoryCleanUpLabel() const;
    bool isEmpty() const { return m_state == State::Ready && rows().isEmpty(); }
    bool showLibraryBrowser() const { return m_state != State::Failed && !isEmpty(); }
    bool sortedByArtist() const;

signals:
    void rowsAboutToChange();
    void rowsChanged();
    void changed();
    void undoContextChanged();

private:
    BrowseLocation rootLocation() const;
    qsizetype scopeSize() const;
    QString effectiveView() const;
    void changePath(QList<BrowseLocation> path);
    void resetRead();
    void startRead();
    void publish(BrowseResult result, State state);

    Read m_read;
    QTimer m_reload;
    BrowseTarget::Surface m_surface = BrowseTarget::Surface::Library;
    BrowserDevice m_device;
    quint64 m_session = 0, m_context = 0;
    quint64 m_request = 0, m_requestContext = 0;
    bool m_sessionReady = false;
    QString m_defaultView, m_view;
    QList<BrowseLocation> m_path;
    State m_state = State::Idle;
    BrowseResult m_result;
};

} // namespace IPut::Client
