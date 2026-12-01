#pragma once

// 資料庫升級測試共用：開連線、取單一值、取整張表。

#include "library/sqlite_connection.h"

#include <catch2/catch_test_macros.hpp>

#include <QList>
#include <QString>
#include <QVariant>

#include <memory>

namespace auralis::test {

inline QString testRoot() {
    return QString::fromUtf8(AURALIS_TEST_TMP);
}

inline std::unique_ptr<core::SqliteConnection> openDb(const QString& path) {
    auto db = core::SqliteConnection::open(path);
    REQUIRE(db.hasValue());
    return std::move(db).value();
}

inline QVariant scalar(core::SqliteConnection& db, const QString& sql,
                       const QVariantList& params = {}) {
    const auto rows = db.query(sql, params);
    REQUIRE(rows.hasValue());
    REQUIRE(rows.value().size() == 1);
    return rows.value().first().first();
}

inline QList<QVariantList> allRows(const QString& path, const QString& sql) {
    auto db = openDb(path);
    auto rows = db->query(sql);
    REQUIRE(rows.hasValue());
    return rows.value();
}

} // namespace auralis::test
