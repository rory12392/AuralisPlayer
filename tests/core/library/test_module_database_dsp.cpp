// 音訊處理模組（DSP）的資料表授權：DSP 能讀寫 eq_presets、碰不到別人的表；
// 其他模組碰不到 eq_presets（AC-21-3、AC-21-4 的預設組存放處，資料模型「模組擁有」）。
#include "library/migrator.h"
#include "library/module_database_impl.h"

#include <catch2/catch_test_macros.hpp>

#include <QTemporaryDir>

#include <stdexcept>

using auralis::core::ModuleDatabaseImpl;
using auralis::core::ownedTables;

namespace {

struct TestDatabase {
    QTemporaryDir dir{QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/dsp-db-XXXXXX")};
    QString path;
    TestDatabase() {
        REQUIRE(dir.isValid());
        path = dir.filePath(QStringLiteral("library.db"));
        REQUIRE(auralis::core::migrateDatabase(path).hasValue());
    }
};

const QString kInsertPreset =
    QStringLiteral("INSERT INTO eq_presets(name, preamp_db, bands_json, created_at, updated_at) "
                   "VALUES (?, -2.5, '{\"version\":1,\"bands\":[]}', 1, 1)");

} // namespace

TEST_CASE("AC-21-3：DSP 擁有 eq_presets，可以新增、讀、改、刪預設組") {
    CHECK(ownedTables(QStringLiteral("DSP")) == QSet<QString>{QStringLiteral("eq_presets")});
    TestDatabase db;
    ModuleDatabaseImpl dsp(QStringLiteral("DSP"), db.path);

    const auto inserted = dsp.execute(kInsertPreset, {QStringLiteral("耳機 HD600")});
    REQUIRE(inserted.hasValue());
    CHECK(inserted.value() == 1);
    REQUIRE(dsp.execute(QStringLiteral("UPDATE eq_presets SET preamp_db = -4, updated_at = 2 "
                                       "WHERE name = ?"),
                        {QStringLiteral("耳機 HD600")})
                .hasValue());
    const auto rows = dsp.query(QStringLiteral("SELECT name, preamp_db FROM eq_presets"));
    REQUIRE(rows.hasValue());
    REQUIRE(rows.value().size() == 1);
    CHECK(rows.value().first().at(0).toString() == QStringLiteral("耳機 HD600"));
    CHECK(rows.value().first().at(1).toDouble() == -4.0);
    // 同名是可預期的失敗（模組自己加序號），回傳 Error 不丟例外
    CHECK_FALSE(dsp.execute(kInsertPreset, {QStringLiteral("耳機 HD600")}).hasValue());
    REQUIRE(dsp.execute(QStringLiteral("DELETE FROM eq_presets")).hasValue());
    const auto left = dsp.query(QStringLiteral("SELECT count(*) FROM eq_presets"));
    REQUIRE(left.hasValue());
    CHECK(left.value().first().first().toInt() == 0);
}

TEST_CASE("AC-21-3：DSP 碰核心或別的模組的表、改 schema 都丟 logic_error") {
    TestDatabase db;
    ModuleDatabaseImpl dsp(QStringLiteral("DSP"), db.path);
    CHECK_THROWS_AS(dsp.query(QStringLiteral("SELECT count(*) FROM tracks")), std::logic_error);
    CHECK_THROWS_AS(dsp.execute(QStringLiteral("DELETE FROM rg_computed")), std::logic_error);
    CHECK_THROWS_AS(
        dsp.execute(QStringLiteral("INSERT INTO playlists(name, created_at, updated_at) "
                                   "VALUES ('x', 0, 0)")),
        std::logic_error);
    CHECK_THROWS_AS(dsp.query(QStringLiteral("SELECT count(*) FROM lyrics_cache")),
                    std::logic_error);
    CHECK_THROWS_AS(dsp.execute(QStringLiteral("DROP TABLE eq_presets")), std::logic_error);
    CHECK_THROWS_AS(dsp.execute(QStringLiteral("CREATE TABLE eq_extra(a)")), std::logic_error);
}

TEST_CASE("AC-21-3：其他模組讀寫不到 eq_presets") {
    TestDatabase db;
    for (const char* code : {"OUT", "PL", "LYR", "LIB", "SMTC"}) {
        INFO(code);
        ModuleDatabaseImpl other(QString::fromLatin1(code), db.path);
        CHECK_THROWS_AS(other.execute(kInsertPreset, {QStringLiteral("x")}), std::logic_error);
        CHECK_THROWS_AS(other.query(QStringLiteral("SELECT count(*) FROM eq_presets")),
                        std::logic_error);
    }
}
