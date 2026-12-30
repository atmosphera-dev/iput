// SPDX-License-Identifier: GPL-3.0-or-later
#include "browser.h"
#include "choices.h"
#include "iput-dbus-contract.h"
#include "service-connection.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace IPut::Client {

QString libraryTarget(const QString &picked, const QStringList &paths, const QString &fallback) {
    return paths.contains(picked) ? picked : fallback;
}

const Item *indexedRow(const QList<Item> &rows, qsizetype index, const QString &id) {
    if (index < 0 || index >= rows.size() || rows.at(index).id != id)
        return nullptr;
    return &rows.at(index);
}

bool hasAvailableFolder(const QList<Item> &rows) {
    return std::any_of(rows.cbegin(), rows.cend(), [](const Item &row) { return row.available; });
}

QString Browser::readError(State state) {
    return state == State::Failed ? u"Could not load this list."_s : QString();
}

QString libraryRelativePath(const QString &path, const QList<LibraryFolderName> &folders,
                            const QString &home) {
    const LibraryFolderName *holder = nullptr;
    for (const auto &folder : folders) {
        const auto root = folder.path.endsWith(u'/') ? folder.path : folder.path + u'/';
        if (path.startsWith(root) && (!holder || folder.path.size() > holder->path.size()))
            holder = &folder;
    }
    if (holder) {
        const auto root =
            holder->path.endsWith(u'/') ? holder->path.size() : holder->path.size() + 1;
        return holder->name + u'/' + path.mid(root);
    }
    const auto homeRoot = home.endsWith(u'/') ? home : home + u'/';
    return !home.isEmpty() && path.startsWith(homeRoot) ? u"~/"_s + path.mid(homeRoot.size())
                                                        : path;
}

bool allRowsOffline(const QList<Item> &rows) {
    return !rows.isEmpty() && !hasAvailableFolder(rows);
}

bool browseNotReady(const QString &error) {
    return error == QLatin1StringView(iput::dbus::NotReady);
}

namespace {
const auto AllFolders = u"All folders"_s;

BrowseLocation typeLocation(const ContentType &type) {
    return {u"contentType"_s, type.id, type.title, {}};
}

const Item *catalogFolder(const Browser *folders, const QString &id) {
    if (!folders || !folders->library() || folders->view() != u"folders"_s)
        return nullptr;
    const auto &rows = folders->rows();
    const auto row = std::find_if(rows.cbegin(), rows.cend(), [&](const auto &entry) {
        return entry.kind == u"folder"_s && entry.id == id;
    });
    return row == rows.cend() ? nullptr : &*row;
}
} // namespace

Browser::Browser(ServiceConnection &service)
    : Browser(
          [&service](const BrowseTarget &target, const QString &view, const BrowseQuery &query) {
              return service.browse(target, view, query);
          }) {
    connect(&service, &ServiceConnection::intentFinished, this,
            [this](quint64 request, const QVariant &value, const QString &error, const QString &) {
                if (request == m_request)
                    complete(request, value.value<BrowseResult>(), error.isEmpty(),
                             browseNotReady(error));
            });
}

Browser::Browser(Read read) : m_read(std::move(read)), m_path{rootLocation()} {
    m_view = effectiveView();
    m_reload.setSingleShot(true);
    connect(&m_reload, &QTimer::timeout, this, &Browser::startRead);
}

bool Browser::ready() const {
    return m_sessionReady && (m_device.path.isEmpty() ? library() : m_device.ready);
}

BrowseLocation Browser::rootLocation() const {
    if (library() && m_defaultView.isEmpty())
        return typeLocation(ContentTypeRegistry::all().first());
    return library() ? BrowseLocation{u"root"_s, u"library"_s, u"Library"_s, {}}
                     : BrowseLocation{u"root"_s, u"staging"_s, u"Staging"_s, {}};
}

const BrowseLocation *Browser::folderLocation() const {
    return m_path.size() > 1 && m_path.at(1).kind == u"folder"_s ? &m_path.at(1) : nullptr;
}

QString Browser::folderScope() const {
    const auto *folder = folderLocation();
    return folder ? folder->id : QString();
}

QString Browser::directoryScope() const {
    if (!filesView())
        return {};
    for (auto location = m_path.crbegin(); location != m_path.crend(); ++location)
        if (location->kind == u"directory"_s)
            return location->id;
    return folderScope();
}

QString Browser::folderScopeTitle() const {
    const auto *folder = folderLocation();
    return folder ? folder->title : AllFolders;
}

QString Browser::contentType() const {
    return m_path.first().kind == u"contentType"_s ? m_path.first().id : QString();
}

QList<Choice> Browser::viewChoices() const {
    const auto *type = ContentTypeRegistry::find(contentType());
    return type ? contentViews(*type) : QList<Choice>{};
}

QList<BrowseFolderChoice> Browser::folderChoices(const Browser *folders, bool forOpening) const {
    const auto *type = ContentTypeRegistry::find(contentType());
    if (!type)
        return {};
    QList<BrowseFolderChoice> result;
    if (!forOpening)
        result.append({{}, AllFolders, u"folders"_s, {}, true});
    if (!folders || !folders->library() || folders->view() != u"folders"_s)
        return result;
    for (const auto &row : folders->rows()) {
        if (row.kind != u"folder"_s || row.id.isEmpty())
            continue;
        const bool eligible =
            forOpening || filesView() || folderHoldsContentType(*type, row.folderKind);
        result.append(
            {row.id, row.displayPath.isEmpty() ? row.title : row.displayPath,
             row.available ? u"folder"_s : u"folder-off"_s,
             row.available && !eligible ? u"Not available for this content type"_s : row.reason,
             row.available && eligible});
    }
    return result;
}

QString Browser::folderToOpen(const QString &id, const Browser *folders) const {
    if (contentType().isEmpty() || !folders || !folders->ready())
        return {};
    const auto *row = catalogFolder(folders, id.isEmpty() ? folderScope() : id);
    return row && row->available ? row->id : QString();
}

QString Browser::libraryFolderToOpen(const QString &id) const {
    const auto *row = catalogFolder(this, id);
    return row && row->available ? row->id : QString();
}

QString Browser::folderToShow(const QString &id, const Browser *folders) const {
    if (library() && filesView()) {
        if (id.isEmpty() && !directoryScope().isEmpty())
            return directoryScope();
        const auto &list = rows();
        const auto row = std::find_if(list.cbegin(), list.cend(), [&](const Item &entry) {
            return entry.kind == u"directory"_s && !id.isEmpty() && entry.id == id;
        });
        if (row != list.cend())
            return row->available ? row->path : QString();
    }
    return folders ? folderToOpen(id, folders) : libraryFolderToOpen(id);
}

QString Browser::itemToShow(qsizetype index, const QString &id) const {
    const auto *row = indexedRow(rows(), index, id);
    const bool file = row && (row->kind == u"song"_s || row->kind == u"music-video"_s ||
                              row->kind == u"playlist"_s);
    return library() && file && row->available && row->path.startsWith(u'/') ? row->path
                                                                             : QString();
}

qsizetype Browser::scopeSize() const {
    return folderScope().isEmpty() ? 1 : 2;
}

bool Browser::inGroup() const {
    return filesView() ? m_path.last().kind == u"playlist"_s : m_path.size() == scopeSize() + 2;
}

QString Browser::effectiveView() const {
    const auto scope = scopeSize();
    if (m_path.size() > scope)
        return m_path.at(scope).id;
    if (const auto *type = ContentTypeRegistry::find(contentType()))
        return u"files"_s;
    // The legacy folders model lists the catalogue only at its root.
    if (scope > 1 && m_defaultView == u"folders"_s)
        return u"albums"_s;
    if (!m_defaultView.isEmpty())
        return m_defaultView;
    if (library())
        return u"albums"_s;
    return m_device.disconnected ? u"playlists"_s : u"music-videos"_s;
}

void Browser::setContext(BrowseTarget::Surface surface, quint64 session, bool sessionReady,
                         BrowserDevice device) {
    const bool wasReady = ready();
    const bool newSource = m_surface != surface || m_session != session;
    const bool newDevice =
        m_device.path != device.path || m_device.incarnation != device.incarnation;
    const bool attachedChanged = m_device.disconnected != device.disconnected;
    m_surface = surface;
    m_session = session;
    m_sessionReady = sessionReady;
    m_device = std::move(device);
    if (newSource || (!library() && newDevice))
        m_path = {rootLocation()};
    const auto view = effectiveView();
    const bool viewChanged = view != m_view;
    m_view = view;
    if (newSource || newDevice)
        emit undoContextChanged();
    if (newSource || newDevice || viewChanged || wasReady != ready()) {
        resetRead();
    } else if (attachedChanged) {
        // A physically detached iPod can still have staging rows. Keep those and the chosen
        // group visible for an explicit tab, but don't accept a read from before the transition.
        m_request = 0;
        reload();
    }
}

void Browser::selectView(const QString &view) {
    if (m_defaultView == view && !canBack() && m_view == view && contentType().isEmpty())
        return;
    m_defaultView = view;
    const auto path = QList<BrowseLocation>{rootLocation()};
    if (m_path == path && m_view != effectiveView()) {
        m_view = effectiveView();
        resetRead();
    } else {
        changePath(path);
    }
}

void Browser::selectTab(const QString &view) {
    if (library())
        return;
    const auto title = choiceLabel(ChoiceKind::MediaView, view);
    if (title.isEmpty() || libraryOnlyView(view))
        return;
    auto path = m_path.first(scopeSize());
    path.append({u"tab"_s, view, title, {}});
    changePath(std::move(path));
}

void Browser::selectContentType(const QString &id, const Browser *folders) {
    const auto *type = ContentTypeRegistry::find(id);
    if (!library() || m_view == u"folders"_s || !type || id == contentType())
        return;
    auto chosen = m_chosenViews.value(id);
    if (chosen.isEmpty() && m_chosenViews.value(contentType()) == m_view &&
        type->views.contains(m_view))
        chosen = m_view;
    QList<BrowseLocation> path{typeLocation(*type)};
    if (const auto *folder = folderLocation(); folder && (!chosen.isEmpty() || !filesView())) {
        const auto *current = catalogFolder(folders, folder->id);
        const auto kind = current ? current->folderKind : folders ? QString() : folder->folderKind;
        if ((current || !folders) && folderHoldsContentType(*type, kind))
            path.append({folder->kind, folder->id, current ? current->title : folder->title, kind});
    }
    // A fresh content type opens the default tree at its roots. Only an explicit
    // choice is remembered for this session; browsing a directory is not a choice.
    if (!chosen.isEmpty()) {
        m_chosenViews.insert(id, chosen);
        if (chosen == u"files"_s && filesView() && path.size() == scopeSize())
            path.append(m_path.mid(scopeSize()));
        else
            path.append({u"view"_s, chosen, choiceLabel(ChoiceKind::MediaView, chosen), {}});
    }
    m_defaultView.clear();
    changePath(std::move(path));
}

void Browser::selectViewChoice(const QString &view) {
    const auto *type = ContentTypeRegistry::find(contentType());
    if (!type || !type->views.contains(view))
        return;
    m_chosenViews.insert(type->id, view);
    auto path = m_path.first(scopeSize());
    path.append({u"view"_s, view, choiceLabel(ChoiceKind::MediaView, view), {}});
    changePath(std::move(path));
}

QString Browser::viewLocationKind() const {
    return contentType().isEmpty() ? u"tab"_s : u"view"_s;
}

void Browser::invalidateLists(const QString &device) {
    const bool changedHere = !library() && !device.isEmpty() && device == m_device.path;
    if (changedHere) {
        const bool wasCurrent = rowsCurrent();
        ++m_listRevision;
        if (wasCurrent)
            emit rowsCurrentChanged();
    }
    if (device.isEmpty() || changedHere)
        reload();
}

void Browser::invalidateFolders() {
    if (m_view == u"folders"_s || !folderScope().isEmpty())
        reload();
}

void Browser::reload() {
    m_reload.start();
}

QList<Choice> Browser::sortChoices() const {
    QList<Choice> result;
    for (const auto &choice : choices(ChoiceKind::SortOrder))
        if (m_sortOrders.contains(choice.key))
            result.append(choice);
    return result;
}

bool Browser::canSort() const {
    return !sortChoices().isEmpty() && !inGroup() &&
           (m_view == u"songs"_s || m_view == u"music-videos"_s || m_view == u"artists"_s ||
            m_view == u"albums"_s || m_view == u"files"_s);
}

void Browser::setSortOrders(const QStringList &orders) {
    if (m_sortOrders == orders)
        return;
    m_sortOrders = orders;
    resetRead();
}

void Browser::setSort(const QString &order) {
    if (choiceIndex(ChoiceKind::SortOrder, order) < 0 || m_sort == order)
        return;
    m_sort = order;
    emit sortChanged();
    resetRead();
}

QString Browser::sortSummary() const {
    if (canSort()) {
        if (m_sort == u"added"_s)
            return u"Recently added first"_s;
        if (m_sort == u"last-played"_s)
            return u"Sorted by last played"_s;
        if (m_sort == u"most-played"_s)
            return u"Sorted by most played"_s;
    }
    return sortedByArtist() ? u"Sorted by artist"_s : QString();
}

BrowseRequest Browser::currentRequest() const {
    BrowseQuery query;
    if (canSort() && m_sortOrders.contains(m_sort))
        query.sort = m_sort;
    if (filesView()) {
        if (inGroup()) {
            query.groupKind = u"playlist"_s;
            query.groupId = m_path.last().id;
            return browseRequest(u"playlists"_s, query);
        }
        query.path = directoryScope();
        return browseRequest(m_view, query);
    }
    query.folder = folderScope();
    query.contentType = contentType();
    if (inGroup()) {
        query.groupKind = m_path.last().kind;
        query.groupId = m_path.last().id;
    }
    return browseRequest(m_view, query);
}

QVariantMap Browser::libraryFixContext() const {
    if (!library() || m_view.isEmpty() || m_view == u"folders"_s)
        return {};
    auto request = currentRequest();
    request.query.sort.clear();
    auto context = browseArguments({BrowseTarget::Surface::Library, {}}, request.query);
    context.insert(u"view"_s, request.view);
    return context;
}

void Browser::startRead() {
    if (!ready() || m_view.isEmpty())
        return;
    const BrowseTarget target{m_surface, m_device.path.isEmpty() ? QDBusObjectPath{}
                                                                 : QDBusObjectPath(m_device.path)};
    const auto request = currentRequest();
    m_requestContext = m_context;
    m_requestRevision = m_listRevision;
    m_request = m_read(target, request.view, request.query);
}

void Browser::complete(quint64 request, BrowseResult result, bool ok, bool notReady) {
    if (!m_request || request != m_request || m_requestContext != m_context || !ready())
        return;
    m_request = 0;
    if (notReady) {
        publish(m_result, State::Loading);
        return;
    }
    const bool wasCurrent = rowsCurrent();
    m_rowsRevision = m_requestRevision;
    publish(ok ? std::move(result) : BrowseResult{}, ok ? State::Ready : State::Failed);
    if (rowsCurrent() != wasCurrent)
        emit rowsCurrentChanged();
}

bool Browser::canOpenFolder(const Item &row) const {
    return library() && ready() && row.kind == u"folder"_s && row.available && !row.id.isEmpty();
}

void Browser::openFolder(qsizetype index, const QString &id, const Browser &source) {
    const auto *row = indexedRow(source.rows(), index, id);
    if (!source.library() || !row || !canOpenFolder(*row))
        return;
    changeFolder(row);
}

void Browser::selectFolder(const QString &id, const Browser *folders) {
    const auto *type = ContentTypeRegistry::find(contentType());
    if (!type || !ready())
        return;
    if (id.isEmpty()) {
        changeFolder(nullptr);
    } else if (const auto *row = catalogFolder(folders, id);
               row && canOpenFolder(*row) &&
               (filesView() || folderHoldsContentType(*type, row->folderKind))) {
        changeFolder(row);
    }
}

void Browser::changeFolder(const Item *row) {
    QList<BrowseLocation> path{m_path.first()};
    if (row)
        path.append({u"folder"_s, row->id, row->title, row->folderKind});
    if (m_path.size() > scopeSize())
        path.append(m_path.at(scopeSize()));
    changePath(std::move(path));
}

void Browser::openGroup(qsizetype index, const QString &id) {
    const auto *row = indexedRow(rows(), index, id);
    if (filesView() && !inGroup() && ready() && row && row->available &&
        row->kind == u"playlist"_s && !id.isEmpty()) {
        auto path = m_path;
        if (path.size() == scopeSize())
            path.append(
                {viewLocationKind(), m_view, choiceLabel(ChoiceKind::MediaView, m_view), {}});
        path.append({row->kind, row->id, row->title, {}});
        changePath(std::move(path));
        return;
    }
    const auto kind = browseGroupKind(m_view);
    if (!ready() || !row || id.isEmpty() || kind.isEmpty() || row->kind != kind || inGroup())
        return;
    auto path = m_path;
    if (path.size() == scopeSize())
        path.append({viewLocationKind(), m_view, choiceLabel(ChoiceKind::MediaView, m_view), {}});
    path.append({row->kind, row->id, row->title, {}});
    changePath(std::move(path));
}

void Browser::openDirectory(qsizetype index, const QString &id) {
    const auto *row = indexedRow(rows(), index, id);
    if (!ready() || !filesView() || !row || !row->available || row->kind != u"directory"_s ||
        id.isEmpty())
        return;
    auto path = m_path;
    if (path.size() == scopeSize())
        path.append({viewLocationKind(), m_view, choiceLabel(ChoiceKind::MediaView, m_view), {}});
    path.append({row->kind, row->id, row->title, {}});
    changePath(std::move(path));
}

void Browser::back() {
    navigateTo(m_path.size() - 2);
}

void Browser::navigateTo(qsizetype index) {
    if (index >= 0 && index < m_path.size() - 1)
        changePath(m_path.first(index + 1));
}

void Browser::changePath(QList<BrowseLocation> path) {
    if (m_path == path)
        return;
    m_path = std::move(path);
    m_view = effectiveView();
    resetRead();
}

void Browser::resetRead() {
    ++m_context;
    m_request = 0;
    publish({}, ready() && !m_view.isEmpty() ? State::Loading : State::Idle);
    reload();
}

void Browser::publish(BrowseResult result, State state) {
    const bool replaceRows = rows() != result.rows;
    if (replaceRows)
        emit rowsAboutToChange();
    m_result = std::move(result);
    m_state = state;
    if (replaceRows) {
        const bool contextChanged = m_rowsContext != m_context;
        // Clearing old rows during navigation does not publish the new context yet.
        if (!rows().isEmpty())
            m_rowsContext = m_context;
        emit rowsReplaced(contextChanged);
    }
    emit changed();
}

QString Browser::categoryCleanUpLabel() const {
    return library() || rows().isEmpty() ? QString() : rows().first().categoryCleanUpLabel;
}

bool Browser::sortedByArtist() const {
    return m_view == u"albums"_s && !rows().isEmpty() && !inGroup() &&
           (!canSort() || m_sort == u"name"_s);
}

} // namespace IPut::Client
