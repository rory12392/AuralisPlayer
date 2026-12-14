// 資料庫升級：有資料的舊版資料庫逐版升級（v1.0 → 2、v2 → 3、v3 → 4）、升級中途失敗時還原、
// 另一個程式正在升級時等它做完。共通規則（空資料庫、每個舊版本、備份份數）在 test_migrations.cpp。
#include "migration_test_helpers.h"

#include "library/migrator.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QStringList>
#include <QTemporaryDir>

#include <chrono>
#include <thread>

using auralis::core::builtinMigrations;
using auralis::core::migrateDatabase;
using auralis::core::Migration;
using auralis::test::allRows;
using auralis::test::openDb;
using auralis::test::scalar;
using auralis::test::testRoot;

namespace {

/// 用 0001 建 v1.0 的資料庫並放幾筆資料（音樂資料夾、資料夾、檔案、專輯、曲目、播放清單）。
QString buildV1Database(const QString& path) {
    const auto all = builtinMigrations();
    REQUIRE(all.size() >= 2);
    REQUIRE(migrateDatabase(path, {all.front()}).value() == 1);
    const QString data = QStringLiteral(
        "INSERT INTO library_roots VALUES (1, 'D:\\音樂', 'd:\\音樂', 5);"
        "INSERT INTO folders VALUES (1, 1, NULL, 'D:\\音樂', 'd:\\音樂', '音樂');"
        "INSERT INTO files(id, folder_id, path, path_key, size, mtime_ns, status, scanned_at) "
        "VALUES (1, 1, 'D:\\音樂\\a.flac', 'd:\\音樂\\a.flac', 1000, 7, 'ok', 9), "
        "(2, 1, 'D:\\音樂\\b.cue', 'd:\\音樂\\b.cue', 300, 8, 'ok', 9);"
        "INSERT INTO albums VALUES (1, '藝人', '專輯', 2020, 1, NULL, 3);"
        "INSERT INTO tracks(id, file_id, subsong, title, duration_ms, codec, sample_rate, "
        "album_id, search_text) VALUES (1, 1, 0, '曲一', 100, 'FLAC', 44100, 1, '曲一'), "
        "(2, 2, 1, '軌一', 2000, 'FLAC', 44100, 1, '軌一'), "
        "(3, 2, 2, '軌二', 3000, 'FLAC', 44100, 1, '軌二');"
        "INSERT INTO playlists VALUES (1, '清單', 0, 1, 1);"
        "INSERT INTO playlist_items VALUES (1, 0, 'D:\\音樂\\a.flac', 'd:\\音樂\\a.flac', 0, 0);");
    auto db = openDb(path);
    REQUIRE(db->executeScript(data).hasValue());
    return path;
}

/// v1.0 的 tracks 欄位（升級後比對既有資料用）。
QString v1TrackColumns(const QString& path) {
    auto db = openDb(path);
    const auto rows = db->query(QStringLiteral("SELECT name FROM pragma_table_info('tracks')"));
    REQUIRE(rows.hasValue());
    QStringList names;
    for (const auto& row : rows.value()) {
        names << row.first().toString();
    }
    return names.join(QStringLiteral(", "));
}

} // namespace

TEST_CASE("AC-10-5：v1.0 資料庫升到 2：加 bitrate、added_at、meta_backfill 與索引，既有資料不變，"
          "留 bak-v1 備份") {
    QTemporaryDir dir(testRoot() + QStringLiteral("/migrate-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = buildV1Database(dir.filePath(QStringLiteral("library.db")));
    const QString columns = v1TrackColumns(path);
    const QString tracksSql = QStringLiteral("SELECT %1 FROM tracks ORDER BY id").arg(columns);
    const auto tracksBefore = allRows(path, tracksSql);
    const QStringList others{"library_roots", "folders",   "files",
                             "albums",        "playlists", "playlist_items"};
    QList<QList<QVariantList>> othersBefore;
    for (const QString& table : others) {
        othersBefore << allRows(path, QStringLiteral("SELECT * FROM %1 ORDER BY 1").arg(table));
    }

    const int latest = static_cast<int>(builtinMigrations().size());
    REQUIRE(migrateDatabase(path).value() == latest);

    auto db = openDb(path);
    CHECK(scalar(*db, QStringLiteral("PRAGMA user_version")).toInt() == latest);
    for (const char* column : {"bitrate", "added_at", "meta_backfill"}) {
        INFO(column);
        const QString sql =
            QStringLiteral("SELECT count(*) FROM pragma_table_info('tracks') WHERE name = ?");
        CHECK(scalar(*db, sql, {QString::fromLatin1(column)}).toInt() == 1);
    }
    CHECK(scalar(*db, QStringLiteral("SELECT sql FROM sqlite_schema WHERE type = 'index' AND "
                                     "name = 'tracks_added_at'"))
              .toString()
              .contains(QStringLiteral("added_at")));
    // 既有資料一個值都沒變；新欄位是「待補」，兩欄空白
    CHECK(allRows(path, tracksSql) == tracksBefore);
    for (qsizetype i = 0; i < others.size(); ++i) {
        INFO(others[i].toStdString());
        CHECK(allRows(path, QStringLiteral("SELECT * FROM %1 ORDER BY 1").arg(others[i])) ==
              othersBefore[i]);
    }
    CHECK(scalar(*db, QStringLiteral("SELECT count(*) FROM tracks WHERE meta_backfill = 1 AND "
                                     "bitrate IS NULL AND added_at IS NULL"))
              .toInt() == 3);
    // 備份是升級前的 v1
    const QString backup = path + QStringLiteral(".bak-v1");
    REQUIRE(QFile::exists(backup));
    auto old = openDb(backup);
    CHECK(scalar(*old, QStringLiteral("PRAGMA user_version")).toInt() == 1);
    CHECK(scalar(*old, QStringLiteral("SELECT count(*) FROM tracks")).toInt() == 3);
    CHECK(scalar(*old, QStringLiteral("SELECT count(*) FROM pragma_table_info('tracks') WHERE "
                                      "name = 'bitrate'"))
              .toInt() == 0);
}

TEST_CASE("AC-10-5：v1.0 升級中途失敗時還原 v1 備份、回報錯誤，不帶著半套 schema（0002 也還原）") {
    QTemporaryDir dir(testRoot() + QStringLiteral("/migrate-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = buildV1Database(dir.filePath(QStringLiteral("library.db")));
    const auto tracksBefore = allRows(path, QStringLiteral("SELECT * FROM tracks ORDER BY id"));

    // 故障注入：0002 之後接一條會失敗的升級
    auto migrations = builtinMigrations();
    migrations.push_back({static_cast<int>(migrations.size()) + 1,
                          QStringLiteral("9999_broken.sql"),
                          QStringLiteral("INSERT INTO no_such_table VALUES (1);")});
    const auto result = migrateDatabase(path, migrations);
    REQUIRE_FALSE(result.hasValue());
    CHECK(result.error().message.contains(QStringLiteral("資料庫升級失敗")));
    CHECK(result.error().message.contains(QStringLiteral("已還原備份")));

    auto db = openDb(path);
    CHECK(scalar(*db, QStringLiteral("PRAGMA user_version")).toInt() == 1);
    CHECK(scalar(*db, QStringLiteral("SELECT count(*) FROM pragma_table_info('tracks') WHERE "
                                     "name IN ('bitrate', 'added_at', 'meta_backfill')"))
              .toInt() == 0);
    CHECK(scalar(*db, QStringLiteral("SELECT count(*) FROM sqlite_schema WHERE name = "
                                     "'tracks_added_at'"))
              .toInt() == 0);
    db.reset();
    CHECK(allRows(path, QStringLiteral("SELECT * FROM tracks ORDER BY id")) == tracksBefore);
    // 修好之後照常升級
    CHECK(migrateDatabase(path).value() == static_cast<int>(builtinMigrations().size()));
}

TEST_CASE("AC-10-5：資料庫版本比程式認得的新（例：v2 的資料庫給只認得 v1 的程式）時拒絕開啟") {
    QTemporaryDir dir(testRoot() + QStringLiteral("/migrate-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("library.db"));
    const auto all = builtinMigrations();
    REQUIRE(migrateDatabase(path).value() == static_cast<int>(all.size()));
    // 舊版程式：只認得 0001
    const auto result = migrateDatabase(path, {all.front()});
    REQUIRE_FALSE(result.hasValue());
    CHECK(result.error().message.contains(QStringLiteral("v%1").arg(all.size())));
    CHECK(result.error().message.contains(QStringLiteral("v1")));
    // 不降級、不動資料庫，也不產生備份
    auto db = openDb(path);
    CHECK(scalar(*db, QStringLiteral("PRAGMA user_version")).toInt() ==
          static_cast<int>(all.size()));
    CHECK_FALSE(QFile::exists(path + QStringLiteral(".bak-v%1").arg(all.size())));
}

TEST_CASE("資料庫：另一個程式升級超過 5 秒時，後開的程式等它做完，不重複備份也不回報 locked") {
    QTemporaryDir dir(testRoot() + QStringLiteral("/migrate-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = buildV1Database(dir.filePath(QStringLiteral("library.db")));
    const QString backup = path + QStringLiteral(".bak-v1");
    QFile marker(backup); // 先開的程式做好的備份
    REQUIRE((marker.open(QIODevice::WriteOnly) && marker.write("first") == 5));
    marker.close();
    auto first = openDb(path); // 先開的程式拿到寫入鎖，升級很慢（硬碟忙碌）
    REQUIRE(first->executeScript(QStringLiteral("BEGIN IMMEDIATE;")).hasValue());
    const auto all = builtinMigrations();
    std::thread slow([&] {
        std::this_thread::sleep_for(std::chrono::seconds(6));
        QString script;
        for (size_t i = 1; i < all.size(); ++i) {
            script += all[i].sql + QStringLiteral("\n;\n");
        }
        (void)first->executeScript(
            script + QStringLiteral("PRAGMA user_version = %1; COMMIT;").arg(all.size()));
    });
    const auto result = migrateDatabase(path);
    slow.join();
    INFO((result ? QString() : result.error().message).toStdString());
    CHECK(result.hasValue());
    REQUIRE(marker.open(QIODevice::ReadOnly));
    CHECK(marker.readAll() == "first");
}

namespace {

/// 用 0001、0002 建 v2（v1.1）的資料庫：v1.0 的資料，再補上位元率、加入時間與 OUT、LYR 的資料。
QString buildV2Database(const QString& path) {
    const auto all = builtinMigrations();
    REQUIRE(all.size() >= 3);
    buildV1Database(path);
    REQUIRE(migrateDatabase(path, {all[0], all[1]}).value() == 2);
    REQUIRE(QFile::remove(path + QStringLiteral(".bak-v1")));
    auto db = openDb(path);
    REQUIRE(db->executeScript(
                  QStringLiteral("UPDATE tracks SET bitrate = 900, added_at = 7, "
                                 "meta_backfill = 0 WHERE id = 1;"
                                 "INSERT INTO rg_computed(path_key, subsong, track_gain, "
                                 "computed_at) VALUES ('d:\\音樂\\a.flac', 0, -6.5, 3);"
                                 "INSERT INTO lyrics_cache(path_key, subsong, source, status, "
                                 "fetched_at) VALUES ('d:\\音樂\\a.flac', 0, 'lrclib', "
                                 "'notfound', 4);"))
                .hasValue());
    return path;
}

const QStringList kV2Tables{"library_roots", "folders",      "files",     "albums",
                            "tracks",        "rg_computed",  "playlists", "playlist_items",
                            "path_remaps",   "lyrics_cache", "covers",    "scan_reports"};

QList<QList<QVariantList>> tableContents(const QString& path) {
    QList<QList<QVariantList>> contents;
    for (const QString& table : kV2Tables) {
        contents << allRows(path, QStringLiteral("SELECT * FROM %1 ORDER BY 1, 2").arg(table));
    }
    return contents;
}

} // namespace

TEST_CASE("AC-21-3：v2 資料庫升到 3：建立 eq_presets（名稱不重複），既有資料不變，留 bak-v2 備份") {
    QTemporaryDir dir(testRoot() + QStringLiteral("/migrate-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = buildV2Database(dir.filePath(QStringLiteral("library.db")));
    const auto before = tableContents(path);

    const int latest = static_cast<int>(builtinMigrations().size());
    REQUIRE(migrateDatabase(path).value() == latest);

    auto db = openDb(path);
    CHECK(scalar(*db, QStringLiteral("PRAGMA user_version")).toInt() == latest);
    CHECK(tableContents(path) == before);
    // 欄位照資料模型；預設組一開始是空的（「平坦」由音訊處理模組自己處理）
    QStringList columns;
    for (const auto& row :
         allRows(path, QStringLiteral("SELECT name FROM pragma_table_info('eq_presets')"))) {
        columns << row.first().toString();
    }
    CHECK(columns ==
          QStringList{"id", "name", "preamp_db", "bands_json", "created_at", "updated_at"});
    CHECK(scalar(*db, QStringLiteral("SELECT count(*) FROM eq_presets")).toInt() == 0);
    const QString insert = QStringLiteral(
        "INSERT INTO eq_presets(name, preamp_db, bands_json, created_at, updated_at) "
        "VALUES (?, -3.5, '{}', 1, 1)");
    REQUIRE(db->execute(insert, {QStringLiteral("耳機")}).hasValue());
    CHECK_FALSE(db->execute(insert, {QStringLiteral("耳機")}).hasValue());

    // 備份是升級前的 v2，沒有 eq_presets
    const QString backup = path + QStringLiteral(".bak-v2");
    REQUIRE(QFile::exists(backup));
    auto old = openDb(backup);
    CHECK(scalar(*old, QStringLiteral("PRAGMA user_version")).toInt() == 2);
    CHECK(scalar(*old, QStringLiteral("SELECT count(*) FROM sqlite_schema WHERE name = "
                                      "'eq_presets'"))
              .toInt() == 0);
    old.reset();
    CHECK(tableContents(backup) == before);
}

TEST_CASE("AC-21-3：v2 升到 3 中途失敗時還原 v2 備份，eq_presets 也不留下") {
    QTemporaryDir dir(testRoot() + QStringLiteral("/migrate-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = buildV2Database(dir.filePath(QStringLiteral("library.db")));
    const auto before = tableContents(path);

    // 故障注入：0003 之後接一條會失敗的升級
    auto migrations = builtinMigrations();
    const int latest = static_cast<int>(migrations.size());
    migrations.push_back({latest + 1, QStringLiteral("9999_broken.sql"),
                          QStringLiteral("INSERT INTO no_such_table VALUES (1);")});
    const auto result = migrateDatabase(path, migrations);
    REQUIRE_FALSE(result.hasValue());
    CHECK(result.error().message.contains(QStringLiteral("已還原備份")));

    auto db = openDb(path);
    CHECK(scalar(*db, QStringLiteral("PRAGMA user_version")).toInt() == 2);
    CHECK(scalar(*db, QStringLiteral("SELECT count(*) FROM sqlite_schema WHERE name = "
                                     "'eq_presets'"))
              .toInt() == 0);
    db.reset();
    CHECK(tableContents(path) == before);
    CHECK(migrateDatabase(path).value() == latest);
}

namespace {

/// v3（v1.2、v1.3）的資料庫：v2 的資料升到 3，再放一組等化器預設組。
QString buildV3Database(const QString& path) {
    const auto all = builtinMigrations();
    REQUIRE(all.size() >= 4);
    buildV2Database(path);
    REQUIRE(migrateDatabase(path, {all[0], all[1], all[2]}).value() == 3);
    REQUIRE(QFile::remove(path + QStringLiteral(".bak-v2")));
    auto db = openDb(path);
    REQUIRE(db->executeScript(QStringLiteral("INSERT INTO eq_presets(name, preamp_db, bands_json, "
                                             "created_at, updated_at) VALUES ('耳機', -2, '{}', "
                                             "1, 1);"))
                .hasValue());
    return path;
}

/// 0001–0004（之後再有新的升級腳本時，這裡仍只升到 4）。
std::vector<Migration> upToV4() {
    const auto all = builtinMigrations();
    REQUIRE(all.size() >= 4);
    return {all.begin(), all.begin() + 4};
}

} // namespace

TEST_CASE("AC-30-1：v3 資料庫升到 4：建立 play_events 與索引，既有資料不變，留 bak-v3 備份") {
    QTemporaryDir dir(testRoot() + QStringLiteral("/migrate-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = buildV3Database(dir.filePath(QStringLiteral("library.db")));
    const auto before = tableContents(path);
    const auto presets = allRows(path, QStringLiteral("SELECT * FROM eq_presets"));

    REQUIRE(migrateDatabase(path, upToV4()).value() == 4);
    auto db = openDb(path);
    CHECK(scalar(*db, QStringLiteral("PRAGMA user_version")).toInt() == 4);
    CHECK(tableContents(path) == before);
    CHECK(allRows(path, QStringLiteral("SELECT * FROM eq_presets")) == presets);
    QStringList columns;
    for (const auto& row :
         allRows(path, QStringLiteral("SELECT name FROM pragma_table_info('play_events')"))) {
        columns << row.first().toString();
    }
    CHECK(columns == QStringList{"id", "path", "path_key", "subsong", "played_at", "listened_ms",
                                 "duration_ms"});
    QStringList indexes;
    for (const auto& row : allRows(path, QStringLiteral("SELECT name FROM pragma_index_list("
                                                        "'play_events') ORDER BY name"))) {
        indexes << row.first().toString();
    }
    CHECK(indexes == QStringList{"play_events_played_at", "play_events_track"});
    // 長度不知道時 duration_ms 是 NULL
    REQUIRE(db->execute(QStringLiteral("INSERT INTO play_events(path, path_key, subsong, "
                                       "played_at, listened_ms, duration_ms) "
                                       "VALUES ('D:\\a.flac', 'd:\\a.flac', 0, 5, 240000, NULL)"))
                .hasValue());

    // 備份是升級前的 v3，沒有 play_events
    const QString backup = path + QStringLiteral(".bak-v3");
    REQUIRE(QFile::exists(backup));
    auto old = openDb(backup);
    CHECK(scalar(*old, QStringLiteral("PRAGMA user_version")).toInt() == 3);
    CHECK(scalar(*old, QStringLiteral("SELECT count(*) FROM sqlite_schema WHERE name = "
                                      "'play_events'"))
              .toInt() == 0);
    old.reset();
    CHECK(tableContents(backup) == before);
}

TEST_CASE("AC-30-1：v4 資料庫給只認得到 v3 的舊版程式時拒絕開啟，不降級也不備份") {
    QTemporaryDir dir(testRoot() + QStringLiteral("/migrate-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = buildV3Database(dir.filePath(QStringLiteral("library.db")));
    REQUIRE(migrateDatabase(path, upToV4()).value() == 4);
    const auto all = builtinMigrations();
    const auto result = migrateDatabase(path, {all[0], all[1], all[2]});
    REQUIRE_FALSE(result.hasValue());
    CHECK(result.error().message.contains(QStringLiteral("v4")));
    auto db = openDb(path);
    CHECK(scalar(*db, QStringLiteral("PRAGMA user_version")).toInt() == 4);
    CHECK_FALSE(QFile::exists(path + QStringLiteral(".bak-v4")));
}
