// SPDX-License-Identifier: GPL-3.0-or-later
#include "browser.h"
#include "row-actions.h"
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

Browser::Browser(Read read) : m_read(std::move(read)) {
    m_reload.setSingleShot(true);
    connect(&m_reload, &QTimer::timeout, this, &Browser::startRead);
}

bool Browser::ready() const {
    return m_sessionReady && (m_device.path.isEmpty() ? library() : m_device.ready);
}

QString Browser::effectiveView() const {
    if (!m_explicitView.isEmpty() || library())
        return m_explicitView;
    return m_device.disconnected ? u"playlists"_s : u"music-videos"_s;
}

void Browser::setContext(BrowseTarget::Surface surface, quint64 session, bool sessionReady,
                         BrowserDevice device) {
    const bool wasReady = ready();
    const bool newTarget = m_surface != surface || m_session != session ||
                           m_device.path != device.path ||
                           m_device.incarnation != device.incarnation;
    const bool attachedChanged = m_device.disconnected != device.disconnected;
    m_surface = surface;
    m_session = session;
    m_sessionReady = sessionReady;
    m_device = std::move(device);
    const auto view = effectiveView();
    const bool viewChanged = view != m_view;
    m_view = view;
    if (newTarget)
        emit undoContextChanged();
    if (newTarget || viewChanged || wasReady != ready()) {
        resetContext(newTarget || viewChanged);
    } else if (attachedChanged) {
        // A physically detached iPod can still have staging rows. Keep those and the chosen
        // group visible for an explicit tab, but don't accept a read from before the transition.
        m_request = 0;
        reload();
    }
}

void Browser::selectView(const QString &view) {
    m_explicitView = view;
    const auto selected = effectiveView();
    if (m_view == selected)
        return;
    m_view = selected;
    resetContext(true);
}

void Browser::invalidateLists(const QString &device) {
    if (device.isEmpty() || (!library() && device == m_device.path))
        reload();
}

void Browser::invalidateFolders() {
    if (m_view == u"folders"_s)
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
    m_requestContext = m_context;
    m_request = m_read(target, inGroup() ? u"members"_s : m_view, {m_parent, {}, {}});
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
    return ready() && row.kind == u"folder"_s && row.available;
}

void Browser::openGroup(qsizetype index, const QString &id, const Browser &source) {
    const auto *row = indexedRow(source.rows(), index, id);
    if (!ready() || !row || !opensGroup(*row) || (&source != this && !canOpenFolder(*row)))
        return;
    if (m_parent == row->id && m_groupTitle == row->title)
        return;
    m_parent = row->id;
    m_groupTitle = row->title;
    resetContext(false);
}

void Browser::back() {
    if (inGroup())
        resetContext(true);
}

void Browser::resetContext(bool clearGroup) {
    ++m_context;
    m_request = 0;
    if (clearGroup) {
        m_parent.clear();
        m_groupTitle.clear();
    }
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
    return m_view == u"albums"_s && !rows().isEmpty() && m_groupTitle.isEmpty();
}

} // namespace IPut::Client
