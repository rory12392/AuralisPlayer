// 波形輪廓的快取（AC-37-5，T-235）：命中、檔案改變、分軌各一筆、算法版本、超過上限刪最久沒用的，
// 以及 v4 資料庫升到 5。
#include "cue_fixtures.h"
#include "library_fixtures.h"
#include "migration_test_helpers.h"

#include "library/migrator.h"
#include "waveform/waveform_analyzer.h"
#include "waveform/waveform_cache.h"

#include <catch2/catch_test_macros.hpp>

#include <QDateTime>
#include <QFile>

using namespace auralis;
using namespace auralis::core;
using namespace auralis::test;

namespace {

QByteArray peaksOfValue(char value) {
    return QByteArray(kWaveformPoints, value);
}

QString newDatabase(const QString& name) {
    const QString path = freshTestDir(name) + QStringLiteral("\\library.db");
    REQUIRE(migrateDatabase(path).hasValue());
    return path;
}

int rowCount(const QString& database) {
    return scalar(*openDb(database), QStringLiteral("SELECT count(*) FROM waveform_cache")).toInt();
}

} // namespace

TEST_CASE("AC-37-5：快取命中要檔案大小與修改時間都相同；檔案改了就要重算，同一首只留一筆") {
    const QString database = newDatabase(QStringLiteral("t-235-cache"));
    const WaveformCache cache(database);
    const TrackRef track{QStringLiteral("D:\\音樂\\Ａ.flac"), 0};
    const FileStamp stamp{1000, 7};
    CHECK(cache.find(track, stamp).value().isEmpty());
    REQUIRE(cache.store(track, stamp, peaksOfValue('\x40')).hasValue());
    CHECK(cache.find(track, stamp).value() == peaksOfValue('\x40'));
    // 路徑不分大小寫
    CHECK(cache.find({QStringLiteral("d:\\音樂\\Ａ.FLAC"), 0}, stamp).value() ==
          peaksOfValue('\x40'));
    CHECK(cache.find(track, {1001, 7}).value().isEmpty());
    CHECK(cache.find(track, {1000, 8}).value().isEmpty());

    REQUIRE(cache.store(track, {1001, 8}, peaksOfValue('\x50')).hasValue());
    CHECK(rowCount(database) == 1);
    CHECK(cache.find(track, {1001, 8}).value() == peaksOfValue('\x50'));

    // 舊算法算的不用
    REQUIRE(openDb(database)
                ->execute(QStringLiteral("UPDATE waveform_cache SET algorithm = algorithm - 1"))
                .hasValue());
    CHECK(cache.find(track, {1001, 8}).value().isEmpty());
}

TEST_CASE("AC-37-5：CUE 的每一軌各一筆") {
    const QString database = newDatabase(QStringLiteral("t-235-cache-cue"));
    const WaveformCache cache(database);
    const QString cue = QStringLiteral("D:\\音樂\\a.cue");
    REQUIRE(cache.store({cue, 1}, {5, 5}, peaksOfValue('\x01')).hasValue());
    REQUIRE(cache.store({cue, 2}, {5, 5}, peaksOfValue('\x02')).hasValue());
    CHECK(cache.find({cue, 1}, {5, 5}).value() == peaksOfValue('\x01'));
    CHECK(cache.find({cue, 2}, {5, 5}).value() == peaksOfValue('\x02'));
    CHECK(cache.find({cue, 3}, {5, 5}).value().isEmpty());
}

TEST_CASE("AC-37-5：超過上限時刪掉最久沒用的，剛用過的留著") {
    const QString database = newDatabase(QStringLiteral("t-235-cache-limit"));
    const WaveformCache cache(database, 3);
    const auto track = [](int n) {
        return TrackRef{QStringLiteral("D:\\音樂\\%1.flac").arg(n), 0};
    };
    for (int n = 1; n <= 3; ++n) {
        REQUIRE(cache.store(track(n), {n, n}, peaksOfValue('\x10')).hasValue());
        REQUIRE(openDb(database)
                    ->execute(QStringLiteral("UPDATE waveform_cache SET last_used_at = ? "
                                             "WHERE file_size = ?"),
                              {n * 100, n})
                    .hasValue());
    }
    // 用一次最舊的：變成最新的
    REQUIRE_FALSE(cache.find(track(1), {1, 1}).value().isEmpty());
    REQUIRE(cache.store(track(4), {4, 4}, peaksOfValue('\x10')).hasValue());
    CHECK(rowCount(database) == 3);
    CHECK_FALSE(cache.find(track(1), {1, 1}).value().isEmpty());
    CHECK(cache.find(track(2), {2, 2}).value().isEmpty());
    CHECK_FALSE(cache.find(track(3), {3, 3}).value().isEmpty());
    CHECK_FALSE(cache.find(track(4), {4, 4}).value().isEmpty());
    CHECK(WaveformCache::kMaxEntries == 20000);
}

TEST_CASE("AC-37-5：別的連線正在寫、記不進使用時間時，讀到的輪廓照樣可以用") {
    const QString database = newDatabase(QStringLiteral("t-235-cache-busy"));
    const WaveformCache cache(database);
    const TrackRef track{QStringLiteral("D:\\a.flac"), 0};
    REQUIRE(cache.store(track, {1, 1}, peaksOfValue('\x20')).hasValue());
    const auto writer = openDb(database);
    REQUIRE(writer->executeScript(QStringLiteral("BEGIN IMMEDIATE")).hasValue());
    CHECK(cache.find(track, {1, 1}).value() == peaksOfValue('\x20'));
    CHECK(writer->executeScript(QStringLiteral("COMMIT")).hasValue());
}

TEST_CASE("AC-37-5：沒有資料庫時讀寫都回傳錯誤，不建檔") {
    const WaveformCache cache{QString()};
    CHECK_FALSE(cache.find({QStringLiteral("D:\\a.flac"), 0}, {1, 1}).hasValue());
    CHECK_FALSE(
        cache.store({QStringLiteral("D:\\a.flac"), 0}, {1, 1}, peaksOfValue('\x01')).hasValue());
}

TEST_CASE("AC-37-5：檔案的大小或修改時間改變時簽章不同；CUE 看 .cue 與音訊檔兩個") {
    const QString dir = freshTestDir(QStringLiteral("t-235-stamp"));
    const QString audio = dir + QStringLiteral("\\album.flac");
    const QString cue = dir + QStringLiteral("\\album.cue");
    writeBytes(audio, QByteArray(100, 'a'));
    writeBytes(cue, cueFixture(QStringLiteral("utf8-bom.cue")));
    const auto touch = [](const QString& path) {
        QFile file(path);
        REQUIRE(file.open(QIODevice::ReadWrite));
        REQUIRE(file.setFileTime(QDateTime::currentDateTime().addDays(-1),
                                 QFileDevice::FileModificationTime));
    };
    const auto plain = fileStamp({audio, 0});
    const auto track = fileStamp({cue, 2});
    REQUIRE(plain.has_value());
    REQUIRE(track.has_value());
    CHECK(plain->size == 100);
    CHECK(fileStamp({audio, 0}) == plain);

    touch(cue);
    const auto cueTouched = fileStamp({cue, 2});
    CHECK(cueTouched != track);
    CHECK(fileStamp({audio, 0}) == plain);
    touch(audio);
    CHECK(fileStamp({cue, 2}) != cueTouched);
    CHECK(fileStamp({audio, 0}) != plain);

    CHECK_FALSE(fileStamp({cue, 9}).has_value());
    CHECK_FALSE(fileStamp({dir + QStringLiteral("\\沒有.flac"), 0}).has_value());
}

TEST_CASE("AC-37-5：v4 資料庫升到 5：建立 waveform_cache 與索引，既有資料不變，留 bak-v4 備份") {
    const QString path =
        freshTestDir(QStringLiteral("t-235-upgrade")) + QStringLiteral("\\library.db");
    const auto all = builtinMigrations();
    REQUIRE(all.size() >= 5);
    REQUIRE(migrateDatabase(path, {all.begin(), all.begin() + 4}).value() == 4);
    REQUIRE(openDb(path)
                ->executeScript(QStringLiteral(
                    "INSERT INTO library_roots VALUES (1, 'D:\\音樂', 'd:\\音樂', 5);"
                    "INSERT INTO playlists VALUES (1, '清單', 0, 1, 1);"
                    "INSERT INTO playlist_items VALUES (1, 0, 'D:\\音樂\\a.flac', "
                    "'d:\\音樂\\a.flac', 0, 0);"
                    "INSERT INTO eq_presets(name, preamp_db, bands_json, created_at, updated_at) "
                    "VALUES ('耳機', -2, '{}', 1, 1);"
                    "INSERT INTO play_events(path, path_key, subsong, played_at, listened_ms, "
                    "duration_ms) VALUES ('D:\\a.flac', 'd:\\a.flac', 0, 5, 240000, NULL);"))
                .hasValue());
    const QStringList tables{"library_roots", "playlists", "playlist_items", "eq_presets",
                             "play_events"};
    const auto contents = [&] {
        QList<QList<QVariantList>> rows;
        for (const QString& table : tables) {
            rows << allRows(path, QStringLiteral("SELECT * FROM %1").arg(table));
        }
        return rows;
    };
    const auto before = contents();

    REQUIRE(migrateDatabase(path, {all.begin(), all.begin() + 5}).value() == 5);
    CHECK(contents() == before);
    CHECK(rowCount(path) == 0);
    QStringList columns;
    for (const auto& row :
         allRows(path, QStringLiteral("SELECT name FROM pragma_table_info('waveform_cache')"))) {
        columns << row.first().toString();
    }
    CHECK(columns == QStringList{"path_key", "subsong", "file_size", "file_mtime_ns", "algorithm",
                                 "peaks", "created_at", "last_used_at"});
    CHECK(scalar(*openDb(path), QStringLiteral("SELECT count(*) FROM sqlite_schema WHERE name = "
                                               "'waveform_cache_last_used'"))
              .toInt() == 1);

    const QString backup = path + QStringLiteral(".bak-v4");
    REQUIRE(QFile::exists(backup));
    CHECK(scalar(*openDb(backup), QStringLiteral("PRAGMA user_version")).toInt() == 4);
}
