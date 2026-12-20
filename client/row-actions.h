// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "client-types.h"
#include <QSet>

namespace IPut::Client {

enum class RowAction { None, Open, Add, Undo, Edit, Save, Remove, CleanUp, Trash };

struct ActionState {
    bool visible = false;
    bool enabled = false;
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
    void trashStarted(quint64 id) { m_trash.insert(id); }
    void undoStarted(quint64 id) { m_undo.insert(id, m_token); }
    bool complete(quint64 id, const OperationOutcome &outcome);
    void dismiss() { m_token.clear(); }

private:
    QString m_token;
    QSet<quint64> m_trash;
    QHash<quint64, QString> m_undo;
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
