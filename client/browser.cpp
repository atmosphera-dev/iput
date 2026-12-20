// SPDX-License-Identifier: GPL-3.0-or-later
#include "browser.h"
#include "choices.h"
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

bool allRowsOffline(const QList<Item> &rows) {
    return !rows.isEmpty() && !hasAvailableFolder(rows);
}

bool browseNotReady(const QString &error) {
    return error == u"org.iput.IPut1.Error.NotReady"_s;
}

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

Browser::Browser(Read read) : m_read(std::move(read)), m_view(u"albums"_s), m_path{rootLocation()} {
    m_reload.setSingleShot(true);
    connect(&m_reload, &QTimer::timeout, this, &Browser::startRead);
}

bool Browser::ready() const {
    return m_sessionReady && (m_device.path.isEmpty() ? library() : m_device.ready);
}

BrowseLocation Browser::rootLocation() const {
    return library() ? BrowseLocation{u"root"_s, u"library"_s, u"Library"_s}
                     : BrowseLocation{u"root"_s, u"staging"_s, u"Staging"_s};
}

QString Browser::folderScope() const {
    return m_path.size() > 1 && m_path.at(1).kind == u"folder"_s ? m_path.at(1).id : QString();
}

qsizetype Browser::scopeSize() const {
    return folderScope().isEmpty() ? 1 : 2;
}

bool Browser::inGroup() const {
    return m_path.size() == scopeSize() + 2;
}

QString Browser::effectiveView() const {
    const auto scope = scopeSize();
    if (m_path.size() > scope)
        return m_path.at(scope).id;
    if (scope == 2)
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
    m_defaultView = view;
    if (!canBack() && m_view == effectiveView())
        return;
    m_path = {rootLocation()};
    m_view = effectiveView();
    resetRead();
}

void Browser::selectTab(const QString &view) {
    const auto title = choiceLabel(ChoiceKind::MediaView, view);
    if (title.isEmpty())
        return;
    auto path = m_path.first(scopeSize());
    path.append({u"tab"_s, view, title});
    changePath(std::move(path));
}

void Browser::invalidateLists(const QString &device) {
    if (device.isEmpty() || (!library() && device == m_device.path))
        reload();
}

void Browser::invalidateFolders() {
    if (m_view == u"folders"_s || !folderScope().isEmpty())
        reload();
}

void Browser::reload() {
    m_reload.start();
}

void Browser::startRead() {
    if (!ready() || m_view.isEmpty())
        return;
    const BrowseTarget target{m_surface, m_device.path.isEmpty() ? QDBusObjectPath{}
                                                                 : QDBusObjectPath(m_device.path)};
    BrowseQuery query;
    query.folder = folderScope();
    if (inGroup()) {
        query.groupKind = m_path.last().kind;
        query.groupId = m_path.last().id;
    }
    const auto request = browseRequest(m_view, query);
    m_requestContext = m_context;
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
    publish(ok ? std::move(result) : BrowseResult{}, ok ? State::Ready : State::Failed);
}

bool Browser::canOpenFolder(const Item &row) const {
    return library() && ready() && row.kind == u"folder"_s && row.available && !row.id.isEmpty();
}

void Browser::openFolder(qsizetype index, const QString &id, const Browser &source) {
    const auto *row = indexedRow(source.rows(), index, id);
    if (!source.library() || !row || !canOpenFolder(*row))
        return;
    changePath({rootLocation(), {u"folder"_s, row->id, row->title}});
}

void Browser::openGroup(qsizetype index, const QString &id) {
    const auto *row = indexedRow(rows(), index, id);
    const auto kind = browseGroupKind(m_view);
    if (!ready() || !row || id.isEmpty() || kind.isEmpty() || row->kind != kind || inGroup())
        return;
    auto path = m_path;
    if (path.size() == scopeSize())
        path.append({u"tab"_s, m_view, choiceLabel(ChoiceKind::MediaView, m_view)});
    path.append({row->kind, row->id, row->title});
    changePath(std::move(path));
}

void Browser::openGroup(qsizetype index, const QString &id, const Browser &source) {
    // Keep the existing bridge working until it calls the two entry points directly.
    if (&source != this || m_view == u"folders"_s)
        openFolder(index, id, source);
    else
        openGroup(index, id);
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
    if (replaceRows)
        emit rowsChanged();
    emit changed();
}

QString Browser::categoryCleanUpLabel() const {
    return library() || rows().isEmpty() ? QString() : rows().first().categoryCleanUpLabel;
}

bool Browser::sortedByArtist() const {
    return m_view == u"albums"_s && !rows().isEmpty() && !inGroup();
}

} // namespace IPut::Client
