// JobRunner：播放中暫緩背景工作（AC-32-3）。這裡直接呼叫 setDeferring()，不經設定與播放狀態。
#include <auralis/job_gate.h>
#include <auralis/job_runner.h>

#include <catch2/catch_test_macros.hpp>

#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QMutex>
#include <QSemaphore>
#include <QThread>

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

using auralis::JobContext;
using auralis::JobGate;
using auralis::JobRunner;
using JobClass = JobRunner::JobClass;

namespace {

bool waitUntil(const std::function<bool()>& condition, int msecs = 10000) {
    const QDeadlineTimer deadline(msecs);
    while (!condition()) {
        if (deadline.hasExpired()) {
            return false;
        }
        QThread::msleep(1);
    }
    return true;
}

/// 記下 finished（在工作執行緒直接記）。
struct Finished {
    QMutex mutex;
    std::vector<quint64> ids;
    std::vector<JobRunner::Outcome> outcomes;

    explicit Finished(JobRunner& runner) {
        QObject::connect(
            &runner, &JobRunner::finished, &runner,
            [this](quint64 id, const QString&, JobRunner::Outcome outcome, const QString&) {
                const QMutexLocker lock(&mutex);
                ids.push_back(id);
                outcomes.push_back(outcome);
            },
            Qt::DirectConnection);
    }
    size_t count() {
        const QMutexLocker lock(&mutex);
        return ids.size();
    }
};

/// 反覆經過檢查點，直到 stop 或被取消。
struct Looping {
    std::atomic<int> runs{0};
    std::atomic<int> rounds{0};
    std::atomic<bool> stop{false};

    JobRunner::Function function() {
        return [this](JobContext& context) {
            ++runs;
            while (!stop) {
                context.waitWhileDeferred();
                if (context.isCancelled()) {
                    return;
                }
                ++rounds;
                QThread::usleep(50);
            }
        };
    }
};

} // namespace

TEST_CASE("AC-32-3：暫緩時交來的自動工作留住不開始，一般工作照常；恢復時照編號順序執行") {
    JobRunner runner(1);
    Finished finished(runner);
    std::vector<quint64> submitted;
    std::vector<std::pair<quint64, bool>> changes;
    std::vector<int> counts;
    QObject::connect(&runner, &JobRunner::submitted,
                     [&](quint64 id, const QString&) { submitted.push_back(id); });
    QObject::connect(&runner, &JobRunner::deferredChanged,
                     [&](quint64 id, bool deferred) { changes.emplace_back(id, deferred); });
    QObject::connect(&runner, &JobRunner::deferredCountChanged,
                     [&](int count) { counts.push_back(count); });
    std::atomic<int> ran{0};
    const auto work = [&ran](JobContext&) {
        ++ran;
    };

    runner.setDeferring(true);
    const auto first = runner.submit(QStringLiteral("自動一"), work, JobClass::DeferWhilePlaying);
    const auto second = runner.submit(QStringLiteral("自動二"), work, JobClass::DeferWhilePlaying);
    const auto normal = runner.submit(QStringLiteral("使用者"), work);
    CHECK(submitted == std::vector<quint64>{first, second, normal}); // 照常馬上發
    REQUIRE(waitUntil([&] { return finished.count() == 1; }));
    CHECK(finished.ids == std::vector<quint64>{normal});
    CHECK(ran == 1);
    CHECK(runner.isDeferred(first));
    CHECK(runner.isDeferred(second));
    CHECK_FALSE(runner.isDeferred(normal));
    CHECK(runner.deferredCount() == 2);
    CHECK_FALSE(runner.waitForDone(1000)); // 被留住的還沒做完

    runner.setDeferring(false);
    CHECK(runner.deferredCount() == 0);
    REQUIRE(runner.waitForDone(10000));
    CHECK(finished.ids == std::vector<quint64>{normal, first, second});
    CHECK(ran == 3);
    CHECK(changes == std::vector<std::pair<quint64, bool>>{
                         {first, true}, {second, true}, {first, false}, {second, false}});
    CHECK(counts == std::vector<int>{1, 2, 0});
}

TEST_CASE("AC-32-3：已經在執行緒池排隊的自動工作，輪到時正在暫緩就放回去，不發 finished") {
    JobRunner runner(1);
    Finished finished(runner);
    QSemaphore release;
    runner.submit(QStringLiteral("占住"), [&](JobContext&) { release.acquire(); });
    std::atomic<int> ran{0};
    const auto id = runner.submit(
        QStringLiteral("自動"), [&](JobContext&) { ++ran; }, JobClass::DeferWhilePlaying);
    runner.setDeferring(true);
    CHECK_FALSE(runner.isDeferred(id)); // 還在排隊
    release.release();
    REQUIRE(waitUntil([&] { return runner.isDeferred(id); }));
    CHECK(ran == 0);
    CHECK(finished.count() == 1);

    runner.setDeferring(false);
    REQUIRE(runner.waitForDone(10000));
    CHECK(ran == 1);
    CHECK(finished.count() == 2);
}

TEST_CASE("AC-32-3：在跑的自動工作停在檢查點，不佔執行緒池的名額，恢復後接著做") {
    JobRunner runner(1);
    Finished finished(runner);
    Looping loop;
    const auto id =
        runner.submit(QStringLiteral("自動"), loop.function(), JobClass::DeferWhilePlaying);
    REQUIRE(waitUntil([&] { return loop.rounds > 0; }));
    runner.setDeferring(true);
    REQUIRE(waitUntil([&] { return runner.isDeferred(id); }));
    CHECK(runner.deferredCount() == 1);
    const int stoppedAt = loop.rounds;

    // 池子只有一條：停住的不讓出名額的話，這個工作永遠輪不到
    std::atomic<bool> other{false};
    runner.submit(QStringLiteral("使用者"), [&](JobContext&) { other = true; });
    CHECK(waitUntil([&] { return other.load(); }));
    CHECK(loop.rounds == stoppedAt);

    runner.setDeferring(false);
    CHECK_FALSE(runner.isDeferred(id));
    CHECK(waitUntil([&] { return loop.rounds > stoppedAt; }));
    loop.stop = true;
    REQUIRE(runner.waitForDone(10000));
    CHECK(loop.runs == 1);
    CHECK(finished.count() == 2);
}

TEST_CASE("AC-32-3：一般工作與沒有暫緩時，檢查點馬上返回") {
    JobRunner runner(2);
    std::atomic<int> passed{0};
    const auto work = [&](JobContext& context) {
        context.waitWhileDeferred();
        ++passed;
    };
    runner.submit(QStringLiteral("自動"), work, JobClass::DeferWhilePlaying);
    REQUIRE(runner.waitForDone(10000));
    runner.setDeferring(true);
    runner.submit(QStringLiteral("使用者"), work);
    REQUIRE(runner.waitForDone(10000));
    CHECK(passed == 2);
}

TEST_CASE("AC-32-3：shouldDefer 只問要不要暫緩，不會停住；一般工作、取消、promote 後都是 false") {
    JobRunner runner(2);
    std::atomic<bool> stop{false};
    std::atomic<bool> automatic{false};
    std::atomic<bool> normal{false};
    std::atomic<int> rounds{0};
    const auto watch = [&](std::atomic<bool>& seen) {
        return [&](JobContext& context) {
            while (!stop) {
                seen = context.shouldDefer();
                ++rounds;
                QThread::usleep(50);
            }
        };
    };
    const auto id =
        runner.submit(QStringLiteral("自動"), watch(automatic), JobClass::DeferWhilePlaying);
    runner.submit(QStringLiteral("使用者"), watch(normal));
    const auto settle = [&] {
        const int before = rounds;
        return waitUntil([&] { return rounds > before + 10; });
    };
    REQUIRE(settle());
    CHECK_FALSE(automatic);

    runner.setDeferring(true);
    CHECK(waitUntil([&] { return automatic.load(); }));
    REQUIRE(settle());
    CHECK_FALSE(normal);
    CHECK(runner.deferredCount() == 0); // 只是問，沒有停住
    runner.setDeferring(false);
    CHECK(waitUntil([&] { return !automatic; }));

    runner.setDeferring(true);
    CHECK(waitUntil([&] { return automatic.load(); }));
    SECTION("取消") {
        runner.cancel(id);
    }
    SECTION("promote") {
        runner.promote(id);
    }
    CHECK(waitUntil([&] { return !automatic; }));
    stop = true;
    REQUIRE(runner.waitForDone(10000));
}

TEST_CASE("AC-32-3：取消被暫緩的工作時馬上放行，函式仍執行一次、以已取消結束") {
    JobRunner runner(1);
    Finished finished(runner);
    Looping loop;
    SECTION("還沒開始的") {
        runner.setDeferring(true);
        const auto id =
            runner.submit(QStringLiteral("自動"), loop.function(), JobClass::DeferWhilePlaying);
        REQUIRE(runner.isDeferred(id));
        runner.cancel(id);
        CHECK_FALSE(runner.isDeferred(id));
    }
    SECTION("停在檢查點的") {
        const auto id =
            runner.submit(QStringLiteral("自動"), loop.function(), JobClass::DeferWhilePlaying);
        REQUIRE(waitUntil([&] { return loop.rounds > 0; }));
        runner.setDeferring(true);
        REQUIRE(waitUntil([&] { return runner.isDeferred(id); }));
        runner.cancelAll();
        CHECK_FALSE(runner.isDeferred(id));
    }
    // 仍在暫緩中
    REQUIRE(runner.waitForDone(10000));
    CHECK(loop.runs == 1);
    CHECK(finished.outcomes == std::vector<JobRunner::Outcome>{JobRunner::Outcome::Cancelled});
}

TEST_CASE("AC-32-3：promote 後不再被暫緩；已經結束或不存在的編號不做事") {
    JobRunner runner(1);
    Finished finished(runner);
    Looping loop;
    quint64 id = 0;
    SECTION("還沒開始的") {
        runner.setDeferring(true);
        id = runner.submit(QStringLiteral("自動"), loop.function(), JobClass::DeferWhilePlaying);
        runner.promote(id);
    }
    SECTION("停在檢查點的") {
        id = runner.submit(QStringLiteral("自動"), loop.function(), JobClass::DeferWhilePlaying);
        REQUIRE(waitUntil([&] { return loop.rounds > 0; }));
        runner.setDeferring(true);
        REQUIRE(waitUntil([&] { return runner.isDeferred(id); }));
        runner.promote(id);
    }
    const int before = loop.rounds;
    CHECK(waitUntil([&] { return loop.rounds > before + 5; })); // 經過好幾個檢查點都沒停
    CHECK(runner.deferredCount() == 0);
    loop.stop = true;
    REQUIRE(runner.waitForDone(10000));

    int signalCount = 0;
    QObject::connect(&runner, &JobRunner::deferredCountChanged, [&](int) { ++signalCount; });
    runner.promote(id);
    runner.promote(9999);
    runner.cancel(id);
    REQUIRE(runner.waitForDone(10000));
    CHECK(loop.runs == 1);
    CHECK(finished.count() == 1);
    CHECK(signalCount == 0);
}

TEST_CASE("AC-32-3：快速來回切換暫緩，每個工作仍剛好執行一次，最後沒有工作被留住") {
    JobRunner runner(3);
    Finished finished(runner);
    constexpr size_t kJobs = 60;
    std::array<std::atomic<int>, kJobs> runs{};
    size_t next = 0;
    for (int i = 0; i < 3000; ++i) {
        runner.setDeferring(i % 2 == 0);
        if (i % 50 == 0 && next < kJobs) {
            auto& count = runs[next++];
            runner.submit(
                QStringLiteral("自動"),
                [&count](JobContext& context) {
                    ++count;
                    for (int step = 0; step < 20; ++step) {
                        context.waitWhileDeferred();
                        QThread::usleep(10);
                    }
                },
                JobClass::DeferWhilePlaying);
        }
    }
    REQUIRE(next == kJobs);
    runner.setDeferring(false);
    REQUIRE(runner.waitForDone(30000));
    CHECK(runner.deferredCount() == 0);
    CHECK(finished.count() == kJobs);
    for (const auto& count : runs) {
        CHECK(count == 1);
    }
}

TEST_CASE("AC-32-3：取消和恢復接連發生（兩種順序），工作剛好執行一次而且不會卡住") {
    JobRunner runner(2);
    Finished finished(runner);
    constexpr int kRounds = 400;
    for (int i = 0; i < kRounds; ++i) {
        Looping loop;
        // 一半是還沒開始就被留住，一半是正在跑、可能剛好走到檢查點
        const bool held = i % 2 == 0;
        runner.setDeferring(held);
        const auto id =
            runner.submit(QStringLiteral("自動"), loop.function(), JobClass::DeferWhilePlaying);
        runner.setDeferring(true);
        if (i % 4 < 2) {
            runner.cancel(id);
            runner.setDeferring(false);
        } else {
            runner.setDeferring(false);
            runner.cancel(id);
        }
        REQUIRE(runner.waitForDone(10000));
        REQUIRE(loop.runs == 1);
        REQUIRE(finished.count() == static_cast<size_t>(i + 1));
    }
}

TEST_CASE("AC-32-3：暫緩中關程式，被留住與停在檢查點的都放行並執行一次") {
    Looping parked;
    Looping held;
    QElapsedTimer elapsed;
    {
        JobRunner runner(1);
        const auto id =
            runner.submit(QStringLiteral("停住"), parked.function(), JobClass::DeferWhilePlaying);
        REQUIRE(waitUntil([&] { return parked.rounds > 0; }));
        runner.setDeferring(true);
        REQUIRE(waitUntil([&] { return runner.isDeferred(id); }));
        runner.submit(QStringLiteral("留住"), held.function(), JobClass::DeferWhilePlaying);
        REQUIRE(runner.deferredCount() == 2);
        elapsed.start();
    }
    CHECK(elapsed.elapsed() < 5000);
    CHECK(parked.runs == 1);
    CHECK(held.runs == 1);
}

TEST_CASE("AC-32-3：暫緩中模組停止（先取消再關閘門），不會等到逾時") {
    JobRunner runner(1);
    const auto gate = std::make_shared<JobGate>();
    std::atomic<int> rounds{0};
    const auto work = [gate, &rounds](JobContext& context) {
        const JobGate::Pass pass(*gate);
        if (!pass) {
            return;
        }
        while (!context.isCancelled()) {
            ++rounds;
            context.waitWhileDeferred();
        }
    };
    const auto parked = runner.submit(QStringLiteral("停住"), work, JobClass::DeferWhilePlaying);
    REQUIRE(waitUntil([&] { return rounds > 0; }));
    runner.setDeferring(true);
    REQUIRE(waitUntil([&] { return runner.isDeferred(parked); }));
    const auto held = runner.submit(QStringLiteral("留住"), work, JobClass::DeferWhilePlaying);

    QElapsedTimer elapsed;
    elapsed.start();
    runner.cancel(parked);
    runner.cancel(held);
    CHECK(gate->close(7000));
    CHECK(elapsed.elapsed() < 3000);
    CHECK(runner.waitForDone(10000));
}
