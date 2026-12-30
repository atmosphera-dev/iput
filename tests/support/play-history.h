// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "library/sqlite_store.h"

namespace iput::test {
inline qint64 historyScalar(const QString &path, const char *sql) {
    const core::detail::SqliteStore db(path, true);
    auto query = db.prepare(sql);
    return query && sqlite3_step(query.get()) == SQLITE_ROW ? sqlite3_column_int64(query.get(), 0)
                                                            : -1;
}

inline qint64 playValue(const QString &path, const QString &guid, quint64 dbid,
                        const char *column = "plays") {
    const core::detail::SqliteStore db(path, true);
    const auto sql = QByteArray("SELECT ") + column + " FROM device_tracks WHERE guid=? AND dbid=?";
    auto query = db.prepare(sql.constData());
    return query && core::detail::SqliteStore::bind(query.get(), 1, guid) &&
                   core::detail::SqliteStore::bind(query.get(), 2, QString::number(dbid)) &&
                   sqlite3_step(query.get()) == SQLITE_ROW
               ? sqlite3_column_int64(query.get(), 0)
               : -1;
}
} // namespace iput::test
