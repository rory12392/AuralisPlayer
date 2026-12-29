// 「無法播放」的通知等真的換過開不了的那首才發（T-252）：下一首提早約 30 秒準備，
// 發現開不了時目前這首還在播。清單上的標記照舊馬上標。
// 時機由裝置放行的樣本框數決定（grantedFrames），和電腦忙不忙無關。
#include "next_track_fixture.h"

#include <catch2/catch_test_macros.hpp>

namespace {

/// a、b、c 開得了，x、y 開不了。
struct SkipFixture : NextFixture {
    const TrackRef a = add("a", 1.5);
    const TrackRef b = add("b", 1.5);
    const TrackRef c = add("c", 1.5);
    const TrackRef x = add("x", 0.5, true);
    const TrackRef y = add("y", 0.5, true);

    /// 從頭播 list，停在還在聽第一首，而後面開不了的都已經標好。
    void playUntilMarked(const QList<TrackRef>& list, int marks) {
        f.device("a").grantedFrames = 44100 / 4;
        f.service.playFrom(list, 0);
        f.service.waitForStart();
        REQUIRE(f.drive([&] { return marked() == marks; }));
        CHECK(f.service.state() == State::Playing);
        CHECK(f.service.currentIndex() == 0);
        CHECK(skipped.isEmpty()); // 還在播第一首：只標記，不通知
    }
    int marked() const {
        int count = 0;
        for (const auto& entry : f.service.queue()) {
            count += entry.unplayable ? 1 : 0;
        }
        return count;
    }
    /// 不限制裝置，等換到第 count 首。
    void playUntil(int count) {
        f.device("a").grantedFrames = -1;
        REQUIRE(f.drive([&] { return played.size() >= count; }));
    }
    quint64 idAt(int index) const { return f.service.queue().at(index).id; }
};

} // namespace

TEST_CASE("AC-01-3（T-252）：下一首開不了，還在播上一首時只標記，換曲時才通知一次") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.x, n.b, n.c}, 1);
    n.playUntil(2);
    CHECK(n.skipped == QStringList{n.x.path});
    REQUIRE(n.untilStopped());
    CHECK(n.played == QStringList{n.a.path, n.b.path, n.c.path});
    CHECK(n.skipped == QStringList{n.x.path});
    CHECK(n.f.device("a").opens == 1);
}

TEST_CASE("AC-01-3（T-252）：連續兩首開不了，換曲時照順序各通知一次") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.y, n.x, n.b}, 2);
    n.playUntil(2);
    CHECK(n.skipped == QStringList{n.y.path, n.x.path});
    REQUIRE(n.untilStopped());
    CHECK(n.skipped == QStringList{n.y.path, n.x.path});
}

TEST_CASE("AC-01-3（T-252）：開不了的是最後一首，播到佇列結束時通知一次") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.x}, 1);
    QStringList atStop;
    QObject::connect(&n.f.service, &PlaybackService::stateChanged, &n.f.service,
                     [&] { atStop = n.skipped; });
    n.f.device("a").grantedFrames = -1;
    REQUIRE(n.untilStopped());
    CHECK(atStop == QStringList{n.x.path});
    CHECK(n.skipped == QStringList{n.x.path});
    CHECK(n.played == QStringList{n.a.path});
}

TEST_CASE("AC-01-3（T-252）：還沒換曲就撤回重問，真的跳過它的那次才通知，而且只有一次") {
    SkipFixture n;
    SECTION("移出它後面的那首：直接跳到更後面的，換曲時通知一次") {
        n.playUntilMarked({n.a, n.x, n.b, n.c}, 1);
        n.f.service.remove({n.idAt(2)});
        n.playUntil(2);
        CHECK(n.skipped == QStringList{n.x.path});
        REQUIRE(n.untilStopped());
        CHECK(n.played == QStringList{n.a.path, n.c.path});
    }
    SECTION("接著播放別首：換到那首時沒有跳過它，之後才通知") {
        n.playUntilMarked({n.a, n.x, n.b}, 1);
        n.f.service.enqueueNext({n.c});
        n.playUntil(2);
        CHECK(n.skipped.isEmpty());
        REQUIRE(n.untilStopped());
        CHECK(n.played == QStringList{n.a.path, n.c.path, n.b.path});
    }
    CHECK(n.skipped == QStringList{n.x.path});
    CHECK(n.files->opens(n.x) == 1);
}

TEST_CASE("AC-01-3（T-252）：換曲前按停止、選別首，不通知也不補發") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.x, n.b, n.c}, 1);
    SECTION("停止") {
        n.f.service.stop();
        n.f.drive([] { return false; }, 100);
        CHECK(n.skipped.isEmpty());
    }
    n.f.device("a").grantedFrames = -1;
    n.f.service.playAt(2);
    REQUIRE(n.untilStopped());
    CHECK(n.played == QStringList{n.a.path, n.b.path, n.c.path});
    CHECK(n.skipped.isEmpty());
}

TEST_CASE("AC-01-3（T-252）：換曲前取代整個佇列，舊佇列的通知不留到新的") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.x, n.b}, 1);
    n.f.device("a").grantedFrames = -1;
    n.f.service.playFrom({n.b, n.c}, 0);
    REQUIRE(n.untilStopped());
    CHECK(n.skipped.isEmpty());
}

TEST_CASE("AC-01-3（T-252）：按「下一首」、移出正在播的而越過開不了的那首，當下通知一次") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.x, n.b, n.c}, 1);
    n.f.device("a").grantedFrames = -1;
    SECTION("下一首") {
        n.f.service.next();
    }
    SECTION("移出正在播的") {
        n.f.service.remove({n.idAt(0)});
    }
    CHECK(n.skipped == QStringList{n.x.path});
    REQUIRE(n.untilStopped());
    CHECK(n.played == QStringList{n.a.path, n.b.path, n.c.path});
    CHECK(n.skipped == QStringList{n.x.path});
}

TEST_CASE("AC-01-3（T-252）：移出正在播的時一起移出開不了的那首，不通知") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.x, n.b}, 1);
    n.f.device("a").grantedFrames = -1;
    n.f.service.remove({n.idAt(0), n.idAt(1)});
    REQUIRE(n.untilStopped());
    CHECK(n.skipped.isEmpty());
}

TEST_CASE("AC-01-3（T-252）：換曲前暫停再繼續、換輸出，當下不通知，換曲時仍通知一次") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.x, n.b}, 1);
    SECTION("暫停再繼續") {
        n.f.service.pause();
        REQUIRE(n.f.service.state() == State::Paused);
        n.f.service.play();
        n.f.service.waitForStart();
    }
    SECTION("換輸出") {
        REQUIRE(n.f.service.switchOutput(n.f.choice("b")));
    }
    REQUIRE(n.f.service.state() == State::Playing);
    CHECK(n.skipped.isEmpty());
    n.f.device("a").grantedFrames = -1;
    REQUIRE(n.f.drive([&] { return n.played.contains(n.b.path); }));
    CHECK(n.skipped == QStringList{n.x.path});
    REQUIRE(n.untilStopped());
    CHECK(n.skipped == QStringList{n.x.path});
    CHECK(n.files->opens(n.x) == 1);
}

TEST_CASE("AC-01-3（T-252）：手動選的那首開不了，馬上通知一次，之後不再補發") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.x, n.b}, 1);
    n.f.device("a").grantedFrames = -1;
    n.f.service.playAt(1);
    n.f.service.waitForStart();
    CHECK(n.skipped == QStringList{n.x.path});
    CHECK(n.f.service.currentIndex() == 2);
    REQUIRE(n.untilStopped());
    CHECK(n.skipped == QStringList{n.x.path});
}

TEST_CASE("AC-01-3（T-252）：開不了的那首換曲前被移出佇列，不通知") {
    SkipFixture n;
    n.playUntilMarked({n.a, n.x, n.b}, 1);
    n.f.service.remove({n.idAt(1)});
    n.f.device("a").grantedFrames = -1;
    REQUIRE(n.untilStopped());
    CHECK(n.played == QStringList{n.a.path, n.b.path});
    CHECK(n.skipped.isEmpty());
}
