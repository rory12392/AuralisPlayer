// 播放紀錄（AC-30-1）：「算一次播放」的門檻（一半或 4 分鐘）、跳轉與暫停、同一次播放只記一次，
// 以及接上 PlaybackService 後寫入在背景執行緒、寫入失敗不影響播放、寫進 play_events。
#include "../audio/engine_helpers.h"
#include "../audio/signal_writer.h"
#include "../library/migration_test_helpers.h"
#include "library/migrator.h"
#include "playback/play_history.h"
#include "playback/playback_service_impl.h"

#include <auralis/job_runner.h>

#include <catch2/catch_test_macros.hpp>

#include <QCoreApplication>
#include <QDateTime>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>

#include <functional>
#include <map>
#include <mutex>
#include <thread>

using auralis::JobRunner;
using auralis::PlaybackService;
using auralis::TrackRef;
using auralis::core::CaptureBackend;
using auralis::core::OutputRegistryImpl;
using auralis::core::PlaybackServiceImpl;
using auralis::core::PlayCounter;
using auralis::core::PlayEvent;
using auralis::core::PlayHistory;
using auralis::core::ProcessorChainImpl;
using auralis::core::SourceRegistryImpl;
using auralis::test::cd;
using auralis::test::fastCapture;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using State = PlaybackService::State;

namespace {

const TrackRef kTrack{QStringLiteral("D:\\音樂\\A.flac"), 0};

} // namespace

// ---- 門檻與累計（純邏輯） ----

TEST_CASE("AC-30-1：長度的一半算一次；4 分鐘先到時以 4 分鐘為準") {
    CHECK(PlayCounter::thresholdMs(10000) == 5000);
    CHECK(PlayCounter::thresholdMs(480000) == 240000);
    CHECK(PlayCounter::thresholdMs(600000) == 240000);
    PlayCounter counter;
    counter.start(kTrack, 10000);
    CHECK_FALSE(counter.advance(4999));
    CHECK(counter.advance(5000));
    CHECK(counter.listenedMs() == 5000);
}

TEST_CASE("AC-30-1：長度 0 或不知道時只用 4 分鐘門檻") {
    CHECK(PlayCounter::thresholdMs(0) == 240000);
    CHECK(PlayCounter::thresholdMs(-1) == 240000);
    PlayCounter counter;
    counter.start(kTrack, -1);
    CHECK_FALSE(counter.advance(239999));
    CHECK(counter.advance(240000));
}

TEST_CASE("AC-30-1：跳轉後照實際播放的時間算，跳過去的部分不算") {
    PlayCounter counter;
    counter.start(kTrack, 10000);
    CHECK_FALSE(counter.advance(1000));
    counter.rebase(); // 往後跳到 8 秒
    CHECK_FALSE(counter.advance(8000));
    CHECK_FALSE(counter.advance(9000));
    CHECK(counter.listenedMs() == 2000);
    counter.rebase(); // 往回跳到開頭，重聽的照樣算
    CHECK_FALSE(counter.advance(0));
    CHECK(counter.advance(3000));
    CHECK(counter.listenedMs() == 5000);
}

TEST_CASE("AC-30-1：同一次播放只記一次；新的一次（重複單曲、再播一次）重新算") {
    PlayCounter counter;
    counter.start(kTrack, 2000);
    CHECK(counter.advance(1000));
    CHECK_FALSE(counter.advance(1500));
    CHECK_FALSE(counter.advance(2000));
    counter.start(kTrack, 2000);
    CHECK(counter.listenedMs() == 0);
    CHECK_FALSE(counter.advance(999));
    CHECK(counter.advance(1000));
}

TEST_CASE("AC-30-1：沒有開始的播放不累計") {
    PlayCounter counter;
    CHECK_FALSE(counter.advance(300000));
    CHECK(counter.listenedMs() == 0);
}

// ---- 接上 PlaybackService ----

namespace {

class MemoryFactory final : public auralis::ISourceFactory {
public:
    QString name() const override { return QStringLiteral("記憶體"); }
    QStringList extensions() const override { return {QStringLiteral("mem")}; }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>> open(const QString& path) override {
        const auto it = tracks.find(path);
        if (it == tracks.end()) {
            return auralis::Error{QStringLiteral("找不到檔案"), 0, QStringLiteral("open")};
        }
        return std::unique_ptr<auralis::IAudioSource>(
            std::make_unique<MemorySource>(cd(), it->second));
    }
    std::map<QString, QByteArray> tracks;
};

/// 記憶體音源＋Capture 後端（4 倍速）＋播放紀錄；寫入函式記下每一筆（更新時改那一筆）與它在
/// 哪條執行緒跑；給了 write 時用它的結果（寫入失敗）。
struct Fixture {
    explicit Fixture(std::function<auralis::Result<qint64>(const PlayEvent&)> write = {}) {
        if (QCoreApplication::instance() == nullptr) {
            static int argc = 1;
            static char name[] = "auralis_core_tests";
            static char* argv[] = {name, nullptr};
            static QCoreApplication app(argc, argv);
        }
        service.setOutputBackend(std::make_unique<CaptureBackend>(fastCapture()));
        history = std::make_unique<PlayHistory>(
            service, jobs,
            [this, write](const PlayEvent& event,
                          std::optional<qint64> rowId) -> auralis::Result<qint64> {
                const std::lock_guard lock(mutex);
                threads.push_back(QThread::currentThread());
                if (rowId) {
                    events.at(static_cast<std::size_t>(*rowId - 1)) = event;
                    return *rowId;
                }
                events.push_back(event);
                return write ? write(event)
                             : auralis::Result<qint64>(static_cast<qint64>(events.size()));
            });
    }

    TrackRef add(const QString& name, double seconds) {
        const QString path = name + QStringLiteral(".mem");
        factory->tracks[path] = makeNoise(cd(), static_cast<int>(44100 * seconds), 7);
        return TrackRef{path, 0};
    }
    bool drive(const std::function<bool()>& condition, int timeoutMs = 20000) {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        service.waitForStart();
        while (!condition() && std::chrono::steady_clock::now() < deadline) {
            QCoreApplication::processEvents();
            service.poll();
            service.waitForStart();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        QCoreApplication::processEvents();
        return condition();
    }
    std::vector<PlayEvent> recorded() {
        REQUIRE(jobs.waitForDone(10000));
        const std::lock_guard lock(mutex);
        return events;
    }

    std::shared_ptr<MemoryFactory> factory = std::make_shared<MemoryFactory>();
    SourceRegistryImpl sources{factory};
    OutputRegistryImpl outputs{false};
    ProcessorChainImpl processors;
    PlaybackServiceImpl service{sources, outputs, processors, 17};
    // history 解構時還會送出更新、jobs 解構時等它寫完，所以寫入函式用的這三個要最後才拆
    std::mutex mutex;
    std::vector<PlayEvent> events;
    std::vector<QThread*> threads;
    JobRunner jobs;
    std::unique_ptr<PlayHistory> history;
};

} // namespace

TEST_CASE("AC-30-1：播完一首記一筆（身分、長度、已聽時間），寫入在背景執行緒") {
    Fixture f;
    const TrackRef a = f.add(QStringLiteral("A"), 1.0);
    const qint64 before = QDateTime::currentMSecsSinceEpoch();
    f.service.playFrom({a}, 0);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    const auto events = f.recorded();
    REQUIRE(events.size() == 1);
    CHECK(events[0].path == a.path);
    CHECK(events[0].pathKey == auralis::pathKey(a.path));
    CHECK(events[0].subsong == 0);
    CHECK(events[0].durationMs == 1000);
    CHECK(events[0].listenedMs >= 500);
    CHECK(events[0].listenedMs <= 1000);
    CHECK(events[0].playedAt >= before);
    CHECK(events[0].playedAt <= QDateTime::currentMSecsSinceEpoch());
    CHECK(f.threads[0] != QThread::currentThread());
}

TEST_CASE("AC-30-1：暫停不算時間，暫停後繼續是同一次播放，只記一次") {
    Fixture f;
    const TrackRef a = f.add(QStringLiteral("A"), 2.0);
    f.service.playFrom({a}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 600; }));
    f.service.pause();
    REQUIRE(f.service.state() == State::Paused);
    const qint64 pausedAt = f.history->listenedMs();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    QCoreApplication::processEvents();
    CHECK(f.history->listenedMs() == pausedAt);
    CHECK(f.recorded().empty());
    f.service.play();
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    CHECK(f.recorded().size() == 1);
}

TEST_CASE("AC-30-1：跳到快結束的位置時，跳過的部分不算，沒到門檻就不記") {
    Fixture f;
    const TrackRef a = f.add(QStringLiteral("A"), 2.0);
    f.service.playFrom({a}, 0);
    f.service.waitForStart();
    f.service.seek(1800);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    CHECK(f.recorded().empty());
}

TEST_CASE("AC-30-1：重複單曲每播一輪是新的一次，各記一筆") {
    Fixture f;
    const TrackRef a = f.add(QStringLiteral("A"), 0.5);
    f.service.setRepeatMode(PlaybackService::RepeatMode::One);
    f.service.playFrom({a}, 0);
    REQUIRE(f.drive([&] {
        const std::lock_guard lock(f.mutex);
        return f.events.size() >= 3;
    }));
    f.service.stop();
    for (const PlayEvent& event : f.recorded()) {
        CHECK(event.path == a.path);
        CHECK(event.listenedMs >= 250);
        CHECK(event.listenedMs <= 500);
    }
}

TEST_CASE("AC-30-1：寫入失敗只寫日誌，不影響播放，背景工作不算失敗") {
    Fixture f([](const PlayEvent&) -> auralis::Result<qint64> {
        return auralis::Error{QStringLiteral("磁碟已滿"), 0, QStringLiteral("test")};
    });
    QSignalSpy finished(&f.jobs, &JobRunner::finished);
    const TrackRef a = f.add(QStringLiteral("A"), 0.5);
    const TrackRef b = f.add(QStringLiteral("B"), 0.5);
    f.service.playFrom({a, b}, 0);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    // 兩首各試兩次：到門檻時新增，播放結束時因為還沒有那一筆再新增一次（AC-30-6）
    CHECK(f.recorded().size() == 4);
    QCoreApplication::processEvents();
    REQUIRE(finished.count() == 4);
    for (const auto& args : finished) {
        CHECK(args.at(2).value<JobRunner::Outcome>() == JobRunner::Outcome::Succeeded);
    }
    CHECK(f.service.currentEntry()->track.path == b.path);
}

TEST_CASE("AC-30-1：寫進 play_events 一列；長度不知道時 duration_ms 是 NULL") {
    QTemporaryDir dir(auralis::test::testRoot() + QStringLiteral("/play-history-XXXXXX"));
    REQUIRE(dir.isValid());
    // 主程式先建好核心服務（寫入函式）、之後才設資料庫路徑
    QString path;
    const auto write = PlayHistory::databaseWriter(path);
    path = dir.filePath(QStringLiteral("library.db"));
    REQUIRE(auralis::core::migrateDatabase(path).hasValue());
    PlayEvent event{kTrack.path, auralis::pathKey(kTrack.path), 3, 1700000000000, 5000, 10000};
    REQUIRE(write(event, std::nullopt).hasValue());
    event.durationMs = -1;
    event.listenedMs = 200000;
    const auto second = write(event, std::nullopt);
    REQUIRE(second.hasValue());
    // 更新只改那一筆的已聽時間（AC-30-6）
    event.listenedMs = 240000;
    REQUIRE(write(event, second.value()).hasValue());
    const auto rows = auralis::test::allRows(
        path, QStringLiteral("SELECT path, path_key, subsong, played_at, listened_ms, "
                             "duration_ms FROM play_events ORDER BY id"));
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].at(0).toString() == kTrack.path);
    CHECK(rows[0].at(1).toString() == auralis::pathKey(kTrack.path));
    CHECK(rows[0].at(2).toInt() == 3);
    CHECK(rows[0].at(3).toLongLong() == 1700000000000LL);
    CHECK(rows[0].at(4).toLongLong() == 5000);
    CHECK(rows[0].at(5).toLongLong() == 10000);
    CHECK(rows[1].at(4).toLongLong() == 240000);
    CHECK(rows[1].at(5).isNull());
}

TEST_CASE("AC-30-1：沒有資料庫時寫入回傳錯誤，不丟例外") {
    const QString none;
    const auto write = PlayHistory::databaseWriter(none);
    CHECK_FALSE(write(PlayEvent{kTrack.path, kTrack.path, 0, 1, 1, 1}, std::nullopt).hasValue());
}
