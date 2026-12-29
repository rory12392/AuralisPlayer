// 播放活動（US-32）：進入播放立刻為真，離開播放過了指定時間才為假。
// 計時只在事件迴圈裡到期，所以「還沒到期」的檢查不跑事件迴圈，不受電腦快慢影響。
#include "playback/playback_activity.h"

#include "test_qt_app.h"
#include "ui/fake_playback_service.h"

#include <catch2/catch_test_macros.hpp>

#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>

using namespace std::chrono_literals;
using auralis::core::PlaybackActivity;
using auralis::test::ensureQtApp;
using auralis::test::FakePlaybackService;

namespace {

struct Rig {
    Rig() {
        ensureQtApp("auralis_core_tests");
        playback.reset(3, 0);
    }
    FakePlaybackService playback;
};

} // namespace

TEST_CASE("AC-32-4：開始播放立刻為真，暫停或停止過了指定時間才為假") {
    Rig rig;
    PlaybackActivity activity(rig.playback, 100ms);
    QSignalSpy changed(&activity, &PlaybackActivity::activeChanged);
    CHECK_FALSE(activity.active());

    for (const bool stop : {false, true}) {
        INFO((stop ? "停止" : "暫停"));
        changed.clear();
        rig.playback.play();
        CHECK(activity.active());
        CHECK(changed.count() == 1);

        QElapsedTimer sinceLeft;
        sinceLeft.start();
        stop ? rig.playback.stop() : rig.playback.pause();
        CHECK(activity.active());
        REQUIRE(QTest::qWaitFor([&] { return !activity.active(); }, 10000));
        // Qt 的一般計時器可以提早 5%
        CHECK(sinceLeft.elapsed() >= 90);
        CHECK(changed.count() == 2);
        CHECK_FALSE(changed.last().first().toBool());
    }
}

TEST_CASE("AC-32-4：指定時間內又開始播放就不變假，計時取消") {
    Rig rig;
    PlaybackActivity activity(rig.playback, 50ms);
    rig.playback.play();
    QSignalSpy changed(&activity, &PlaybackActivity::activeChanged);
    rig.playback.pause();
    rig.playback.play();
    QTest::qWait(200);
    CHECK(activity.active());
    CHECK(changed.isEmpty());
}

TEST_CASE("AC-32-4：暫停之後再按停止，從暫停起算、不重新計時") {
    Rig rig;
    PlaybackActivity activity(rig.playback, 2000ms);
    rig.playback.play();
    QElapsedTimer sincePause;
    sincePause.start();
    rig.playback.pause();
    QTest::qWait(1000);
    REQUIRE(activity.active());
    QElapsedTimer sinceStop;
    sinceStop.start();
    rig.playback.stop();
    REQUIRE(QTest::qWaitFor([&] { return !activity.active(); }, 10000));
    CHECK(sincePause.elapsed() >= 1900);
    // 停止時重新計時的話至少是 1900
    CHECK(sinceStop.elapsed() < 1900);
}

TEST_CASE("AC-32-4：沒播過時暫停、停止不發訊號；建立時已經在播就是真") {
    Rig rig;
    {
        PlaybackActivity activity(rig.playback, 0ms);
        QSignalSpy changed(&activity, &PlaybackActivity::activeChanged);
        rig.playback.pause();
        rig.playback.stop();
        QTest::qWait(20);
        CHECK(changed.isEmpty());
    }
    rig.playback.play();
    const PlaybackActivity later(rig.playback, 0ms);
    CHECK(later.active());
}
