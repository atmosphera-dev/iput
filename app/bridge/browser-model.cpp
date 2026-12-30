// SPDX-License-Identifier: GPL-3.0-or-later
#include "browser-model.h"
#include "app-session.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUrl>
#include <algorithm>
#include <chrono>
#include <utility>

using namespace IPut::Client;
using namespace Qt::StringLiterals;
using namespace std::chrono_literals;
using iput::preview::PreviewEntry;
using iput::preview::PreviewSession;

namespace {
enum RowRole { RowInfo = Qt::UserRole + 1, Actions };

bool isMedia(const Item &row) {
    return row.kind == u"song"_s || row.kind == u"music-video"_s;
}

QVariantList presentFolderChoices(const QList<BrowseFolderChoice> &choices) {
    QVariantList result;
    for (const auto &folder : choices) {
        result.append(QVariantMap{{u"id"_s, folder.id},
                                  {u"label"_s, folder.title},
                                  {u"icon"_s, folder.icon},
                                  {u"enabled"_s, folder.available},
                                  {u"reason"_s, folder.reason}});
    }
    return result;
}
} // namespace

bool BrowserRow::directory() const {
    return m_row.kind == u"directory"_s;
}

bool BrowserRow::media() const {
    return isMedia(m_row);
}

QString BrowserRow::previewLabel(bool playing) const {
    if (!m_row.canPreview && !m_row.reason.isEmpty())
        return m_row.reason;
    return (playing ? u"Pause - "_s : u"Play - "_s) + fileSystemName();
}

QString BrowserRow::fileSystemName() const {
    if (!m_row.fileName.isEmpty())
        return m_row.fileName;
    return !directory() && !m_row.path.isEmpty() ? QFileInfo(m_row.path).fileName() : m_row.title;
}

QString BrowserRow::fileSystemGlyph() const {
    if (directory())
        return m_row.available ? u"folder"_s : u"folder-off"_s;
    if (m_row.kind == u"playlist"_s)
        return u"playlist"_s;
    return m_row.video ? u"movie"_s : u"music"_s;
}

QString BrowserRow::fileSystemMetric() const {
    if (directory()) {
        if (!m_row.available || m_row.needsFixCount == 0)
            return {};
        return u"%1 %2"_s.arg(m_row.needsFixCount)
            .arg(m_row.needsFixCount == 1 ? u"needs fixing"_s : u"need fixing"_s);
    }
    if (m_row.kind == u"playlist"_s)
        return u"%1 %2"_s.arg(m_row.count).arg(m_row.count == 1 ? u"track"_s : u"tracks"_s);
    return m_row.countText.isEmpty() ? m_row.durationText : m_row.countText;
}

QString BrowserRow::fileSystemSubtitle() const {
    if (directory() && m_row.available && m_row.count == 0 && m_row.subtitle.isEmpty())
        return u"Empty folder"_s;
    if (directory() && m_row.available)
        return QString(m_row.subtitle).replace(u", "_s, u" \u00b7 "_s);
    return !m_row.available && directory() ? (m_row.reason.isEmpty() ? u"Offline"_s : m_row.reason)
                                           : m_row.subtitle;
}

QString BrowserRow::fileSystemSize() const {
    return !m_row.available                          ? QString{}
           : m_row.sizeText.isEmpty() && directory() ? u"0 B"_s
                                                     : m_row.sizeText;
}

QString BrowserModel::emptyDescription() const {
    return filesView() ? u"No supported files here"_s : u"Nothing here yet."_s;
}

QString BrowserModel::breadcrumbScopeTitle() const {
    if (filesView() && m_browser.path().last().kind == u"directory"_s)
        return m_browser.path().first().title;
    return folderScopeTitle();
}

QVariantList BrowserModel::breadcrumbTrail() const {
    QVariantList result;
    const auto &locations = m_browser.path();
    for (qsizetype i = 1; i < locations.size(); ++i) {
        const auto &location = locations.at(i);
        if (location.kind == u"directory"_s || (inGroup() && i == locations.size() - 1))
            result.append(QVariantMap{{u"title"_s, location.title},
                                      {u"index"_s, i},
                                      {u"current"_s, i == locations.size() - 1}});
    }
    return result;
}

QString BrowserModel::locationKey() const {
    QJsonArray locations;
    for (const auto &location : m_browser.path())
        locations.append(QJsonArray{location.kind, location.id});
    return view() + QString::fromUtf8(QJsonDocument(locations).toJson(QJsonDocument::Compact));
}

BrowserModel::BrowserModel(QObject *parent)
    : QAbstractListModel(parent), m_session(AppSession::current()),
      m_browser(m_session.connection()), m_edit(*this), m_save(*this),
      m_playlist({[this](const QString &device, const QString &view) {
                      return m_session.connection().browse(
                          {BrowseTarget::Surface::Staging, QDBusObjectPath(device)}, view);
                  },
                  [this](const QString &device, const QString &id) {
                      return m_session.connection().getPlaylist(device, id);
                  },
                  [this](const QString &device, const QString &id, const QString &revision,
                         const QString &name, const QStringList &entries) {
                      return m_session.connection().savePlaylist(device, id, revision, name,
                                                                 entries);
                  }},
                 this) {
    connect(&m_session.connection(), &ServiceConnection::intentFinished, &m_playlist,
            &PlaylistDraft::completeRead);
    connect(&m_session.connection(), &ServiceConnection::operationFinished, &m_playlist,
            &PlaylistDraft::completeSave);
    connect(&m_session, &AppSession::changed, this, &BrowserModel::syncDevice);
    connect(&m_browser, &Browser::sortChanged, this, &BrowserModel::sortChanged);
    connect(&m_session, &AppSession::generationChanged, this, &BrowserModel::syncDevice);
    connect(&m_session, &AppSession::fixesChanged, this, [this] {
        updateActions();
        emit changed();
    });
    connect(&m_reveal, &iput::app::FileManagerReveal::finished, this,
            [this](const QString &path, iput::app::RevealRoute route) {
                if (route == iput::app::RevealRoute::Failed)
                    m_session.notify(u"Open folder"_s,
                                     u"Could not open %1 in the file manager."_s.arg(path));
            });
    connect(&m_session, &AppSession::listsInvalidated, &m_browser, &Browser::invalidateLists);
    connect(&m_session, &AppSession::listsInvalidated, &m_playlist, &PlaylistDraft::refreshStaging);
    connect(&m_session, &AppSession::foldersInvalidated, &m_browser, &Browser::invalidateFolders);
    connect(&m_browser, &Browser::rowsAboutToChange, this, [this] {
        m_rowIdsBeforeReset = rowIds();
        beginResetModel();
    });
    connect(&m_browser, &Browser::rowsReplaced, this, [this](bool contextChanged) {
        const int keepRow = contextChanged ? -1 : retainedRow();
        endResetModel();
        emit rowsReplaced(contextChanged, keepRow);
        syncPreviewContext(true);
    });
    connect(&m_session.connection(), &ServiceConnection::intentFinished, this,
            [this](quint64 id, const QVariant &reply, const QString &error, const QString &) {
                if (!m_countsRequest || id != m_countsRequest)
                    return;
                m_countsRequest = 0;
                const auto counts = error.isEmpty() ? reply.toMap() : QVariantMap{};
                const auto view = counts.value(u"view"_s).toUInt();
                const auto all = counts.value(u"all"_s).toUInt();
                m_fixView = view;
                m_fixAll = all;
                emit libraryFixCountsChanged();
            });
    m_libraryUndoTimeout.setSingleShot(true);
    m_libraryUndoTimeout.setInterval(10s);
    connect(&m_libraryUndoTimeout, &QTimer::timeout, this, &BrowserModel::dismissUndo);
    connect(&m_session.connection(), &ServiceConnection::operationFinished, this,
            [this](quint64 id, const OperationOutcome &outcome, const QString &) {
                if (m_libraryUndo.complete(id, outcome)) {
                    if (m_libraryUndo.token().isEmpty())
                        m_libraryUndoTimeout.stop();
                    else {
                        m_undoRemaining = 10000;
                        if (!m_undoPaused)
                            m_libraryUndoTimeout.start(m_undoRemaining);
                    }
                    emit undoMessageChanged();
                }
            });
    connect(&m_browser, &Browser::changed, this, [this] {
        refreshLibraryFixCounts();
        syncPreviewContext();
        m_edit.revalidate();
        m_save.revalidate();
        if (videoPreviewActive())
            emit previewChanged(); // The device's context action may have changed.
        emit changed();
    });
    connect(&m_browser, &Browser::rowsCurrentChanged, this, &BrowserModel::updateActions);
    connect(&m_browser, &Browser::undoContextChanged, this, [this] { m_undo.reset(); });
    connect(&m_browser, &Browser::changed, this, &BrowserModel::folderChoicesChanged);
    syncDevice();
}

BrowserModel::~BrowserModel() {
    if (m_preview) {
        disconnect(&m_preview->session(), nullptr, this, nullptr);
        m_preview->session().contextHidden(m_previewContext);
    }
}

int BrowserModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_browser.rows().size());
}

void BrowserModel::setCurrentRow(int index) {
    m_currentRow = index;
}

QStringList BrowserModel::rowIds() const {
    QStringList ids;
    ids.reserve(rowCount());
    for (const auto &row : m_browser.rows())
        ids.append(row.id);
    return ids;
}

int BrowserModel::retainedRow() const {
    const auto id = m_rowIdsBeforeReset.value(m_currentRow);
    if (id.isEmpty())
        return -1;
    // Group members may repeat a row ID. Prefer the same occurrence if it is still there.
    if (indexedRow(m_browser.rows(), m_currentRow, id))
        return m_currentRow;
    return int(rowIds().indexOf(id));
}

int BrowserModel::rowAfterReload(int index) const {
    const auto id = m_rowIdsBeforeReset.value(index);
    const auto ids = rowIds();
    if (id.isEmpty())
        return -1;
    if (ids == m_rowIdsBeforeReset)
        return index;
    return m_rowIdsBeforeReset.count(id) == 1 && ids.count(id) == 1 ? int(ids.indexOf(id)) : -1;
}

QHash<int, QByteArray> BrowserModel::roleNames() const {
    return {{RowInfo, "rowInfo"}, {Actions, "rowActions"}};
}

QVariant BrowserModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount())
        return {};
    const auto &row = m_browser.rows().at(index.row());
    if (role == RowInfo)
        return QVariant::fromValue(
            BrowserRow(row, presentRowMarker(row, m_syncing), libraryPath(row.path)));
    if (role == Actions)
        return QVariant::fromValue(
            BrowserActions(describe(row), canAddToPlaylist(row), m_session.fixing(rowFix(row))));
    return {};
}

const QList<Item> &BrowserModel::destinationRows() const {
    static const QList<Item> emptyRows;
    return m_destinations ? m_destinations->browser().rows() : emptyRows;
}

void BrowserModel::setDestinations(BrowserModel *model) {
    if (m_destinations == model)
        return;
    if (m_destinations)
        disconnect(m_destinations, nullptr, this, nullptr);
    m_destinations = model;
    if (model) {
        connect(model, &BrowserModel::changed, this, &BrowserModel::updateActions);
        connect(model, &QObject::destroyed, this, [this] {
            updateActions();
            emit destinationsChanged();
        });
    }
    updateActions();
    emit destinationsChanged();
}

void BrowserModel::setDefaultDevice(DeviceHandle *device) {
    if (m_defaultDevice == device)
        return;
    m_defaultDevice = device;
    syncDevice();
    emit defaultDeviceChanged();
}

void BrowserModel::setLibrary(bool library) {
    if (m_library != library) {
        m_library = library;
        syncDevice();
        emit libraryChanged();
    }
}

void BrowserModel::pickTarget(const QString &path) {
    m_pickedTarget = path;
    syncDevice();
}

void BrowserModel::pickTargetChoice(int index) {
    if (const auto path = m_session.devices()->choicePath(index); !path.isEmpty())
        pickTarget(path);
}

void BrowserModel::syncDevice() {
    m_browser.setSortOrders(
        m_session.connection().snapshot().root.value("SortOrders").toStringList());
    m_browser.setSort(m_session.listSort(m_library));
    auto *device = m_defaultDevice.data();
    if (m_library && !m_pickedTarget.isEmpty()) {
        device = m_session.deviceAt(libraryTarget(m_pickedTarget, m_session.devices()->paths(),
                                                  device ? device->objectPath() : QString()));
    }
    const bool switched = m_device != device;
    if (switched) {
        if (m_device)
            disconnect(m_device, nullptr, this, nullptr);
        m_device = device;
        if (device)
            connect(device, &DeviceHandle::changed, this, &BrowserModel::syncDevice);
    }
    BrowserDevice target;
    if (device)
        target = {device->objectPath(), device->incarnation(), device->ready(),
                  device->connectionState() == u"disconnected"_s};
    m_browser.setContext(m_library ? BrowseTarget::Surface::Library
                                   : BrowseTarget::Surface::Staging,
                         m_session.generation(), m_session.ready(), std::move(target));
    m_playlist.revalidate(device ? device->objectPath() : QString(), m_session.generation(),
                          m_session.ready() && device && device->ready(),
                          device && device->stagingBusy());
    const bool playlistActionsAvailable = canNewPlaylist();
    if (m_playlistActionsAvailable != playlistActionsAvailable) {
        m_playlistActionsAvailable = playlistActionsAvailable;
        updateActions();
        emit changed();
    }
    if (switched)
        emit deviceChanged();
    const bool syncing = !m_library && device && device->syncing();
    if (m_syncing != syncing) {
        m_syncing = syncing;
        if (hasRows())
            emit dataChanged(index(0), index(rowCount() - 1), {RowInfo});
    }
    emit undoMessageChanged();
}

void BrowserModel::updateActions() {
    m_save.revalidate();
    if (hasRows())
        emit dataChanged(index(0), index(rowCount() - 1), {Actions});
}

RowActions BrowserModel::describe(const Item &row) const {
    // The draft can explain why there are no eligible destinations.
    auto result = describeRow(row, library(), ready(), m_browser.hasTarget(), true);
    if (!library() && row.kind == u"playlist"_s && row.state != u"will-be-removed"_s) {
        const bool enabled = canNewPlaylist() && m_browser.rowsCurrent();
        result.edit = {true, enabled};
        result.remove = {row.remove, row.remove && enabled};
    }
    return result;
}

bool BrowserModel::canNewPlaylist() const {
    return !library() && ready() && m_device && m_device->ready() &&
           !m_device->stagingPath().isEmpty() && !m_device->stagingBusy();
}

bool BrowserModel::canAddToPlaylist(const Item &row) const {
    return canNewPlaylist() && isMedia(row) && row.available && row.state != u"will-be-removed"_s;
}

bool BrowserModel::fixingView() const {
    return m_session.fixing(viewFix());
}

bool BrowserModel::fixingAll() const {
    return m_session.fixing(allFix());
}

QString BrowserModel::fixName(const QString &scope, const QString &item) const {
    const auto target = library() ? u"library"_s : m_device ? m_device->objectPath() : QString();
    return QStringList{target, scope, item}.join(u'\n');
}

void BrowserModel::beginPlaylist(const QString &id, const QString &add) {
    if (canNewPlaylist())
        m_playlist.begin(m_device->objectPath(), m_session.generation(), m_device->name(),
                         m_device->stagingPath(), id, add);
}

void BrowserModel::newPlaylist() {
    beginPlaylist({});
}

QString BrowserModel::readError() const {
    return Browser::readError(m_browser.state());
}

QString BrowserModel::undoMessage() const {
    if (library())
        return m_libraryUndo.message();
    return m_device && !m_undo.token(library(), m_device->undoToken()).isEmpty()
               ? m_device->undoText()
               : QString();
}

void BrowserModel::setPreview(PreviewPlayer *preview) {
    if (m_preview == preview)
        return;
    if (m_preview) {
        disconnect(m_preview, nullptr, this, nullptr);
        disconnect(&m_preview->session(), nullptr, this, nullptr);
        m_preview->session().contextHidden(m_previewContext);
    }
    m_preview = preview;
    if (preview) {
        connect(&preview->session(), &PreviewSession::mediaChanged, this,
                &BrowserModel::previewChanged);
        connect(&preview->session(), &PreviewSession::advanced, this, [this](int index) {
            if (previewIndex() == index)
                emit revealPreview(index);
        });
        connect(preview, &QObject::destroyed, this, [this] {
            emit previewChanged();
            emit previewPlayerChanged();
        });
    }
    syncPreviewContext();
    emit previewPlayerChanged();
    emit previewChanged();
}

void BrowserModel::setPreviewVisible(bool visible) {
    if (m_previewVisible == visible)
        return;
    m_previewVisible = visible;
    syncPreviewContext();
    emit previewVisibilityChanged();
}

QString BrowserModel::previewContextKey() const {
    if (!m_preview || !m_previewVisible || !ready())
        return {};
    // Include the browser epoch (groups, daemon and device changes) and list instance.
    const auto source = library() ? u"library"_s : (device() ? device()->guid() : QString());
    return u"%1/%2/%3/%4"_s.arg(source, view(), m_previewScope.toString()).arg(m_browser.context());
}

void BrowserModel::syncPreviewContext(bool rowsReplaced) {
    const auto key = previewContextKey();
    if (key != m_previewContext) {
        const auto previous = std::exchange(m_previewContext, key);
        if (m_preview)
            m_preview->session().contextHidden(previous);
    } else if (rowsReplaced && m_preview && m_preview->session().ownsContext(key)) {
        m_preview->session().updateQueue(key, previewEntries());
    }
}

QList<PreviewEntry> BrowserModel::previewEntries() const {
    QList<PreviewEntry> entries;
    entries.reserve(rowCount());
    for (const auto &row : m_browser.rows()) {
        entries.append(PreviewEntry{.id = row.id,
                                    .path = row.previewPath,
                                    .title = row.title,
                                    .artist = row.subtitle,
                                    .album = row.album,
                                    .artUrl = QUrl(row.image),
                                    .durationMs = qint64(row.durationMs),
                                    .resolution = row.videoResolution,
                                    .sizeText = row.sizeText,
                                    .badge = row.needsInfoLabel,
                                    .video = row.video,
                                    .playable = row.canPreview && row.available});
    }
    return entries;
}

int BrowserModel::previewIndex() const {
    if (!m_preview || !m_preview->session().ownsContext(m_previewContext))
        return -1;
    return m_preview->session().currentIndex();
}

const Item *BrowserModel::previewRow() const {
    const auto index = previewIndex();
    return index < 0 ? nullptr
                     : indexedRow(m_browser.rows(), index, m_preview->session().currentId());
}

bool BrowserModel::audioPreviewActive() const {
    return previewIndex() >= 0 && !m_preview->session().isVideo();
}

bool BrowserModel::videoPreviewActive() const {
    return previewIndex() >= 0 && m_preview->session().isVideo();
}

QString BrowserModel::previewBadgeDetails() const {
    const auto *row = previewRow();
    return row ? row->needsInfoReason : QString();
}

QString BrowserModel::previewActionText() const {
    if (!m_device || !m_device->ready())
        return {};
    const auto *row = previewRow();
    if (!row)
        return {};
    return library() ? (row->add ? m_device->addText() : QString()) : row->editLabel;
}

void BrowserModel::requestPreview(int index, const QString &id) {
    if (m_previewContext.isEmpty() || !m_preview)
        return;
    const auto *row = indexedRow(m_browser.rows(), index, id);
    if (!row || !row->canPreview || !row->available || row->previewPath.isEmpty())
        return;
    auto &session = m_preview->session();
    if (previewIndex() == index && session.currentId() == id &&
        session.source() == row->previewPath) {
        session.togglePlayPause();
    } else {
        session.playFrom(m_previewContext, previewEntries(), index);
    }
}

bool BrowserModel::toggleAudioPreview() {
    if (!audioPreviewActive())
        return false;
    m_preview->togglePlayPause();
    return true;
}

void BrowserModel::closeVideoPreview() {
    if (videoPreviewActive())
        m_preview->stop();
}

void BrowserModel::activatePreviewAction() {
    if (!videoPreviewActive() || previewActionText().isEmpty())
        return;
    const auto index = previewIndex();
    const auto id = m_preview->session().currentId();
    const auto context = m_previewContext;
    const auto action = library() ? Add : Edit;
    m_preview->stop();
    if (context == m_previewContext)
        act(action, index, id);
}

void BrowserModel::selectView(const QString &view) {
    m_browser.selectView(view);
}

void BrowserModel::selectTab(const QString &view) {
    m_browser.selectTab(view);
}

QString BrowserModel::libraryPath(const QString &path) const {
    if (!library() || path.isEmpty())
        return {};
    QList<IPut::Client::LibraryFolderName> folders;
    if (m_folderSource) {
        for (const auto &row : m_folderSource->browser().rows()) {
            if (row.kind == u"folder"_s && !row.id.isEmpty())
                folders.append({row.id, row.title});
        }
    }
    return IPut::Client::libraryRelativePath(path, folders, QDir::homePath());
}

void BrowserModel::refreshLibraryPaths() {
    if (library() && rowCount() > 0)
        emit dataChanged(index(0), index(rowCount() - 1), {RowInfo});
}

void BrowserModel::setFolderSource(BrowserModel *model) {
    if (model == this || m_folderSource == model)
        return;
    if (m_folderSource) {
        disconnect(m_folderSource, &BrowserModel::changed, this,
                   &BrowserModel::folderChoicesChanged);
        disconnect(m_folderSource, &BrowserModel::changed, this,
                   &BrowserModel::refreshLibraryPaths);
        disconnect(m_folderDestroyed);
    }
    m_folderSource = model;
    if (model) {
        connect(model, &BrowserModel::changed, this, &BrowserModel::folderChoicesChanged);
        connect(model, &BrowserModel::changed, this, &BrowserModel::refreshLibraryPaths);
        m_folderDestroyed = connect(model, &QObject::destroyed, this, [this] {
            emit folderSourceChanged();
            emit folderChoicesChanged();
        });
    }
    emit folderSourceChanged();
    emit folderChoicesChanged();
}

void BrowserModel::selectContentType(const QString &type) {
    m_browser.selectContentType(type, m_folderSource ? &m_folderSource->browser() : nullptr);
}

void BrowserModel::selectViewChoice(const QString &view) {
    m_browser.selectViewChoice(view);
}

void BrowserModel::selectFolder(const QString &id) {
    m_browser.selectFolder(id, m_folderSource ? &m_folderSource->browser() : nullptr);
}

QVariantList BrowserModel::contentTypes() const {
    QVariantList result;
    for (const auto &type : ContentTypeRegistry::all())
        result.append(
            QVariantMap{{u"id"_s, type.id}, {u"title"_s, type.title}, {u"icon"_s, type.icon}});
    return result;
}

QVariantList BrowserModel::viewChoices() const {
    QVariantList result;
    for (const auto &view : m_browser.viewChoices())
        result.append(
            QVariantMap{{u"id"_s, view.key}, {u"label"_s, view.label}, {u"icon"_s, view.detail}});
    return result;
}

QVariantList BrowserModel::sortChoices() const {
    QVariantList result;
    for (const auto &choice : m_browser.sortChoices())
        result.append(QVariantMap{
            {u"id"_s, choice.key}, {u"label"_s, choice.label}, {u"icon"_s, choice.detail}});
    return result;
}

int BrowserModel::sortChoiceIndex() const {
    const auto choices = m_browser.sortChoices();
    for (qsizetype i = 0; i < choices.size(); ++i)
        if (choices.at(i).key == m_browser.sort())
            return int(i);
    return -1;
}

void BrowserModel::pickSortChoice(int index) {
    const auto choices = m_browser.sortChoices();
    if (canSort() && index >= 0 && index < choices.size())
        m_session.setListSort(library(), choices.at(index).key);
}

QVariantList BrowserModel::folderChoices() const {
    return presentFolderChoices(
        m_browser.folderChoices(m_folderSource ? &m_folderSource->browser() : nullptr));
}

QVariantList BrowserModel::openFolderChoices() const {
    return presentFolderChoices(
        m_browser.folderChoices(m_folderSource ? &m_folderSource->browser() : nullptr, true));
}

bool BrowserModel::canOpenInFileManager() const {
    if (!m_browser.directoryScope().isEmpty())
        return true;
    if (!m_folderSource || !m_folderSource->ready())
        return false;
    return folderScope().isEmpty()
               ? m_folderSource->hasRows()
               : !m_browser.folderToOpen({}, &m_folderSource->browser()).isEmpty();
}

QString BrowserModel::viewTitle() const {
    return choiceLabel(ChoiceKind::MediaView, view());
}

int BrowserModel::scopeChoiceIndex() const {
    const auto choices =
        m_browser.folderChoices(m_folderSource ? &m_folderSource->browser() : nullptr);
    const auto match = std::find_if(choices.begin(), choices.end(), [this](const auto &choice) {
        return choice.id == folderScope();
    });
    return match == choices.end() ? -1 : int(match - choices.begin());
}

int BrowserModel::viewChoiceIndex() const {
    const auto choices = m_browser.viewChoices();
    const auto match = std::find_if(choices.begin(), choices.end(),
                                    [this](const auto &choice) { return choice.key == view(); });
    return match == choices.end() ? -1 : int(match - choices.begin());
}

QVariantList BrowserModel::path() const {
    QVariantList path;
    for (const auto &location : m_browser.path())
        path.append(QVariantMap{
            {u"kind"_s, location.kind}, {u"id"_s, location.id}, {u"title"_s, location.title}});
    return path;
}

void BrowserModel::reload() {
    m_browser.reload();
}

void BrowserModel::back() {
    m_browser.back();
}

void BrowserModel::navigateTo(int index) {
    m_browser.navigateTo(index);
}

void BrowserModel::showFolder(const QString &id) {
    const auto path =
        m_browser.folderToShow(id, m_folderSource ? &m_folderSource->browser() : nullptr);
    if (!path.isEmpty())
        m_reveal.showFolder(path);
}

void BrowserModel::showItem(int index, const QString &id) {
    const auto path = m_browser.itemToShow(index, id);
    if (!path.isEmpty())
        m_reveal.showItem(path);
}

BrowserModel::Action BrowserModel::keyboardAction(int index, const QString &id,
                                                  bool revealed) const {
    const auto *row = indexedRow(m_browser.rows(), index, id);
    return row ? Action(IPut::Client::keyboardAction(describe(*row), revealed)) : None;
}

void BrowserModel::act(Action action, int index, const QString &id) {
    const auto *row = indexedRow(m_browser.rows(), index, id);
    if (!row)
        return;
    if (action == Open) {
        if (row->kind == u"folder"_s)
            m_browser.openFolder(index, id, m_browser);
        else if (row->kind == u"directory"_s)
            m_browser.openDirectory(index, id);
        else
            m_browser.openGroup(index, id);
        return;
    }
    if (action == CleanUp && m_session.fixing(rowFix(*row)))
        return;
    if (action == Edit) {
        if (!library() && row->kind == u"playlist"_s && describe(*row).edit.enabled)
            beginPlaylist(id);
        else
            m_edit.begin(index, id);
        return;
    }
    if (action == AddToPlaylist) {
        if (canAddToPlaylist(*row))
            beginPlaylist({}, id);
        return;
    }
    if (action == Save) {
        m_save.begin(index, id);
        return;
    }
    if (action == Trash) {
        if (!m_trashSelection) {
            m_trashSelection =
                LibraryTrashSelection::fromRow(*row, describe(*row), m_browser.context());
            if (m_trashSelection)
                emit trashPathChanged();
        }
        return;
    }
    if (library() && action != Add) {
        const auto intent = rowIntent(RowAction(action), *row, describe(*row));
        if (!intent)
            return;
        auto &connection = m_session.connection();
        if (action == Remove) {
            if (intent->scope == u"folder"_s)
                m_session.removeFolder(intent->ids.first());
            else
                m_session.watchIntent(connection.removeLibraryItems(intent->ids),
                                      u"Remove from library"_s);
        } else if (action == CleanUp)
            m_session.watchIntent(connection.fixLibraryMetadata(intent->scope, intent->ids),
                                  u"Fix Metadata"_s, {}, rowFix(*row));
        return;
    }
    if (!m_device)
        return;
    if (action == Remove && row->kind == u"playlist"_s && describe(*row).remove.enabled) {
        m_device->unstage({row->id});
        return;
    }
    const auto intent = rowIntent(RowAction(action), *row, describe(*row));
    if (!intent)
        return;
    switch (action) {
    case Add:
        m_device->stage(intent->ids);
        break;
    case Remove:
        m_device->unstage(intent->ids);
        break;
    case Undo:
        m_device->undo(intent->token, intent->label);
        break;
    case CleanUp:
        m_device->cleanUp(intent->scope, intent->ids, intent->label, rowFix(*row));
        break;
    default:
        break;
    }
}

void BrowserModel::cancelTrash() {
    if (m_trashSelection) {
        m_trashSelection.reset();
        emit trashPathChanged();
    }
}

void BrowserModel::confirmTrash() {
    if (!m_trashSelection)
        return;
    const auto selection = *m_trashSelection;
    cancelTrash();
    const auto &rows = m_browser.rows();
    const auto row = std::find_if(rows.begin(), rows.end(),
                                  [&](const auto &entry) { return entry.id == selection.id; });
    if (row == rows.end() || !selection.matches(*row, describe(*row), m_browser.context())) {
        m_session.notify(u"Move to Trash"_s, u"The selected Library file changed."_s);
        return;
    }
    const auto request =
        m_session.connection().trashLibraryItemChecked(selection.id, selection.path);
    m_libraryUndo.trashStarted(
        request, row->title.isEmpty() ? QFileInfo(selection.path).completeBaseName() : row->title);
    m_session.watchIntent(request, u"Move to Trash"_s);
}

void BrowserModel::undo() {
    if (library()) {
        if (!m_libraryUndo.token().isEmpty()) {
            const auto request = m_session.connection().undoLibraryTrash(m_libraryUndo.token());
            m_libraryUndo.undoStarted(request);
            m_session.watchIntent(request, u"Undo Trash"_s);
        }
        return;
    }
    if (!m_device)
        return;
    if (auto intent = m_undo.intent(library(), ready(), m_device->undoToken()))
        m_device->undo(intent->token, intent->label);
}

void BrowserModel::dismissUndo() {
    if (library()) {
        m_libraryUndoTimeout.stop();
        m_libraryUndo.dismiss();
        emit undoMessageChanged();
        return;
    }
    if (m_device) {
        m_undo.dismiss(library(), m_device->undoToken());
        emit undoMessageChanged();
    }
}

void BrowserModel::setUndoPaused(bool paused) {
    if (m_undoPaused == paused)
        return;
    m_undoPaused = paused;
    if (paused && m_libraryUndoTimeout.isActive()) {
        m_undoRemaining = m_libraryUndoTimeout.remainingTime();
        m_libraryUndoTimeout.stop();
    } else if (!paused && !m_libraryUndo.token().isEmpty()) {
        m_libraryUndoTimeout.start(m_undoRemaining);
    }
    emit undoMessageChanged();
}

void BrowserModel::cleanUpAll() {
    if (fixingAll())
        return;
    if (library()) {
        if (canFixLibraryAll())
            m_session.watchIntent(m_session.connection().fixLibraryMetadata(u"all"_s, {}),
                                  u"Fix All Metadata"_s, {}, allFix());
        return;
    }
    if (!m_device)
        return;
    if (auto intent = cleanupIntent(m_device->canCleanUp(), m_device->fixAllLabel()))
        m_device->cleanUp(intent->scope, intent->ids, intent->label, allFix());
}

void BrowserModel::cleanUpCategory() {
    if (fixingView())
        return;
    if (library()) {
        if (canFixLibraryView())
            m_session.watchIntent(m_session.connection().fixLibraryMetadata(
                                      u"view"_s, {}, m_browser.libraryFixContext()),
                                  u"Fix Metadata"_s, {}, viewFix());
        return;
    }
    if (!m_device)
        return;
    if (auto intent = cleanupIntent(m_device->canCleanUp(), categoryCleanUpLabel(), view()))
        m_device->cleanUp(intent->scope, intent->ids, intent->label, viewFix());
}

void BrowserModel::refreshLibraryFixCounts() {
    const auto context = m_browser.libraryFixContext();
    m_countsRequest =
        ready() && !context.isEmpty() ? m_session.connection().getLibraryFixCounts(context) : 0;
    if (m_countsRequest || m_fixView || m_fixAll) {
        m_fixView = m_fixAll = 0;
        emit libraryFixCountsChanged();
    }
}

void BrowserModel::submitLibraryEdit(const QString &id, const QVariantMap &fields,
                                     const QString &label) {
    if (library() && ready())
        m_session.watchIntent(m_session.connection().editLibraryItem(id, fields), label);
}

bool BrowserModel::isFolderSource() const {
    return library() && view() == u"folders"_s;
}

void BrowserModel::addFolder(const QString &path, const QString &kind) {
    if (isFolderSource() && ready() && choiceIndex(ChoiceKind::Folder, kind) >= 0)
        m_session.addFolder(path, kind);
}

void BrowserModel::removeFolder(const QString &path) {
    if (containsFolder(m_browser.rows(), path))
        m_session.removeFolder(path);
}

void BrowserModel::changeVideoKind(const QString &path, const QString &kind) {
    if (choiceIndex(ChoiceKind::Folder, kind) >= 0 && containsFolder(m_browser.rows(), path))
        m_session.changeFolderKind(path, kind);
}
