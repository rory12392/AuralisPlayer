// 播放中暫緩背景工作的介面端（AC-32-3）：狀態列不顯示被暫緩的工作（JobsController），
// 單例 LowInterference 的項數與更新率上限。用真的 JobRunner，直接呼叫 setDeferring()。
#include "shell/jobs_controller.h"
#include "shell/low_interference_controller.h"

#include <auralis/job_runner.h>

#include <catch2/catch_test_macros.hpp>

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>
#include <QThread>

#include <atomic>

using auralis::JobContext;
using auralis::JobRunner;
using auralis::ui::JobsController;
using auralis::ui::LowInterferenceController;

namespace {

/// 反覆經過檢查點，直到 stop 或被取消。
JobRunner::Function looping(std::atomic<bool>& stop) {
    return [&stop](JobContext& context) {
        context.reportProgress(0.4);
        while (!stop && !context.isCancelled()) {
            context.waitWhileDeferred();
            QThread::msleep(1);
        }
    };
}

} // namespace

TEST_CASE("AC-32-3：被留住的工作不顯示在狀態列，恢復後過 300 毫秒才顯示") {
    std::atomic<bool> stop{false};
    JobRunner runner;
    JobsController jobs(runner);
    runner.setDeferring(true);
    runner.submit(QStringLiteral("補齊位元率與加入時間"), looping(stop),
                  JobRunner::JobClass::DeferWhilePlaying);
    QTest::qWait(JobsController::kShowDelayMs * 2);
    CHECK_FALSE(jobs.active());

    // 使用者的工作照常顯示，被暫緩的不算在「＋n 個」裡
    const auto user = runner.submit(QStringLiteral("計算 ReplayGain"), looping(stop));
    CHECK(QTest::qWaitFor([&] { return jobs.active(); }, 5000));
    CHECK(jobs.name() == QStringLiteral("計算 ReplayGain"));
    CHECK(jobs.moreCount() == 0);
    runner.cancel(user);
    CHECK(QTest::qWaitFor([&] { return !jobs.active(); }, 5000));

    QElapsedTimer sinceResume;
    sinceResume.start();
    runner.setDeferring(false);
    CHECK_FALSE(jobs.active());
    CHECK(QTest::qWaitFor([&] { return jobs.active(); }, 5000));
    CHECK(sinceResume.elapsed() >= JobsController::kShowDelayMs - 20); // 計時器可能早幾毫秒
    CHECK(jobs.name() == QStringLiteral("補齊位元率與加入時間"));
    stop = true;
    CHECK(QTest::qWaitFor([&] { return !jobs.active(); }, 5000));
}

TEST_CASE("AC-32-3：顯示中的工作停在檢查點後從狀態列消失，恢復後再出現") {
    std::atomic<bool> stop{false};
    JobRunner runner;
    JobsController jobs(runner);
    runner.submit(QStringLiteral("補齊位元率與加入時間"), looping(stop),
                  JobRunner::JobClass::DeferWhilePlaying);
    REQUIRE(QTest::qWaitFor([&] { return jobs.active(); }, 5000));
    runner.setDeferring(true);
    CHECK(QTest::qWaitFor([&] { return !jobs.active(); }, 5000));

    // 300 毫秒內又暫緩：之前的計時作廢，不會冒出來
    runner.setDeferring(false);
    QTest::qWait(50);
    runner.setDeferring(true);
    QTest::qWait(JobsController::kShowDelayMs * 2);
    CHECK_FALSE(jobs.active());

    runner.setDeferring(false);
    CHECK(QTest::qWaitFor([&] { return jobs.active(); }, 5000));
    CHECK(jobs.progress() == 0.4); // 進度接著之前的
    stop = true;
    CHECK(QTest::qWaitFor([&] { return !jobs.active(); }, 5000));
}

TEST_CASE("AC-32-3：LowInterference 一次設好暫緩與更新率上限，項數跟著 JobRunner") {
    std::atomic<bool> stop{false};
    JobRunner runner;
    LowInterferenceController controller(runner);
    QSignalSpy counts(&controller, &LowInterferenceController::deferredCountChanged);
    QSignalSpy limits(&controller, &LowInterferenceController::frameRateLimitChanged);
    CHECK(controller.deferredCount() == 0);
    CHECK(controller.frameRateLimit() == 0);

    // 一個在跑（停在檢查點）、一個還沒開始
    const auto running =
        runner.submit(QStringLiteral("一"), looping(stop), JobRunner::JobClass::DeferWhilePlaying);
    controller.setDeferring(true);
    controller.setDeferring(true); // 重複設不重複通知
    CHECK(controller.frameRateLimit() == 30);
    CHECK(limits.size() == 1);
    runner.submit(QStringLiteral("二"), looping(stop), JobRunner::JobClass::DeferWhilePlaying);
    CHECK(QTest::qWaitFor([&] { return controller.deferredCount() == 2; }, 5000));
    CHECK(counts.size() >= 1);

    runner.cancel(running);
    CHECK(controller.deferredCount() == 1);

    controller.setDeferring(false);
    CHECK(controller.deferredCount() == 0);
    CHECK(controller.frameRateLimit() == 0);
    CHECK(limits.size() == 2);
    // 工作執行緒排隊來的舊通知不會把項數改回去
    QTest::qWait(100);
    CHECK(controller.deferredCount() == 0);
    stop = true;
}
