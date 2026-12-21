// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device/device_failure.h"

#include <QByteArray>
#include <QString>
#include <memory>
#include <sqlite3.h>

namespace iput::core::detail {

class SqliteStore {
public:
    using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

    explicit SqliteStore(const QString &path, bool readOnly = false)
        : m_path(path), m_readOnly(readOnly) {
        sqlite3 *raw = nullptr;
        const int rc = sqlite3_open_v2(
            path.toUtf8().constData(), &raw,
            (readOnly ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE) |
                SQLITE_OPEN_NOFOLLOW,
            nullptr);
        db.reset(raw);
        if (rc == SQLITE_OK) {
            sqlite3_busy_timeout(raw, 3000);
            ready = exec("PRAGMA foreign_keys=ON");
        }
    }

    bool isOpen() const { return ready; }
    bool exec(const char *sql) const {
        return db && sqlite3_exec(db.get(), sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    }
    Statement prepare(const char *sql) const {
        sqlite3_stmt *stmt = nullptr;
        if (ready)
            sqlite3_prepare_v2(db.get(), sql, -1, &stmt, nullptr);
        return Statement(stmt, sqlite3_finalize);
    }
    QString error() const {
        const auto code = db ? sqlite3_errcode(db.get()) : SQLITE_CANTOPEN;
        return deviceFailure(
            m_readOnly || code == SQLITE_CORRUPT || code == SQLITE_NOTADB || code == SQLITE_CANTOPEN
                ? DeviceFailure::RecordsUnreadable
                : DeviceFailure::RecordsWriteFailed,
            db ? QString::fromUtf8(sqlite3_errmsg(db.get())) : QStringLiteral("No database"),
            m_path);
    }
    static bool bind(sqlite3_stmt *stmt, int index, const QString &value) {
        const auto bytes = value.toUtf8();
        return sqlite3_bind_text64(stmt, index, bytes.constData(), bytes.size(), SQLITE_TRANSIENT,
                                   SQLITE_UTF8) == SQLITE_OK;
    }
    static bool bind(sqlite3_stmt *stmt, int index, const QByteArray &value) {
        return sqlite3_bind_blob64(stmt, index, value.constData(), value.size(),
                                   SQLITE_TRANSIENT) == SQLITE_OK;
    }
    static bool bind(sqlite3_stmt *stmt, int index, qint64 value) {
        return sqlite3_bind_int64(stmt, index, value) == SQLITE_OK;
    }
    static QString text(sqlite3_stmt *stmt, int column) {
        const auto *bytes = sqlite3_column_text(stmt, column);
        return QString::fromUtf8(reinterpret_cast<const char *>(bytes),
                                 sqlite3_column_bytes(stmt, column));
    }
    static QByteArray blob(sqlite3_stmt *stmt, int column) {
        const auto *bytes = sqlite3_column_blob(stmt, column);
        return QByteArray(static_cast<const char *>(bytes), sqlite3_column_bytes(stmt, column));
    }

private:
    QString m_path;
    bool m_readOnly;
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db{nullptr, sqlite3_close};
    bool ready = false;
};

} // namespace iput::core::detail
