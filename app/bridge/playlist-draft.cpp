// SPDX-License-Identifier: GPL-3.0-or-later
#include "playlist-draft.h"

#include <QDir>
#include <QFileInfo>
#include <algorithm>

using namespace Qt::StringLiterals;

namespace {
QString playlistError(const QString &code, const QString &message, const QString &fallback) {
    if (code.startsWith(u"org.freedesktop.DBus."_s) || code.endsWith(u"OwnerChanged"_s) ||
        code.endsWith(u"Unavailable"_s) || code.endsWith(u"InvalidReply"_s))
        return u"Could not reach the iPut service. Your draft is kept. Reconnect and reopen the playlist to continue."_s;
    return message.isEmpty() ? fallback : message;
}
} // namespace

PlaylistDraft::PlaylistDraft(Transport transport, QObject *parent)
    : QObject(parent), m_transport(std::move(transport)) {}

void PlaylistDraft::begin(const QString &device, int generation, const QString &deviceName,
                          const QString &stagingPath, const QString &id, const QString &add) {
    if (active() || device.isEmpty() || stagingPath.isEmpty())
        return;
    clear();
    m_device = device;
    m_deviceName = deviceName;
    m_stagingPath = stagingPath;
    m_generation = generation;
    m_id = id;
    m_pendingAdd = add;
    m_active = m_valid = true;
    m_picking = !add.isEmpty();
    m_loaded = id.isEmpty() && !m_picking;
    readCandidates();
    if (m_picking)
        m_reads.insert(m_transport.list(m_device, u"playlists"_s), u"playlists"_s);
    else if (!id.isEmpty())
        readPlaylist();
    emit changed();
}

void PlaylistDraft::readCandidates() {
    for (const auto &view : {u"songs"_s, u"music-videos"_s}) {
        m_readyViews.remove(view);
        m_reads.insert(m_transport.list(m_device, view), view);
    }
}

bool PlaylistDraft::inventoryReading() const {
    return std::any_of(m_reads.cbegin(), m_reads.cend(),
                       [](const QString &kind) { return kind != u"document"_s; });
}

bool PlaylistDraft::inventoryReady() const {
    return m_readyViews.contains(u"songs"_s) && m_readyViews.contains(u"music-videos"_s);
}

void PlaylistDraft::refreshStaging(const QString &device) {
    if (!active() || !m_valid || device != m_device)
        return;
    if (inventoryReading()) {
        m_refreshRequested = true;
        return;
    }
    m_refreshRequested = m_waitingForStaging = false;
    m_inventoryError.clear();
    readCandidates();
    if (m_picking)
        m_reads.insert(m_transport.list(m_device, u"playlists"_s), u"playlists"_s);
    emit changed();
}

void PlaylistDraft::replaceCandidates(const QString &view, const QList<IPut::Client::Item> &rows) {
    const auto kind = view == u"songs"_s ? u"song"_s : u"music-video"_s;
    QSet<QString> retained;
    for (const auto &item : rows) {
        if (item.kind == kind)
            retained.insert(item.id);
    }
    for (auto it = m_tracks.begin(); it != m_tracks.end();) {
        if (it->kind == kind && !retained.contains(it.key())) {
            m_trackOrder.removeAll(it.key());
            m_selected.remove(it.key());
            it = m_tracks.erase(it);
        } else {
            ++it;
        }
    }
    for (const auto &item : rows) {
        if (item.kind != kind)
            continue;
        if (!m_tracks.contains(item.id))
            m_trackOrder.append(item.id);
        m_tracks.insert(item.id, item);
        if (!item.available || item.state == u"will-be-removed"_s)
            m_selected.remove(item.id);
    }
}

void PlaylistDraft::readPlaylist() {
    m_reads.insert(m_transport.read(m_device, m_id), u"document"_s);
}

void PlaylistDraft::revalidate(const QString &device, int generation, bool ready, bool busy) {
    if (!active())
        return;
    if (m_valid && (m_device != device || m_generation != generation || !ready)) {
        m_valid = false;
        m_reads.clear();
        m_waitingForStaging = m_refreshRequested = false;
        m_saveRequest = 0;
        m_error =
            u"This iPod or the iPut service changed. Your draft is kept; close it and reopen the playlist to continue."_s;
    }
    m_busy = busy;
    emit changed();
}

void PlaylistDraft::appendPending() {
    if (!m_pendingAdd.isEmpty()) {
        m_entries.append(m_pendingAdd);
        m_pendingAdd.clear();
    }
}

void PlaylistDraft::completeRead(quint64 request, const QVariant &reply, const QString &error,
                                 const QString &message) {
    if (!m_reads.contains(request) || !m_valid)
        return;
    const auto kind = m_reads.take(request);
    if (kind != u"document"_s && error.endsWith(u"NotReady"_s)) {
        m_waitingForStaging = true;
        m_inventoryError =
            u"Staged tracks are not ready. Retry to check this iPod's staging area again."_s;
    } else if (!error.isEmpty()) {
        auto &destination = kind == u"document"_s ? m_error : m_inventoryError;
        destination = playlistError(error, message,
                                    u"Could not read this iPod's staged playlists. Try again."_s);
    } else if (kind == u"document"_s) {
        const auto document = reply.toMap();
        if (document.value(u"id"_s).toString() != m_id ||
            document.value(u"revision"_s).toString().isEmpty()) {
            m_error = u"The playlist could not be read. Try again."_s;
        } else {
            m_revision = document.value(u"revision"_s).toString();
            m_initialName = m_name = document.value(u"name"_s).toString();
            m_initialEntries = m_entries = document.value(u"entries"_s).toStringList();
            m_loaded = true;
            appendPending();
            emit entriesChanged();
        }
    } else if (!reply.canConvert<IPut::Client::BrowseResult>()) {
        m_inventoryError = u"The staged tracks could not be read. Try again."_s;
    } else if (kind == u"playlists"_s) {
        m_playlists.clear();
        for (const auto &item : reply.value<IPut::Client::BrowseResult>().rows) {
            if (item.kind == u"playlist"_s && item.state != u"will-be-removed"_s)
                m_playlists.append(QVariantMap{{u"id"_s, item.id}, {u"title"_s, item.title}});
        }
    } else {
        replaceCandidates(kind, reply.value<IPut::Client::BrowseResult>().rows);
        m_readyViews.insert(kind);
        emit entriesChanged();
        emit candidatesChanged();
    }
    if (m_refreshRequested && !inventoryReading())
        refreshStaging(m_device);
    emit changed();
}

QString PlaylistDraft::orderTitle() const {
    // A playlist that has not been read is not one with 0 tracks.
    return m_loaded ? u"Playlist   %1 tracks"_s.arg(m_entries.size()) : u"Playlist"_s;
}

QString PlaylistDraft::emptyOrderText() const {
    if (!m_loaded)
        return u"Playlist contents are not loaded."_s;
    if (!inventoryReady())
        return u"Staged tracks are not loaded."_s;
    return m_tracks.isEmpty()
               ? u"You can save an empty playlist now. Stage songs or music videos on this iPod to add them later."_s
               : u"Add songs and music videos from the right."_s;
}

QString PlaylistDraft::emptyCandidateText() const {
    if (!inventoryReady())
        return u"Staged tracks are not loaded."_s;
    return m_tracks.isEmpty() ? u"No staged tracks on this iPod."_s : u"No matching tracks."_s;
}

bool PlaylistDraft::dirty() const {
    return active() && (m_name != m_initialName || m_entries != m_initialEntries);
}

bool PlaylistDraft::canSave() const {
    return editable() && !picking() && m_loaded && !m_name.trimmed().isEmpty() &&
           (m_id.isEmpty() || dirty());
}

bool PlaylistDraft::canRetry() const {
    return active() && m_valid && !saving() && !loading() &&
           (!m_inventoryError.isEmpty() || (!m_loaded && !m_error.isEmpty()));
}

QString PlaylistDraft::destination() const {
    if (!active())
        return {};
    const auto parent = m_id.isEmpty() ? u"Playlists"_s : QFileInfo(m_id).path();
    const auto path = m_id.isEmpty() || m_name != m_initialName
                          ? parent + u'/' + m_name.trimmed() + u".m3u8"_s
                          : m_id;
    return QDir(m_stagingPath).filePath(path);
}

QVariantMap PlaylistDraft::presentEntry(const QString &id) const {
    const auto found = m_tracks.constFind(id);
    const bool available =
        found != m_tracks.cend() && found->available && found->state != u"will-be-removed"_s;
    const auto title = found == m_tracks.cend() ? QFileInfo(id).fileName() : found->title;
    return {
        {u"id"_s, id},
        {u"title"_s, id.startsWith(u"missing:"_s) ? u"Unavailable entry"_s : title},
        {u"artist"_s, available ? found->artist : u"Unavailable - preserved in this playlist"_s},
        {u"path"_s, found == m_tracks.cend() ? id : found->path},
        {u"available"_s, available},
        {u"selected"_s, m_selected.contains(id)}};
}

QVariantList PlaylistDraft::entries() const {
    QVariantList result;
    for (const auto &id : m_entries) {
        auto row = presentEntry(id);
        row.remove(u"selected"_s);
        result.append(row);
    }
    return result;
}

QVariantList PlaylistDraft::candidates() const {
    QVariantList result;
    for (const auto &id : m_trackOrder) {
        const auto row = presentEntry(id);
        if (m_search.isEmpty() ||
            row.value(u"title"_s).toString().contains(m_search, Qt::CaseInsensitive) ||
            row.value(u"artist"_s).toString().contains(m_search, Qt::CaseInsensitive) ||
            row.value(u"path"_s).toString().contains(m_search, Qt::CaseInsensitive))
            result.append(row);
    }
    return result;
}

void PlaylistDraft::setName(const QString &name) {
    if (editable() && !m_picking) {
        m_name = name;
        emit changed();
    }
}

void PlaylistDraft::setSearch(const QString &search) {
    m_search = search;
    emit candidatesChanged();
    emit changed();
}

void PlaylistDraft::toggleCandidate(const QString &id) {
    if (!editable() || !m_tracks.contains(id) || !presentEntry(id).value(u"available"_s).toBool())
        return;
    if (!m_selected.remove(id))
        m_selected.insert(id);
    emit candidatesChanged();
    emit changed();
    const auto rows = candidates();
    for (qsizetype index = 0; index < rows.size(); ++index) {
        if (rows.at(index).toMap().value(u"id"_s).toString() == id) {
            emit focusCandidate(int(index));
            break;
        }
    }
}

void PlaylistDraft::addSelected() {
    if (!editable() || m_picking)
        return;
    for (const auto &id : m_trackOrder) {
        if (m_selected.contains(id))
            m_entries.append(id);
    }
    m_selected.clear();
    emit entriesChanged();
    emit candidatesChanged();
    emit changed();
}

void PlaylistDraft::removeEntry(int index) {
    if (editable() && index >= 0 && index < m_entries.size()) {
        m_entries.removeAt(index);
        emit entriesChanged();
        emit changed();
        emit focusEntry(qMin(index, int(m_entries.size()) - 1));
    }
}

void PlaylistDraft::moveEntry(int from, int to) {
    if (editable() && from >= 0 && to >= 0 && from < m_entries.size() && to < m_entries.size() &&
        from != to) {
        m_entries.move(from, to);
        emit entriesChanged();
        emit changed();
        emit focusEntry(to);
    }
}

void PlaylistDraft::choosePlaylist(const QString &id) {
    if (!editable() || !m_picking)
        return;
    bool found = id.isEmpty();
    for (const auto &row : m_playlists)
        found |= row.toMap().value(u"id"_s).toString() == id;
    if (!found)
        return;
    m_id = id;
    m_picking = false;
    if (id.isEmpty()) {
        m_loaded = true;
        appendPending();
        emit entriesChanged();
    } else {
        readPlaylist();
    }
    emit changed();
}

void PlaylistDraft::retry() {
    if (!canRetry())
        return;
    m_waitingForStaging = false;
    if (!m_loaded)
        m_error.clear();
    m_inventoryError.clear();
    readCandidates();
    if (m_picking)
        m_reads.insert(m_transport.list(m_device, u"playlists"_s), u"playlists"_s);
    else if (!m_id.isEmpty() && !m_loaded)
        readPlaylist();
    emit changed();
}

void PlaylistDraft::save() {
    if (!canSave())
        return;
    m_error.clear();
    m_saveRequest = m_transport.save(m_device, m_id, m_revision, m_name.trimmed(), m_entries);
    emit changed();
}

void PlaylistDraft::completeSave(quint64 request, const IPut::Client::OperationOutcome &outcome) {
    if (!m_saveRequest || request != m_saveRequest || !m_valid)
        return;
    m_saveRequest = 0;
    if (outcome.state == u"done"_s && !outcome.skippedCount) {
        clear();
    } else if (outcome.state == u"finished-unknown"_s) {
        m_valid = false;
        m_error =
            u"The save result is unknown. Your draft is kept. Reopen the playlist to check what was saved before trying again."_s;
    } else {
        m_error = playlistError(
            outcome.errorCode, outcome.message,
            u"The playlist was not saved. Your draft is kept. Check this iPod and try again."_s);
    }
    emit changed();
}

void PlaylistDraft::requestDismiss() {
    if (saving())
        return;
    if (dirty())
        m_confirmDiscard = true;
    else
        clear();
    emit changed();
}

void PlaylistDraft::keepEditing() {
    m_confirmDiscard = m_closeAfterDiscard = false;
    emit changed();
}

void PlaylistDraft::discard() {
    if (saving())
        return;
    const bool close = m_closeAfterDiscard;
    clear();
    emit changed();
    if (close)
        emit closeApproved();
}

bool PlaylistDraft::requestClose() {
    if (!active())
        return true;
    m_closeAfterDiscard = true;
    requestDismiss();
    return !active();
}

void PlaylistDraft::clear() {
    m_reads.clear();
    m_readyViews.clear();
    m_tracks.clear();
    m_trackOrder.clear();
    m_entries.clear();
    m_initialEntries.clear();
    m_selected.clear();
    m_playlists.clear();
    m_id.clear();
    m_revision.clear();
    m_name.clear();
    m_initialName.clear();
    m_search.clear();
    m_error.clear();
    m_inventoryError.clear();
    m_pendingAdd.clear();
    m_saveRequest = 0;
    m_waitingForStaging = m_refreshRequested = false;
    m_active = m_valid = m_busy = m_picking = m_loaded = m_confirmDiscard = m_closeAfterDiscard =
        false;
    emit entriesChanged();
    emit candidatesChanged();
}
