// SPDX-License-Identifier: GPL-3.0-or-later
#include "chooser-bridge.h"
#include "app-session.h"

#include <QTimer>
#include <utility>

using IPut::Client::choiceIndex;
using IPut::Client::ChoiceKind;
using IPut::Client::defaultFolderKind;
using namespace Qt::StringLiterals;
using iput::app::PortalChooser;

ChooserBridge::ChooserBridge(AppSession &session, QDBusConnection bus)
    : m_session(session), m_portal(std::move(bus)) {
    connect(&m_portal, &PortalChooser::folderChosen, this,
            [this](int id, const QString &path) { complete(id, path); });
    connect(&m_portal, &PortalChooser::imageChosen, this,
            [this](int id, const QString &path) { complete(id, path); });
    connect(&m_portal, &PortalChooser::failed, this,
            [this](int id, const QString &error) { complete(id, {}, error); });
    connect(&m_portal, &PortalChooser::cancelled, this, [this](int id) { complete(id); });
}

bool ChooserBridge::pending(const ChooserControl &control) const {
    return busy() && m_request.control == &control;
}

void ChooserBridge::start(ChooserControl &control) {
    if (!control.canChoose())
        return;
    const bool folder = control.folders();
    const auto title = folder ? u"Add folder..."_s : control.draft()->chooseCoverLabel();
    const int id = folder ? m_portal.chooseFolder(title) : m_portal.chooseImage(title);
    if (id == 0)
        return;
    m_request = {id, m_session.generation(), &control, control.folderKind(),
                 folder            ? u"Add library folder"_s
                 : title.isEmpty() ? u"Choose cover image"_s
                                   : title};
    emit busyChanged();
}

void ChooserBridge::cancel(const ChooserControl &control) {
    if (pending(control))
        m_portal.cancel(m_request.id);
}

void ChooserBridge::revalidate(const ChooserControl &control) {
    if (pending(control) && (!control.ready() || m_request.generation != m_session.generation()))
        cancel(control);
}

void ChooserBridge::complete(int id, const QString &path, const QString &error) {
    if (!busy() || id != m_request.id)
        return;
    const auto request = m_request;
    if (const auto &control = request.control;
        control && control->ready() && request.generation == m_session.generation()) {
        if (!error.isEmpty()) {
            m_session.notify(request.label, error);
        } else if (!path.isEmpty()) {
            if (auto *folders = control->folders())
                folders->addFolder(path, request.kind);
            else if (auto *draft = control->draft())
                draft->chooseCover(path);
        }
    }
    m_request = {};
    emit busyChanged();
    // Deliver the selection while its initiating page is still in place.
    QTimer::singleShot(0, this, &ChooserBridge::resumeDeviceRequest);
}

void ChooserBridge::requestDevice(const QString &guid) {
    if (busy()) {
        m_deferredGuid = guid;
        return;
    }
    m_deferredGuid.clear();
    emit deviceRequested(guid);
}

void ChooserBridge::resumeDeviceRequest() {
    if (!busy() && !m_deferredGuid.isEmpty())
        requestDevice(QString(m_deferredGuid));
}

ChooserControl::ChooserControl(QObject *parent)
    : QObject(parent), m_session(AppSession::current()), m_bridge(*m_session.chooser()),
      m_folderKind(defaultFolderKind()) {
    connect(&m_session, &AppSession::changed, this, &ChooserControl::revalidate);
    connect(&m_session, &AppSession::generationChanged, this, &ChooserControl::revalidate);
    connect(&m_bridge, &ChooserBridge::busyChanged, this, &ChooserControl::changed);
}

ChooserControl::~ChooserControl() {
    disconnect(&m_bridge, nullptr, this, nullptr);
    cancel();
}

void ChooserControl::setFolders(BrowserModel *folders) {
    if (m_folders == folders)
        return;
    cancel();
    if (m_folders)
        disconnect(m_folders, nullptr, this, nullptr);
    m_folders = folders;
    if (folders) {
        connect(folders, &BrowserModel::changed, this, &ChooserControl::revalidate);
        connect(folders, &QObject::destroyed, this, &ChooserControl::revalidate);
    }
    revalidate();
}

void ChooserControl::setDraft(EditDraft *draft) {
    if (m_draft == draft)
        return;
    cancel();
    if (m_draft)
        disconnect(m_draft, nullptr, this, nullptr);
    m_draft = draft;
    if (draft) {
        connect(draft, &EditDraft::activeChanged, this, &ChooserControl::revalidate);
        connect(draft, &EditDraft::changed, this, &ChooserControl::revalidate);
        connect(draft, &QObject::destroyed, this, &ChooserControl::revalidate);
    }
    revalidate();
}

void ChooserControl::setShown(bool shown) {
    if (m_shown == shown)
        return;
    m_shown = shown;
    revalidate();
}

bool ChooserControl::pending() const {
    return m_bridge.pending(*this);
}

bool ChooserControl::ready() const {
    if (!m_shown || !m_session.available() || bool(m_folders) == bool(m_draft))
        return false;
    return m_folders ? m_folders->isFolderSource() && m_folders->ready() : m_draft->active();
}

bool ChooserControl::canChoose() const {
    return ready() && !m_bridge.busy();
}

void ChooserControl::pickFolderKind(const QString &kind) {
    if (!pending() && choiceIndex(ChoiceKind::Folder, kind) >= 0 && m_folderKind != kind) {
        m_folderKind = kind;
        emit changed();
    }
}

void ChooserControl::choose() {
    m_bridge.start(*this);
}

void ChooserControl::cancel() {
    m_bridge.cancel(*this);
}

void ChooserControl::revalidate() {
    m_bridge.revalidate(*this);
    emit changed();
}
