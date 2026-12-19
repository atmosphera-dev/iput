// SPDX-License-Identifier: GPL-3.0-or-later
#include "browser-model.h"
#include "app-session.h"

using namespace IPut::Client;
using namespace Qt::StringLiterals;

namespace {
enum RowRole { RowInfo = Qt::UserRole + 1, Actions };
}

BrowserModel::BrowserModel(QObject *parent)
    : QAbstractListModel(parent), m_session(AppSession::current()),
      m_browser(m_session.connection()), m_edit(*this), m_save(*this) {
    connect(&m_session, &AppSession::changed, this, &BrowserModel::syncDevice);
    connect(&m_session, &AppSession::generationChanged, this, &BrowserModel::syncDevice);
    connect(&m_session, &AppSession::listsInvalidated, &m_browser, &Browser::invalidateLists);
    connect(&m_session, &AppSession::foldersInvalidated, &m_browser, &Browser::invalidateFolders);
    connect(&m_browser, &Browser::rowsAboutToChange, this, &BrowserModel::beginResetModel);
    connect(&m_browser, &Browser::rowsChanged, this, [this] {
        m_previewRows.reset();
        endResetModel();
        emit rowsReplaced();
    });
    connect(&m_browser, &Browser::changed, this, [this] {
        m_edit.revalidate();
        m_save.revalidate();
        emit changed();
    });
    connect(&m_browser, &Browser::undoContextChanged, this, [this] { m_undo.reset(); });
    syncDevice();
}

int BrowserModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : int(m_browser.rows().size());
}

QHash<int, QByteArray> BrowserModel::roleNames() const {
    return {{RowInfo, "rowInfo"}, {Actions, "rowActions"}};
}

QVariant BrowserModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount())
        return {};
    const auto &row = m_browser.rows().at(index.row());
    if (role == RowInfo)
        return QVariant::fromValue(BrowserRow(row));
    if (role == Actions)
        return QVariant::fromValue(BrowserActions(describe(row)));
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
    if (switched)
        emit deviceChanged();
    emit undoMessageChanged();
}

void BrowserModel::updateActions() {
    m_save.revalidate();
    if (hasRows())
        emit dataChanged(index(0), index(rowCount() - 1), {Actions});
}

RowActions BrowserModel::describe(const Item &row) const {
    return describeRow(row, library(), ready(), m_browser.hasTarget(),
                       hasAvailableFolder(destinationRows()));
}

QString BrowserModel::readError() const {
    return m_browser.state() == Browser::State::Failed ? u"Could not load this list."_s : QString();
}

QString BrowserModel::undoMessage() const {
    return m_device && !m_undo.token(library(), m_device->undoToken()).isEmpty()
               ? m_device->undoText()
               : QString();
}

QVariantList BrowserModel::previewRows() const {
    // Only the existing QML preview uses a sequence. The views consume model roles.
    if (m_previewRows)
        return *m_previewRows;
    QVariantList rows;
    rows.reserve(rowCount());
    for (const auto &row : m_browser.rows()) {
#define ROLE(name) {QStringLiteral(#name), QVariant::fromValue(row.name)}
        rows.append(QVariantMap{ROLE(id), ROLE(kind), ROLE(title), ROLE(subtitle), ROLE(image),
                                ROLE(canPreview), ROLE(previewPath), ROLE(videoResolution),
                                ROLE(durationMs), ROLE(sizeText), ROLE(needsInfoLabel),
                                ROLE(needsInfoReason), ROLE(available), ROLE(add),
                                ROLE(editLabel)});
#undef ROLE
    }
    m_previewRows = std::move(rows);
    return *m_previewRows;
}

void BrowserModel::selectView(const QString &view) {
    m_browser.selectView(view);
}

void BrowserModel::reload() {
    m_browser.reload();
}

void BrowserModel::back() {
    m_browser.back();
}

bool BrowserModel::canOpenFolder(const BrowserRow &row) const {
    return m_browser.canOpenFolder(row.m_row);
}

void BrowserModel::openFolder(int index, const QString &id, BrowserModel *source) {
    if (source)
        m_browser.openGroup(index, id, source->browser());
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
        m_browser.openGroup(index, id, m_browser);
        return;
    }
    if (action == Edit) {
        m_edit.begin(index, id);
        return;
    }
    if (action == Save) {
        m_save.begin(index, id);
        return;
    }
    if (!m_device)
        return;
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
        m_device->cleanUp(intent->scope, intent->ids, intent->label);
        break;
    default:
        break;
    }
}

void BrowserModel::previewAction(int index, const QString &id) {
    act(library() ? Add : Edit, index, id);
}

void BrowserModel::undo() {
    if (!m_device)
        return;
    if (auto intent = m_undo.intent(library(), ready(), m_device->undoToken()))
        m_device->undo(intent->token, intent->label);
}

void BrowserModel::dismissUndo() {
    if (m_device) {
        m_undo.dismiss(library(), m_device->undoToken());
        emit undoMessageChanged();
    }
}

void BrowserModel::cleanUpAll() {
    if (!m_device)
        return;
    if (auto intent = cleanupIntent(m_device->canCleanUp(), m_device->fixAllLabel()))
        m_device->cleanUp(intent->scope, intent->ids, intent->label);
}

void BrowserModel::cleanUpCategory() {
    if (!m_device)
        return;
    if (auto intent = cleanupIntent(m_device->canCleanUp(), categoryCleanUpLabel(), view()))
        m_device->cleanUp(intent->scope, intent->ids, intent->label);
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
