// 還在聽 A、解碼已經到 B 而且已經要了「再下一首」C 時改佇列（T-252）：引擎手上還沒寫進緩衝的那首
// 和佇列不符就撤回，照樣無縫；相符時不重開檔案。
// 時機由裝置放行的樣本框數決定（grantedFrames），和電腦忙不忙無關。
#include "next_track_fixture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace {

/// A 1 秒、其他 2 秒（比緩衝的 0.74 秒長）。
struct WithdrawFixture : NextFixture {
    const TrackRef a = add("a", 1.0);
    const TrackRef b = add("b", 2.0);
    const TrackRef c = add("c", 2.0);
    const TrackRef d = add("d", 2.0);

    /// 裝置只放行到 seconds 秒（從開始播放算）；負的是不限制。
    void grantTo(double seconds) {
        f.device("a").grantedFrames = seconds < 0 ? -1 : static_cast<qint64>(44100 * seconds);
    }
    /// 播 A、B、C、D，停在還在聽 A（送出不到 0.6 秒），而解碼已經到 B、C 已經開好。
    void playUntilAskedTwice() {
        grantTo(0.6);
        f.service.playFrom({a, b, c, d}, 0);
        f.service.waitForStart();
        REQUIRE(f.service.state() == State::Playing);
        REQUIRE(waitUntil([&] { return files->opens(c) == 1; }));
        f.service.poll();
        REQUIRE(f.service.currentIndex() == 0);
    }
    /// 放行到聽得到 B（換曲一定被看到），再不限制。
    void playOn() {
        grantTo(1.5);
        REQUIRE(f.drive([&] { return played.size() > 1; }));
        grantTo(-1);
    }
    bool sent(const QByteArray& expected) const {
        return startsWithThenSilence(f.factory->last->capture().captured(), expected);
    }
    quint64 idAt(int index) const { return f.service.queue().at(index).id; }
};

} // namespace

TEST_CASE("AC-11-2（T-252）：還在聽 A、已經要了 C 時移出 C，C 不出聲，A、B、D 無縫") {
    WithdrawFixture n;
    n.playUntilAskedTwice();
    n.f.service.remove({n.idAt(2)});
    n.playOn();
    REQUIRE(n.untilStopped());
    CHECK(n.sent(n.data(n.a) + n.data(n.b) + n.data(n.d)));
    CHECK(n.f.device("a").opens == 1);
    CHECK(n.played == QStringList{n.a.path, n.b.path, n.d.path});
    CHECK(n.files->opens(n.b) == 1);
    CHECK(n.files->opens(n.c) == 1);
    CHECK(n.files->opens(n.d) == 1);
    CHECK(waitUntil([&] { return n.files->count.balanced(); }));
}

TEST_CASE("AC-11-2（T-252）：還在聽 A、已經要了 C 時把 D 排到 C 前面，A、B、D、C 無縫") {
    WithdrawFixture n;
    n.playUntilAskedTwice();
    n.f.service.move(3, 2);
    n.playOn();
    REQUIRE(n.untilStopped());
    CHECK(n.sent(n.data(n.a) + n.data(n.b) + n.data(n.d) + n.data(n.c)));
    CHECK(n.f.device("a").opens == 1);
    CHECK(n.played == QStringList{n.a.path, n.b.path, n.d.path, n.c.path});
    CHECK(n.files->opens(n.d) == 1);
    CHECK(n.files->opens(n.c) == 2); // 撤回的那次，與 D 之後的那次
}

TEST_CASE("AC-11-2（T-252）：還在聽 A 時「接著播放」X，B 已經在緩衝裡撤不回來，照佇列從 X 重來") {
    WithdrawFixture n;
    const TrackRef x = n.add("x", 2.0);
    n.playUntilAskedTwice();
    n.f.service.enqueueNext({x});
    n.playOn();
    REQUIRE(n.f.service.currentEntry());
    CHECK(n.f.service.currentEntry()->track.path == x.path);
    REQUIRE(n.untilStopped());
    CHECK(n.f.device("a").opens == 2);
    CHECK(n.played == QStringList{n.a.path, x.path, n.b.path, n.c.path, n.d.path});
    CHECK(n.sent(n.data(x) + n.data(n.b) + n.data(n.c) + n.data(n.d)));
}

TEST_CASE("AC-11-2（T-252）：聽到 B、已經要了 C 時「接著播放」X，A、B、X、C、D 無縫") {
    WithdrawFixture n;
    const TrackRef x = n.add("x", 1.0);
    n.playUntilAskedTwice();
    n.grantTo(1.5);
    REQUIRE(n.f.drive([&] { return n.played.size() == 2; }));
    n.f.service.enqueueNext({x});
    n.grantTo(-1);
    REQUIRE(n.untilStopped());
    CHECK(n.sent(n.data(n.a) + n.data(n.b) + n.data(x) + n.data(n.c) + n.data(n.d)));
    CHECK(n.f.device("a").opens == 1);
    CHECK(n.files->opens(x) == 1);
    CHECK(n.files->opens(n.c) == 2);
}

TEST_CASE("AC-11-2（T-252）：再下一首沒變的改動不重開檔案") {
    WithdrawFixture n;
    const TrackRef x = n.add("x", 1.0);
    n.playUntilAskedTwice();
    n.f.service.enqueueLast({x});    // A B C D X
    n.f.service.remove({n.idAt(3)}); // A B C X
    n.f.service.enqueueLast({n.d});  // A B C X D
    n.f.service.move(4, 3);          // A B C D X
    n.f.service.setRepeatMode(RepeatMode::All);
    n.f.service.setRepeatMode(RepeatMode::Off);
    n.playOn();
    REQUIRE(n.untilStopped());
    CHECK(n.sent(n.data(n.a) + n.data(n.b) + n.data(n.c) + n.data(n.d) + n.data(x)));
    CHECK(n.f.device("a").opens == 1);
    for (const TrackRef& track : {n.a, n.b, n.c, n.d, x}) {
        CAPTURE(track.path);
        CHECK(n.files->opens(track) == 1);
    }
}

TEST_CASE("AC-11-2（T-252）：重新開始播放之後改佇列，照新的下一首判斷，不多開檔案") {
    WithdrawFixture n;
    const TrackRef x = n.add("x", 1.0);
    n.playUntilAskedTwice(); // 最近一次是接在 B 後面要的 C
    n.f.service.playAt(2);
    n.f.service.waitForStart();
    REQUIRE(waitUntil([&] { return n.files->opens(n.d) == 1; }));
    // B 之後不再是 C，但 C 之後仍然是 D
    n.f.service.remove({n.idAt(1)});
    n.f.service.enqueueLast({x});
    n.grantTo(-1);
    REQUIRE(n.untilStopped());
    CHECK(n.sent(n.data(n.c) + n.data(n.d) + n.data(x)));
    CHECK(n.files->opens(n.d) == 1);
    CHECK(n.files->opens(x) == 1);
}
