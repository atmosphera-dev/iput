// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"

namespace IPut::Client {

enum class RowAction { None, Open, Add, Undo, Edit, Save, Remove, CleanUp, Trash };

struct ActionState {
    bool visible = false;
    bool enabled = false;
    QString reason = {};
};

struct RowActions {
    bool open = false;
    ActionState add, undo, edit, save, remove, cleanUp, trash;
};

struct RowIntent {
    QStringList ids;
    QString token, scope, label;
};

class LibraryUndoRequests {
public:
    const QString &token() const { return m_token; }
    QString message() const;
    void trashStarted(quint64 id, const QString &title) { m_trash.insert(id, title); }
    void undoStarted(quint64 id) { m_undo.insert(id, m_token); }
    bool complete(quint64 id, const OperationOutcome &outcome);
    void dismiss() {
        m_token.clear();
        m_title.clear();
    }

private:
    QString m_token, m_title;
    QHash<quint64, QString> m_trash;
    QHash<quint64, QString> m_undo;
};

struct LibraryTrashSelection {
    QString id, path;
    quint64 context;
    // A folder's confirmation also shows what it holds, e.g. "12 songs, 1 playlist".
    bool folder = false;
    QString detail = {};

    static std::optional<LibraryTrashSelection> fromRow(const Item &row, const RowActions &actions,
                                                        quint64 context);
    bool matches(const Item &row, const RowActions &actions, quint64 currentContext) const;
};

bool opensGroup(const Item &row);
RowActions describeRow(const Item &row, bool library, bool ready, bool target, bool destination);
RowAction keyboardAction(const RowActions &actions, bool revealed);
std::optional<RowIntent> rowIntent(RowAction action, const Item &row, const RowActions &actions);
std::optional<RowIntent> cleanupIntent(bool allowed, const QString &label,
                                       const QString &view = {});
bool containsFolder(const QList<Item> &rows, const QString &path);

class UndoBanner {
public:
    QString token(bool library, const QString &deviceToken) const;
    std::optional<RowIntent> intent(bool library, bool ready, const QString &deviceToken) const;
    void dismiss(bool library, const QString &deviceToken);
    void reset();

private:
    QString m_dismissed;
};

} // namespace IPut::Client
