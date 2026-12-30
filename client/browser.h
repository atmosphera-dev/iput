// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"
#include "content-types.h"

#include <QObject>
#include <QHash>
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
    QString kind, id, title, folderKind;
    bool operator==(const BrowseLocation &) const = default;
};

struct BrowseFolderChoice {
    QString id, title, icon, reason;
    bool available;
};

QString libraryTarget(const QString &picked, const QStringList &paths, const QString &fallback);
const Item *indexedRow(const QList<Item> &rows, qsizetype index, const QString &id);
bool hasAvailableFolder(const QList<Item> &rows);
bool allRowsOffline(const QList<Item> &rows);
bool browseNotReady(const QString &error);

struct LibraryFolderName {
    QString path, name;
};
// A library file's path for display: the name of the library folder holding it (the innermost,
// when folders nest), then its path inside that folder. Outside every folder it stays absolute,
// with ~ for home.
QString libraryRelativePath(const QString &path, const QList<LibraryFolderName> &folders,
                            const QString &home);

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
    void selectContentType(const QString &type, const Browser *folders = nullptr);
    void selectViewChoice(const QString &view);
    void selectFolder(const QString &id, const Browser *folders = nullptr);
    void setSortOrders(const QStringList &orders);
    void setSort(const QString &order);
    const QString &sort() const { return m_sort; }
    QList<Choice> sortChoices() const;
    bool canSort() const;
    QString sortSummary() const;
    void invalidateLists(const QString &device);
    void invalidateFolders();
    void reload();
    void complete(quint64 request, BrowseResult result, bool ok, bool notReady = false);
    bool canOpenFolder(const Item &row) const;
    void openFolder(qsizetype index, const QString &id, const Browser &source);
    void openGroup(qsizetype index, const QString &id);
    // Folders & Files: list a folder row's contents; its name joins the path (breadcrumbs).
    void openDirectory(qsizetype index, const QString &id);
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
    // Folders & Files: the folder being listed, or empty for the library folders.
    QString directoryScope() const;
    bool filesView() const { return m_view == u"files"; }
    QString folderScopeTitle() const;
    QString contentType() const;
    BrowseRequest currentRequest() const;
    QVariantMap libraryFixContext() const;
    QList<Choice> viewChoices() const;
    QList<BrowseFolderChoice> folderChoices(const Browser *folders, bool forOpening = false) const;
    QString folderToOpen(const QString &id, const Browser *folders) const;
    // An available folder row of this Library folders catalogue.
    QString libraryFolderToOpen(const QString &id) const;
    // The folder to show in the file manager: an available Folders & Files folder row, the folder
    // being listed (for an empty id), or else a library folder as folderToOpen (with a catalogue)
    // or libraryFolderToOpen (without one) resolves it.
    QString folderToShow(const QString &id, const Browser *folders) const;
    // An available Library file row's path, to show selected in its folder.
    QString itemToShow(qsizetype index, const QString &id) const;
    bool canBack() const { return m_path.size() > 1; }
    bool inGroup() const;
    QString groupTitle() const { return inGroup() ? m_path.last().title : QString(); }
    const QList<Item> &rows() const { return m_result.rows; }
    // False from the moment this iPod reports a change until a list read after it arrives. The
    // rows stay visible meanwhile, but their IDs may be gone, for example after a rename.
    bool rowsCurrent() const { return m_rowsRevision == m_listRevision; }
    const QString &summary() const { return m_result.summary; }
    QString categoryCleanUpLabel() const;
    bool isEmpty() const { return m_state == State::Ready && rows().isEmpty(); }
    bool showLibraryBrowser() const { return m_state != State::Failed && !isEmpty(); }
    bool sortedByArtist() const;

signals:
    void sortChanged();
    void rowsAboutToChange();
    void rowsReplaced(bool contextChanged);
    void rowsCurrentChanged();
    void changed();
    void undoContextChanged();

private:
    BrowseLocation rootLocation() const;
    const BrowseLocation *folderLocation() const;
    qsizetype scopeSize() const;
    QString effectiveView() const;
    QString viewLocationKind() const;
    void changeFolder(const Item *row);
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
    QString m_sort = QStringLiteral("name");
    QStringList m_sortOrders;
    QHash<QString, QString> m_chosenViews;
    QList<BrowseLocation> m_path;
    State m_state = State::Idle;
    BrowseResult m_result;
    quint64 m_rowsContext = 0;
    quint64 m_listRevision = 0, m_requestRevision = 0, m_rowsRevision = 0;
};

} // namespace IPut::Client
