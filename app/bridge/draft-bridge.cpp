// SPDX-License-Identifier: GPL-3.0-or-later
#include "draft-bridge.h"
#include "browser-model.h"

using namespace Qt::StringLiterals;

EditDraft::EditDraft(BrowserModel &model) : QObject(&model), m_model(model) {}

void EditDraft::begin(int index, const QString &id) {
    const bool wasActive = active();
    if (m_draft.begin(m_model.browser(), index, id))
        update(wasActive);
}

void EditDraft::revalidate() {
    if (active() && !m_draft.validate(m_model.browser()))
        update(true);
}

void EditDraft::setTitle(const QString &title) {
    m_draft.setTitle(title);
    emit changed();
}

void EditDraft::setArtist(const QString &artist) {
    m_draft.setArtist(artist);
    emit changed();
}

void EditDraft::setAlbum(const QString &album) {
    m_draft.setAlbum(album);
    emit changed();
}

void EditDraft::setTrackNumber(int number) {
    m_draft.setTrackNumber(number);
    emit changed();
}

void EditDraft::chooseCover(const QString &path) {
    revalidate();
    if (active()) {
        m_draft.chooseCover(path);
        emit changed();
    }
}

void EditDraft::submit() {
    if (!active())
        return;
    if (const auto submission = m_draft.submit(m_model.browser())) {
        if (m_model.library())
            m_model.submitLibraryEdit(submission->id, submission->fields, submission->label);
        else if (m_model.device())
            m_model.device()->editItem(submission->id, submission->fields, submission->label);
    }
    update(true);
}

void EditDraft::cancel() {
    if (active()) {
        m_draft.clear();
        update(true);
    }
}

void EditDraft::update(bool wasActive) {
    emit changed();
    if (wasActive != active())
        emit activeChanged();
}

SaveDraft::SaveDraft(BrowserModel &model) : QObject(&model), m_model(model) {}

QVariantList SaveDraft::destinations() const {
    QVariantList rows;
    for (const auto &folder : m_draft.destinations(m_model.browser(), m_model.destinationRows()))
        rows.append(QVariantMap{{u"id"_s, folder.id}, {u"title"_s, folder.title}});
    return rows;
}

QString SaveDraft::noDestinationText() const {
    return m_draft.noDestinationText(m_model.browser());
}

void SaveDraft::begin(int index, const QString &id) {
    const bool wasActive = active();
    if (!m_draft.begin(m_model.browser(), index, id))
        return;
    emit changed();
    if (!wasActive)
        emit activeChanged();
}

void SaveDraft::revalidate() {
    if (!active())
        return;
    const bool stillActive = m_draft.validate(m_model.browser());
    emit changed();
    if (!stillActive)
        emit activeChanged();
}

void SaveDraft::submit(int index, const QString &id) {
    if (!active())
        return;
    const auto submission = m_draft.submit(m_model.browser(), m_model.destinationRows(), index, id);
    if (submission && m_model.device())
        m_model.device()->saveToLibrary(submission->id, submission->folder);
    if (!active()) {
        emit changed();
        emit activeChanged();
    }
}

void SaveDraft::cancel() {
    if (active()) {
        m_draft.clear();
        emit changed();
        emit activeChanged();
    }
}
