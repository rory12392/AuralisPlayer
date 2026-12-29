// 播放結束時把那一筆的已聽時間更新成實際聽的（AC-30-6）：聽完、換曲、停止、暫停後繼續、跳轉重聽、
// 重複單曲、裝置錯誤、關閉程式；新增與更新的工作不管誰先跑都只有一筆；寫入失敗。
#include "../library/migration_test_helpers.h"
#include "library/migrator.h"
#include "modules/core_services.h"
#include "output_fixture.h"
#include "playback/play_history.h"

#include <auralis/job_runner.h>

#include <catch2/catch_test_macros.hpp>

#include <QTemporaryDir>
#include <QTimer>

#include <mutex>
#include <thread>
#include <vector>

using auralis::JobRunner;
using auralis::Result;
using auralis::core::PlayEvent;
using auralis::core::PlayHistory;
using auralis::core::PlayRecord;

namespace {

/// 記憶體裡的 play_events：rowId 沒有值時新增、有值時更新，次數分開算；前 failures 次寫入失敗。
struct Table {
    Result<qint64> write(const PlayEvent& event, std::optional<qint64> rowId) {
        const std::lock_guard lock(mutex);
        if (failures > 0) {
            --failures;
            return auralis::Error{QStringLiteral("磁碟已滿"), 0, QStringLiteral("test")};
        }
        if (rowId) {
            ++updates;
            rows.at(static_cast<std::size_t>(*rowId - 1)).listenedMs = event.listenedMs;
            return *rowId;
        }
        rows.push_back(event);
        return static_cast<qint64>(rows.size());
    }
    auralis::core::PlayEventWriter writer() {
        return [this](const PlayEvent& event, std::optional<qint64> rowId) {
            return write(event, rowId);
        };
    }

    std::mutex mutex;
    std::vector<PlayEvent> rows;
    int updates = 0;
    int failures = 0;
};

/// 播放服務（Capture 4 倍速）＋播放紀錄，寫進記憶體裡的表。
struct HistoryFixture : Fixture {
    /// 等到這次播放聽了 ms 毫秒。
    bool listenTo(qint64 ms) {
        return drive([&] { return history->listenedMs() >= ms; });
    }
    /// 寫入都做完之後的內容。
    std::vector<PlayEvent> rows() {
        REQUIRE(jobs.waitForDone(10000));
        const std::lock_guard lock(table.mutex);
        return table.rows;
    }

    Table table;
    JobRunner jobs;
    std::unique_ptr<PlayHistory> history =
        std::make_unique<PlayHistory>(service, jobs, table.writer());
};

PlayEvent event(qint64 listenedMs) {
    const QString path = QStringLiteral("D:\\音樂\\A.flac");
    return PlayEvent{path, auralis::pathKey(path), 0, 1700000000000, listenedMs, 600000};
}

} // namespace

// ---- 接上 PlaybackService ----

TEST_CASE("AC-30-6：聽完一首，已聽時間是整首的長度，只有一筆") {
    HistoryFixture f;
    f.service.playFrom({f.add(QStringLiteral("A"), 2.0)}, 0);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].listenedMs >= 1900);
    CHECK(rows[0].listenedMs <= 2000);
}

TEST_CASE("AC-30-6：中途換曲時更新成換曲前實際聽的時間，下一首沒到門檻不記") {
    HistoryFixture f;
    const TrackRef a = f.add(QStringLiteral("A"), 4.0);
    const TrackRef b = f.add(QStringLiteral("B"), 4.0);
    f.service.playFrom({a, b}, 0);
    REQUIRE(f.listenTo(2600));
    const qint64 listened = f.history->listenedMs();
    f.service.next();
    REQUIRE(f.drive([&] { return f.service.currentEntry()->track.path == b.path; }));
    f.service.stop();
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].path == a.path);
    CHECK(rows[0].listenedMs >= listened);
    CHECK(rows[0].listenedMs < 4000);
}

TEST_CASE("AC-30-6：停止時更新；停止後再播是新的一次，沒到門檻不記") {
    HistoryFixture f;
    f.service.playFrom({f.add(QStringLiteral("A"), 4.0)}, 0);
    REQUIRE(f.listenTo(2600));
    const qint64 listened = f.history->listenedMs();
    f.service.stop();
    f.service.play();
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 200; }));
    f.service.stop();
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].listenedMs == listened);
}

TEST_CASE("AC-30-6：暫停不算結束；繼續後再停，更新成兩段加起來的時間") {
    HistoryFixture f;
    f.service.playFrom({f.add(QStringLiteral("A"), 4.0)}, 0);
    REQUIRE(f.listenTo(2400));
    f.service.pause();
    const qint64 paused = f.history->listenedMs();
    auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].listenedMs < paused); // 還是算一次那一刻的值
    f.service.play();
    REQUIRE(f.listenTo(3000));
    const qint64 listened = f.history->listenedMs();
    f.service.stop();
    rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].listenedMs == listened);
}

TEST_CASE("AC-30-6：跳回開頭重聽是同一次，重聽的時間也算（可以比曲目長）") {
    HistoryFixture f;
    f.service.playFrom({f.add(QStringLiteral("A"), 3.0)}, 0);
    REQUIRE(f.listenTo(1700));
    f.service.seek(0);
    REQUIRE(f.listenTo(3300));
    f.service.stop();
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].listenedMs >= 3300);
}

TEST_CASE("AC-30-6：重複單曲每一輪各一筆，各自更新成那一輪聽的時間") {
    HistoryFixture f;
    f.service.setRepeatMode(PlaybackService::RepeatMode::One);
    f.service.playFrom({f.add(QStringLiteral("A"), 1.0)}, 0);
    REQUIRE(f.drive([&] {
        const std::lock_guard lock(f.table.mutex);
        return f.table.rows.size() >= 3; // 第三輪到門檻，前兩輪已經播完
    }));
    f.service.stop();
    const auto rows = f.rows();
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].listenedMs > 800);
    CHECK(rows[0].listenedMs <= 1000);
    CHECK(rows[1].listenedMs > 800);
    CHECK(rows[1].listenedMs <= 1000);
    CHECK(rows[0].playedAt < rows[1].playedAt);
}

TEST_CASE("AC-30-6：裝置錯誤停下來時更新；從原位置繼續是同一次，之後更新成更大的值") {
    HistoryFixture f;
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.playFrom({f.add(QStringLiteral("A"), 4.0)}, 0);
    REQUIRE(f.listenTo(2400));
    f.device("a").lost = true;
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    const qint64 first = f.history->listenedMs();
    auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].listenedMs == first);
    f.device("a").lost = false;
    f.service.play();
    REQUIRE(f.listenTo(first + 400));
    const qint64 second = f.history->listenedMs();
    f.service.stop();
    rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].listenedMs == second);
}

TEST_CASE("AC-30-6：沒到門檻時，停止、換曲與關閉程式都不記") {
    HistoryFixture f;
    const TrackRef a = f.add(QStringLiteral("A"), 4.0);
    const TrackRef b = f.add(QStringLiteral("B"), 4.0);
    f.service.playFrom({a, b}, 0);
    REQUIRE(f.listenTo(300));
    f.service.stop();
    f.service.play();
    REQUIRE(f.listenTo(300));
    f.service.next();
    REQUIRE(f.drive([&] { return f.service.currentEntry()->track.path == b.path; }));
    REQUIRE(f.listenTo(300));
    f.history.reset();
    CHECK(f.rows().empty());
}

TEST_CASE("AC-30-6：事件迴圈結束（登出、關機）時先送一次，接著解構不會重複") {
    HistoryFixture f;
    f.service.playFrom({f.add(QStringLiteral("A"), 4.0)}, 0);
    REQUIRE(f.listenTo(2600));
    f.service.pause(); // 事件迴圈裡位置不再前進，兩次送的值才會一樣
    const qint64 listened = f.history->listenedMs();
    QTimer::singleShot(0, [] { QCoreApplication::exit(0); });
    QCoreApplication::exec();
    auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].listenedMs == listened);
    f.history.reset();
    rows = f.rows();
    CHECK(rows.size() == 1);
    CHECK(f.table.updates == 1);
}

TEST_CASE("AC-30-6：播放中關閉程式，核心服務解構完時資料庫裡是實際聽的時間") {
    const Fixture app; // 只借它建立 QCoreApplication
    QTemporaryDir dir(auralis::test::testRoot() + QStringLiteral("/play-listened-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("library.db"));
    REQUIRE(auralis::core::migrateDatabase(path).hasValue());
    qint64 listened = 0;
    {
        auralis::core::CoreServices services;
        services.databasePath = path;
        auto factory = std::make_shared<MemoryFactory>();
        factory->tracks[QStringLiteral("A.mem")] = {cd(), makeNoise(cd(), 44100 * 4, 7)};
        services.sources.add(factory);
        services.playback.setOutputBackend(std::make_unique<CaptureBackend>(fastCapture()));
        services.playback.playFrom({TrackRef{QStringLiteral("A.mem"), 0}}, 0);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (services.playHistory.listenedMs() < 2600 &&
               std::chrono::steady_clock::now() < deadline) {
            QCoreApplication::processEvents();
            services.playback.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        listened = services.playHistory.listenedMs();
    }
    REQUIRE(listened >= 2600);
    const auto rows = auralis::test::allRows(
        path, QStringLiteral("SELECT path, listened_ms, duration_ms FROM play_events"));
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].at(0).toString() == QStringLiteral("A.mem"));
    CHECK(rows[0].at(1).toLongLong() == listened);
    CHECK(rows[0].at(2).toLongLong() == 4000);
}

TEST_CASE("AC-30-6：新增失敗過，結束時的更新改成新增完整的一筆；播放不受影響") {
    HistoryFixture f;
    f.table.failures = 1;
    f.service.playFrom({f.add(QStringLiteral("A"), 4.0)}, 0);
    REQUIRE(f.listenTo(2600));
    CHECK(f.rows().empty());
    CHECK(f.service.state() == State::Playing);
    const qint64 listened = f.history->listenedMs();
    f.service.stop();
    const auto rows = f.rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].listenedMs >= listened);
    CHECK(rows[0].durationMs == 4000);
}

// ---- 同一次播放的寫入順序（PlayRecord） ----

TEST_CASE("AC-30-6：先新增再更新，同一筆改成較長的時間") {
    Table table;
    PlayRecord record;
    CHECK(record.save(table.writer(), event(240000)).value() == 1);
    CHECK(record.save(table.writer(), event(600000)).value() == 1);
    REQUIRE(table.rows.size() == 1);
    CHECK(table.rows[0].listenedMs == 600000);
    CHECK(table.updates == 1);
}

TEST_CASE("AC-30-6：更新先於新增執行時，直接寫入完整的一筆，晚到的新增不重複也不改小") {
    Table table;
    PlayRecord record;
    CHECK(record.save(table.writer(), event(600000)).value() == 1);
    CHECK(record.save(table.writer(), event(240000)).value() == 1);
    REQUIRE(table.rows.size() == 1);
    CHECK(table.rows[0].listenedMs == 600000);
    CHECK(table.rows[0].durationMs == 600000);
    CHECK(table.updates == 0);
}

TEST_CASE("AC-30-6：更新失敗時保留原本的值，之後的更新照樣寫進同一筆") {
    Table table;
    PlayRecord record;
    REQUIRE(record.save(table.writer(), event(240000)).hasValue());
    table.failures = 1;
    CHECK_FALSE(record.save(table.writer(), event(300000)).hasValue());
    CHECK(table.rows[0].listenedMs == 240000);
    CHECK(record.save(table.writer(), event(600000)).value() == 1);
    REQUIRE(table.rows.size() == 1);
    CHECK(table.rows[0].listenedMs == 600000);
}

TEST_CASE("AC-30-6：好幾條執行緒同時寫同一次播放，資料庫裡只有一筆、值是最長的") {
    QTemporaryDir dir(auralis::test::testRoot() + QStringLiteral("/play-record-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("library.db"));
    REQUIRE(auralis::core::migrateDatabase(path).hasValue());
    const auto write = PlayHistory::databaseWriter(path);
    PlayRecord record;
    std::vector<std::thread> threads;
    for (const qint64 ms : {300000, 600000, 240000, 450000}) {
        threads.emplace_back([&record, &write, ms] { (void)record.save(write, event(ms)); });
    }
    for (auto& thread : threads) {
        thread.join();
    }
    const auto rows =
        auralis::test::allRows(path, QStringLiteral("SELECT listened_ms FROM play_events"));
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].at(0).toLongLong() == 600000);
}
