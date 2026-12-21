// SPDX-License-Identifier: GPL-3.0-or-later
#include "row-actions.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace IPut::Client {

QString LibraryUndoRequests::message() const {
    return m_token.isEmpty() ? QString{} : u"%1 deleted"_s.arg(m_title);
}

bool LibraryUndoRequests::complete(quint64 id, const OperationOutcome &outcome) {
    const auto previous = m_token;
    if (const auto request = m_trash.constFind(id); request != m_trash.cend()) {
        if (!outcome.undoToken.isEmpty()) {
            m_token = outcome.undoToken;
            m_title = request.value();
        }
        m_trash.remove(id);
    }
    const auto undo = m_undo.take(id);
    if (!undo.isEmpty() && undo == m_token && outcome.state == u"done"_s &&
        outcome.skippedCount == 0)
        dismiss();
    return previous != m_token;
}

std::optional<LibraryTrashSelection>
LibraryTrashSelection::fromRow(const Item &row, const RowActions &actions, quint64 context) {
    if (!actions.trash.enabled || row.id.isEmpty() || !row.path.startsWith(u'/'))
        return std::nullopt;
    const bool folder = row.kind == u"directory"_s;
    QStringList details;
    if (folder && !row.subtitle.isEmpty())
        details.append(row.subtitle);
    if (!row.sizeText.isEmpty())
        details.append(row.sizeText);
    return LibraryTrashSelection{row.id, row.path, context, folder, details.join(u" \u00b7 "_s)};
}

bool LibraryTrashSelection::matches(const Item &row, const RowActions &actions,
                                    quint64 currentContext) const {
    return actions.trash.enabled && context == currentContext && row.id == id && row.path == path;
}

bool opensGroup(const Item &row) {
    return row.kind == u"album"_s || row.kind == u"artist"_s || row.kind == u"playlist"_s ||
           row.kind == u"folder"_s || row.kind == u"directory"_s;
}

RowActions describeRow(const Item &row, bool library, bool ready, bool target, bool destination) {
    RowActions result;
    result.open = ready && opensGroup(row) &&
                  ((row.kind != u"folder"_s && row.kind != u"directory"_s) || row.available);
    const bool showAdd =
        library && target && row.add && (row.kind != u"directory"_s || !row.stageIds.isEmpty());
    const bool showUndo = !library && row.canUndo;
    const bool showEdit = row.canEdit;
    const bool showSave = !library && row.save;
    const bool showRemove = library ? row.canRemove : row.remove;
    const bool showCleanup = library ? row.canFix : row.canCleanUp;
    const bool needsCleanup = row.kind == u"directory"_s ? row.needsFixCount > 0 : row.needsFix;
    result.add = {showAdd, showAdd && !row.stageIds.isEmpty()};
    result.undo = {showUndo, showUndo && target && !row.undoToken.isEmpty()};
    result.edit = {showEdit, showEdit && (library ? ready : target)};
    result.save = {showSave, showSave && target && destination};
    result.remove = {showRemove, showRemove && (library ? ready : target) &&
                                     row.kind != u"folder"_s &&
                                     (row.root || !opensGroup(row) || !row.memberIds.isEmpty())};
    result.cleanUp = {showCleanup, showCleanup && needsCleanup && (library ? ready : target),
                      showCleanup && !needsCleanup ? u"Nothing to fix"_s : QString{}};
    result.trash = {library && row.canTrash, library && row.canTrash && ready};
    return result;
}

RowAction keyboardAction(const RowActions &actions, bool revealed) {
    if (actions.open)
        return RowAction::Open;
    if (actions.add.enabled)
        return RowAction::Add;
    if (actions.undo.enabled)
        return RowAction::Undo;
    if (revealed && actions.edit.enabled)
        return RowAction::Edit;
    if (revealed && actions.save.enabled)
        return RowAction::Save;
    // As before, the final fallback is a focus target, never a Remove intent.
    if (revealed && actions.remove.visible)
        return RowAction::Remove;
    return RowAction::None;
}

std::optional<RowIntent> rowIntent(RowAction action, const Item &row, const RowActions &actions) {
    switch (action) {
    case RowAction::Add:
        if (actions.add.enabled)
            return RowIntent{.ids = row.stageIds};
        break;
    case RowAction::Remove:
        if (actions.remove.enabled) {
            if (row.kind == u"directory"_s && row.root)
                return RowIntent{.ids = {row.id}, .scope = u"folder"_s};
            // For playlists the daemon supplies the .m3u8 path instead of the member tracks.
            return RowIntent{.ids = opensGroup(row) ? row.memberIds : QStringList{row.id}};
        }
        break;
    case RowAction::Undo:
        if (actions.undo.enabled)
            return RowIntent{.token = row.undoToken, .label = row.undoLabel};
        break;
    case RowAction::Trash:
        if (actions.trash.enabled)
            return RowIntent{.ids = {row.id}};
        break;
    case RowAction::CleanUp:
        if (actions.cleanUp.enabled)
            return RowIntent{.ids = {row.id}, .scope = u"items"_s, .label = row.cleanUpLabel};
        break;
    default:
        break;
    }
    return std::nullopt;
}

std::optional<RowIntent> cleanupIntent(bool allowed, const QString &label, const QString &view) {
    if (!allowed || (!view.isEmpty() && label.isEmpty()))
        return std::nullopt;
    if (view.isEmpty())
        return RowIntent{.scope = u"all"_s, .label = label};
    return RowIntent{.ids = {view}, .scope = u"category"_s, .label = label};
}

bool containsFolder(const QList<Item> &rows, const QString &path) {
    return std::any_of(rows.cbegin(), rows.cend(),
                       [&](const Item &row) { return row.id == path && row.kind == u"folder"_s; });
}

QString UndoBanner::token(bool library, const QString &deviceToken) const {
    return library || deviceToken == m_dismissed ? QString() : deviceToken;
}

std::optional<RowIntent> UndoBanner::intent(bool library, bool ready,
                                            const QString &deviceToken) const {
    const auto current = token(library, deviceToken);
    if (!ready || current.isEmpty())
        return std::nullopt;
    return RowIntent{.token = current, .label = u"Undo removal"_s};
}

void UndoBanner::dismiss(bool library, const QString &deviceToken) {
    m_dismissed = token(library, deviceToken);
}

void UndoBanner::reset() {
    m_dismissed.clear();
}

} // namespace IPut::Client
