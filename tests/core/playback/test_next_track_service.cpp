// 播放服務的下一首在引擎的準備執行緒開檔（T-229）：開到一半時改佇列、停止、暫停、下一首、換輸出、
// 關程式都不等它，舊的結果不影響新的下一首；開不了、單曲循環、沒有下一首和以前相同。
// 開檔何時做完由測試的 Gate 決定。
#include "next_track_fixture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

TEST_CASE("AC-11-2（T-229）：下一首開到一半時「接著播放」，接上的是新插入的；舊的開不了也不影響") {
    const bool broken = GENERATE(false, true);
    CAPTURE(broken);
    NextFixture n;
    const TrackRef a = n.add("a", 8.0);
    const TrackRef c = n.add("c", 0.5, broken);
    const TrackRef b = n.add("b", 0.5);
    n.playUntilGated({a, c}, c);
    n.f.service.enqueueNext({b});
    // 又送出 1 秒（比緩衝的 0.74 秒長）：這段裡有撤回之後才解的，解碼執行緒一定看過撤回了
    const qint64 before = n.f.factory->last->capture().sourceFrames();
    REQUIRE(
        waitUntil([&] { return n.f.factory->last->capture().sourceFrames() > before + 44100; }));
    n.files->gate.release();
    REQUIRE(n.untilStopped());
    CHECK_FALSE(n.files->gate.expired);
    CHECK(n.f.factory->last->capture().sessions().size() == 1); // 沒有照佇列重來
    CHECK(n.files->opens(b) == 1);
    CHECK(n.files->opens(c) == 2); // 撤回的那次，與 b 之後的那次
    CHECK(startsWithThenSilence(n.f.factory->last->capture().captured(),
                                n.data(a) + n.data(b) + (broken ? QByteArray() : n.data(c))));
    CHECK(n.played == (broken ? QStringList{a.path, b.path} : QStringList{a.path, b.path, c.path}));
    // 撤回的那次不通知，真的輪到它時才通知一次
    CHECK(n.skipped == (broken ? QStringList{c.path} : QStringList{}));
    CHECK(waitUntil([&] { return n.files->count.balanced(); }));
}

TEST_CASE("AC-11-2（T-229）：開始播放還沒完成、已收下下一首時「接著播放」，下一首是新插入的") {
    NextFixture n;
    const TrackRef a = n.add("a", 1.0); // 比緩衝（0.74 秒）長：填滿就啟動，不等下一首
    const TrackRef c = n.add("c", 0.5);
    const TrackRef b = n.add("b", 0.5);
    n.files->slowRead = a.path;
    n.f.service.playFrom({a, c}, 0);
    // 第一次停住時等 c 開好，放行後的幾個區塊就收下它；第二次停住時開始播放還沒完成
    REQUIRE(waitUntil([&] { return n.files->earlyRead.entered.load(); }));
    REQUIRE(waitUntil([&] { return n.files->count.opened == 2; }));
    n.files->earlyRead.release();
    REQUIRE(waitUntil([&] { return n.files->lateRead.entered.load(); }));
    REQUIRE(n.f.service.state() != State::Playing);
    n.f.service.enqueueNext({b});
    n.files->lateRead.release();
    n.f.service.waitForStart();
    REQUIRE(n.untilStopped());
    CHECK_FALSE(n.files->earlyRead.expired);
    CHECK_FALSE(n.files->lateRead.expired);
    CHECK(n.f.factory->last->capture().sessions().size() == 1); // 沒有照佇列重來
    CHECK(n.files->opens(b) == 1);
    CHECK(n.files->opens(c) == 2); // 撤回的那次，與 b 之後的那次
    CHECK(startsWithThenSilence(n.f.factory->last->capture().captured(),
                                n.data(a) + n.data(b) + n.data(c)));
    CHECK(n.played == QStringList{a.path, b.path, c.path});
    CHECK(n.skipped.isEmpty());
    CHECK(waitUntil([&] { return n.files->count.balanced(); }));
}

TEST_CASE("AC-02-8（T-229）：下一首開到一半時停止、暫停、下一首、換輸出，都不等它開好") {
    enum class Action { Stop, Pause, Next, SwitchOutput };
    const Action action = GENERATE(Action::Stop, Action::Pause, Action::Next, Action::SwitchOutput);
    CAPTURE(static_cast<int>(action));
    NextFixture n;
    const TrackRef a = n.add("a", 8.0);
    const TrackRef b = n.add("b", 0.5);
    const TrackRef c = n.add("c", 2.0);
    n.playUntilGated({a, b, c}, b);
    switch (action) {
    case Action::Stop:
        n.f.service.stop();
        CHECK(n.f.service.state() == State::Stopped);
        break;
    case Action::Pause:
        n.f.service.pause();
        CHECK(n.f.service.state() == State::Paused);
        break;
    case Action::Next:
        // 使用者換到別首：開始播也不等舊的
        n.f.service.playAt(2);
        n.f.service.waitForStart();
        CHECK(n.f.service.currentIndex() == 2);
        break;
    case Action::SwitchOutput:
        REQUIRE(n.f.service.switchOutput(n.f.choice("b")).hasValue());
        CHECK(n.f.service.state() == State::Playing);
        break;
    }
    CHECK_FALSE(n.files->gate.expired);
    n.files->gate.release();
    // 之後播別首照常，舊的不會接上
    n.f.service.playAt(2);
    n.f.service.waitForStart();
    REQUIRE(n.f.service.state() == State::Playing);
    REQUIRE(n.untilStopped());
    CHECK(n.f.service.currentEntry()->track.path == c.path);
    CHECK(startsWithThenSilence(n.f.factory->last->capture().captured(), n.data(c)));
    CHECK(n.skipped.isEmpty());
    CHECK(waitUntil([&] { return n.files->count.balanced(); }));
}

TEST_CASE("AC-02-8（T-229）：停止之後舊的下一首才發現開不了，不再往後開、不通知、不標記") {
    NextFixture n;
    const TrackRef a = n.add("a", 8.0);
    const TrackRef b = n.add("b", 0.5, true);
    const TrackRef c = n.add("c", 0.5);
    n.playUntilGated({a, b, c}, b);
    n.f.service.stop();
    n.files->gate.release();
    n.f.drive([] { return false; }, 100);
    CHECK_FALSE(n.files->gate.expired);
    CHECK(n.files->opens(c) == 0);
    CHECK(n.skipped.isEmpty());
    CHECK_FALSE(n.f.service.queue().at(1).unplayable);
}

TEST_CASE("AC-02-8（T-229）：下一首開到一半時關掉服務，等這一次開檔結束，沒有音源漏關") {
    const auto files = std::make_shared<NextFactory>();
    const TrackRef a{QStringLiteral("a.nxt"), 0};
    const TrackRef b{QStringLiteral("b.nxt"), 0};
    files->tracks[a.path] = makeNoise(cd(), 44100 * 8, 1);
    files->tracks[b.path] = makeNoise(cd(), 22050, 2);
    files->gated = b.path;
    auto f = std::make_unique<Fixture>();
    f->sources.add(files);
    f->service.playFrom({a, b}, 0);
    f->service.waitForStart();
    REQUIRE(waitUntil([&] { return files->gate.entered.load(); }));
    std::thread releasing([files] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        files->gate.release();
    });
    f.reset();
    CHECK(files->gate.released);
    releasing.join();
    CHECK_FALSE(files->gate.expired);
    CHECK(files->count.opened == 2);
    CHECK(files->count.balanced());
}

TEST_CASE("AC-01-3（T-229）：下一首開不了就跳過、整個佇列都開不了就停，單曲循環與沒有下一首照舊") {
    NextFixture n;
    const TrackRef a = n.add("a", 1.0);
    const TrackRef x = n.add("x", 0.5, true);
    const TrackRef y = n.add("y", 0.5, true);
    const TrackRef b = n.add("b", 1.0);
    SECTION("跳過開不了的，無縫接上之後的那首；最後沒有下一首就停") {
        n.f.service.playFrom({a, x, y, b}, 0);
        REQUIRE(n.untilStopped());
        CHECK(n.f.factory->last->capture().sessions().size() == 1);
        CHECK(
            startsWithThenSilence(n.f.factory->last->capture().captured(), n.data(a) + n.data(b)));
        CHECK(n.skipped == QStringList{x.path, y.path});
        CHECK(n.f.service.queue().at(1).unplayable);
        CHECK(n.f.service.queue().at(2).unplayable);
        CHECK_FALSE(n.f.service.queue().at(3).unplayable);
        CHECK(n.files->opens(x) == 1);
        CHECK(n.files->opens(y) == 1);
    }
    SECTION("後面整個佇列都開不了：播完目前這首就停") {
        n.f.service.playFrom({a, x, y}, 0);
        REQUIRE(n.untilStopped());
        CHECK(startsWithThenSilence(n.f.factory->last->capture().captured(), n.data(a)));
        CHECK(n.skipped == QStringList{x.path, y.path});
        CHECK(n.played == QStringList{a.path});
    }
    SECTION("單曲循環：同一首無縫接續") {
        n.f.service.setRepeatMode(RepeatMode::One);
        n.f.service.playFrom({a, b}, 0);
        REQUIRE(n.f.drive([&] { return n.played.size() == 3; }));
        n.f.service.stop();
        CHECK(n.played == QStringList{a.path, a.path, a.path});
        const QByteArray captured = n.f.factory->last->capture().captured();
        CHECK(captured.startsWith(n.data(a) + n.data(a)));
        CHECK(n.files->opens(b) == 0);
    }
    CHECK(waitUntil([&] { return n.files->count.balanced(); }));
}
