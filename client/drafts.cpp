// SPDX-License-Identifier: GPL-3.0-or-later
#include "drafts.h"

#include "row-actions.h"

#include <QDir>
#include <algorithm>

using namespace Qt::StringLiterals;

namespace IPut::Client {
namespace {

template <typename Eligible>
const Item *findDraftRow(const Browser &browser, quint64 context, const QString &id,
                         Eligible eligible) {
    if (browser.context() != context || (!browser.library() && !browser.hasTarget()))
        return nullptr;
    const auto &rows = browser.rows();
    const auto found = std::find_if(rows.cbegin(), rows.cend(),
                                    [&](const Item &row) { return row.id == id && eligible(row); });
    return found == rows.cend() ? nullptr : &*found;
}

int editableTrackNumber(qint64 value) {
    return int(std::clamp<qint64>(value, 0, EditDraft::MaxTrack));
}

} // namespace

bool EditDraft::begin(const Browser &browser, qsizetype index, const QString &id) {
    const auto *row = indexedRow(browser.rows(), index, id);
    if (!row || !describeRow(*row, browser.library(), browser.ready(), browser.hasTarget(), false)
                     .edit.enabled)
        return false;
    m_context = browser.context();
    m_library = browser.library();
    m_initial = *row;
    m_title = row->title;
    m_artist = row->artist;
    m_album = row->album;
    m_track = editableTrackNumber(row->trackNumber);
    m_coverPath.clear();
    return true;
}

const Item &EditDraft::initial() const {
    static const Item empty;
    return m_initial ? *m_initial : empty;
}

const Item *EditDraft::liveRow(const Browser &browser) const {
    if (!active())
        return nullptr;
    return findDraftRow(browser, m_context, m_initial->id, [this](const Item &row) {
        return row.canEdit && row.showTrackNumber == m_initial->showTrackNumber;
    });
}

bool EditDraft::validate(const Browser &browser) {
    if (!liveRow(browser))
        clear();
    return active();
}

void EditDraft::clear() {
    m_initial.reset();
    m_title.clear();
    m_artist.clear();
    m_album.clear();
    m_track = 0;
    m_coverPath.clear();
}

QUrl EditDraft::currentCover() const {
    return QUrl(initial().image);
}

QUrl EditDraft::cover() const {
    return m_coverPath.isEmpty() ? currentCover() : QUrl::fromLocalFile(m_coverPath);
}

QString EditDraft::coverName() const {
    return m_coverPath.isEmpty()
               ? (currentCover().isEmpty() ? initial().emptyCoverLabel : QString())
               : cover().fileName();
}

void EditDraft::setTitle(const QString &value) {
    if (active())
        m_title = value;
}

void EditDraft::setArtist(const QString &value) {
    if (active())
        m_artist = value;
}

void EditDraft::setAlbum(const QString &value) {
    if (active() && initial().showTrackNumber)
        m_album = value;
}

void EditDraft::setTrackNumber(qint64 value) {
    if (active() && initial().showTrackNumber)
        m_track = editableTrackNumber(value);
}

void EditDraft::chooseCover(const QString &path) {
    if (!active())
        return;
    const auto current = currentCover().toLocalFile();
    if (!path.isEmpty() && !QDir::isAbsolutePath(path))
        return;
    m_coverPath =
        !current.isEmpty() && QDir::cleanPath(current) == QDir::cleanPath(path) ? QString() : path;
}

QVariantMap EditDraft::changes() const {
    if (!active())
        return {};
    QVariantMap fields;
    if (m_title != initial().title)
        fields.insert(u"title"_s, m_title);
    if (m_artist != initial().artist) {
        if (m_library)
            fields.insert(u"artist"_s, m_artist.isEmpty() ? QStringList{} : QStringList{m_artist});
        else
            fields.insert(u"artist"_s, m_artist);
    }
    if (initial().showTrackNumber) {
        if (m_album != initial().album)
            fields.insert(u"album"_s, m_album);
        if (m_track != editableTrackNumber(initial().trackNumber))
            fields.insert(u"trackNumber"_s, uint(m_track)); // Zero clears the tag.
    }
    if (!m_coverPath.isEmpty())
        fields.insert(u"coverPath"_s, m_coverPath);
    return fields;
}

std::optional<EditSubmission> EditDraft::submit(const Browser &browser) {
    if (!validate(browser))
        return std::nullopt;
    auto fields = changes();
    if (fields.isEmpty())
        return std::nullopt;
    EditSubmission result{initial().id, std::move(fields), initial().editDialogTitle};
    clear();
    return result;
}

bool SaveDraft::begin(const Browser &browser, qsizetype index, const QString &id) {
    const auto *row = indexedRow(browser.rows(), index, id);
    if (!row || !describeRow(*row, browser.library(), browser.ready(), browser.hasTarget(), true)
                     .save.enabled)
        return false;
    m_context = browser.context();
    m_id = id;
    return true;
}

const Item *SaveDraft::liveRow(const Browser &browser) const {
    return active()
               ? findDraftRow(browser, m_context, m_id, [](const Item &row) { return row.save; })
               : nullptr;
}

bool SaveDraft::validate(const Browser &browser) {
    if (!liveRow(browser))
        clear();
    return active();
}

QList<Item> SaveDraft::destinations(const Browser &browser, const QList<Item> &folders) const {
    QList<Item> result;
    if (const auto *row = liveRow(browser)) {
        const auto kind = row->video ? u"music-videos"_s : u"music"_s;
        for (const auto &folder : folders) {
            if (folder.available && (folder.folderKind == kind || folder.folderKind == u"all"_s))
                result.append(folder);
        }
    }
    return result;
}

QString SaveDraft::noDestinationText(const Browser &browser) const {
    const auto *row = liveRow(browser);
    return row ? u"No Library folder accepts this %1. Add one in Settings."_s.arg(
                     row->video ? u"music video"_s : u"song"_s)
               : QString{};
}

std::optional<SaveSubmission> SaveDraft::submit(const Browser &browser, const QList<Item> &folders,
                                                qsizetype index, const QString &id) {
    if (!validate(browser))
        return std::nullopt;
    const auto choices = destinations(browser, folders);
    const auto *folder = indexedRow(choices, index, id);
    if (!folder)
        return std::nullopt;
    SaveSubmission result{m_id, folder->id};
    clear();
    return result;
}

} // namespace IPut::Client
