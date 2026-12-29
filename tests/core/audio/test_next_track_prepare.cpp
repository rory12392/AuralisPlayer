// 下一首由準備執行緒先開好（T-229，P-186）：準備到一半撤回、停止、換提供者、解構，與下一首還沒好
// 就解到結尾。停在哪裡、何時放行由測試的 Gate 決定，不靠時間差。
#include "stall_source.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <future>

using auralis::test::Gate;
using auralis::test::openStalled;
using auralis::test::StallTrack;
using auralis::test::startsWithThenSilence;
using auralis::test::waitFinished;
using auralis::test::waitUntil;
using Rig = auralis::test::StallRig;

namespace {

StallTrack track(quint64 token, double seconds) {
    return auralis::test::noiseTrack(token, seconds);
}

enum class At { Open, Seek };

/// 讓 t 的準備停在開檔或跳轉（要有起點才會跳轉）。
void gateAt(StallTrack& t, At at, Gate& gate) {
    if (at == At::Open) {
        t.openGate = &gate;
    } else {
        t.startFrame = 441;
        t.seekGate = &gate;
    }
}

} // namespace

TEST_CASE("AC-05-1（T-229）：目前這首還剩 30 秒才要下一首，不是一開始就要") {
    Rig rig;
    rig.provider.offer(1, track(2, 0.5));
    rig.play(track(1, 31.5));
    REQUIRE(waitUntil([&] { return !rig.provider.asked().empty(); }));
    // 解到 1.5 秒時才問；解碼最多超前約 0.75 秒，所以這時至少送出了 0.7 秒
    CHECK(rig.engine->renderedFrames() > 44100 / 2);
    CHECK(rig.engine->renderedFrames() < 44100 * 25);
    CHECK(rig.provider.asked() == std::vector<quint64>{1});
}

TEST_CASE("AC-11-2（T-229）：準備到一半撤回，接上的是新的下一首，舊的音源有關掉") {
    const At at = GENERATE(At::Open, At::Seek);
    // 撤回時目前這首還在解碼，或已經解到結尾在等
    const bool atEnd = GENERATE(false, true);
    CAPTURE(static_cast<int>(at), atEnd);
    Gate gate;
    Rig rig;
    const StallTrack first = track(1, atEnd ? 1.0 : 4.0);
    StallTrack old = track(2, 0.5);
    gateAt(old, at, gate);
    const StallTrack replaced = track(3, 0.5);
    rig.provider.offer(1, old);
    rig.play(first);
    REQUIRE(waitUntil([&] { return gate.entered.load(); }));
    if (atEnd) {
        REQUIRE(waitUntil([&] { return rig.engine->renderedFrames() == rig.framesOf(first); }));
    }
    rig.provider.offer(1, replaced);
    rig.engine->invalidateNextTrack();
    // 解碼執行緒真的處理了撤回才放行，舊的才一定作廢
    REQUIRE(waitUntil([&] { return gate.abandoned.load(); }));
    if (!atEnd) {
        // 撤回之後照常播，舊的還卡著
        const qint64 before = rig.engine->renderedFrames();
        REQUIRE(waitUntil([&] { return rig.engine->renderedFrames() > before + 4410; }));
    }
    gate.release();
    REQUIRE(waitUntil([&] { return rig.engine->position().token == 3; }));
    REQUIRE(waitFinished(*rig.engine));
    rig.engine.reset();
    CHECK_FALSE(gate.expired);
    CHECK(rig.provider.asked() == std::vector<quint64>{1, 1, 3});
    CHECK(rig.count.opened == 3);
    CHECK(rig.count.balanced());
    const QByteArray captured = rig.backend.captured();
    CHECK(captured.startsWith(first.data));
    CHECK(captured.contains(replaced.data));
    CHECK_FALSE(captured.contains(old.data.right(4096)));
    if (!atEnd) {
        CHECK(startsWithThenSilence(captured, first.data + replaced.data));
    }
}

TEST_CASE("AC-11-2（T-229）：撤回時下一首已經準備好，也會關掉它、重新要") {
    Gate closing;
    Rig rig;
    const StallTrack first = track(1, 4.0);
    StallTrack old = track(2, 0.5);
    old.closeGate = &closing;
    const StallTrack replaced = track(3, 0.5);
    rig.provider.offer(1, old);
    rig.play(first);
    REQUIRE(waitUntil([&] { return rig.count.opened == 2 && rig.provider.calling == 0; }));
    rig.provider.offer(1, replaced);
    rig.engine->invalidateNextTrack();
    // 舊的關檔卡住時，目前這首照常播
    REQUIRE(waitUntil([&] { return closing.entered.load(); }));
    const qint64 before = rig.engine->renderedFrames();
    REQUIRE(waitUntil([&] { return rig.engine->renderedFrames() > before + 4410; }));
    closing.release();
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.engine->underruns() == 0);
    rig.engine.reset();
    CHECK_FALSE(closing.expired);
    CHECK(rig.provider.asked() == std::vector<quint64>{1, 1, 3});
    CHECK(rig.count.balanced());
    CHECK(startsWithThenSilence(rig.backend.captured(), first.data + replaced.data));
}

TEST_CASE("AC-02-8（T-229）：準備到一半停止，不等它；之後播別首正常，舊的不會接上，音源都有關掉") {
    const At at = GENERATE(At::Open, At::Seek);
    CAPTURE(static_cast<int>(at));
    Gate gate;
    Rig rig;
    const StallTrack first = track(1, 2.0);
    StallTrack old = track(2, 0.5);
    gateAt(old, at, gate);
    rig.provider.offer(1, old);
    rig.play(first);
    REQUIRE(waitUntil([&] { return gate.entered.load(); }));
    rig.engine->stop();
    // 還沒放行就回來了
    CHECK_FALSE(gate.released);
    CHECK_FALSE(gate.expired);

    const StallTrack other = track(11, 1.0);
    const StallTrack last = track(12, 0.5);
    rig.provider.offer(11, last);
    rig.play(other); // 開始播也不等舊的
    CHECK_FALSE(gate.expired);
    gate.release();
    REQUIRE(waitFinished(*rig.engine));
    rig.engine.reset();
    CHECK(rig.provider.asked() == std::vector<quint64>{1, 11, 12});
    CHECK(rig.count.balanced());
    CHECK(startsWithThenSilence(rig.backend.captured(), other.data + last.data));
}

TEST_CASE("AC-02-8（T-229）：下一首已經準備好時停止，停止不等關檔") {
    Gate closing;
    Rig rig;
    StallTrack next = track(2, 0.5);
    next.closeGate = &closing;
    rig.provider.offer(1, next);
    rig.play(track(1, 3.0));
    REQUIRE(waitUntil([&] { return rig.count.opened == 2 && rig.provider.calling == 0; }));
    rig.engine->stop();
    CHECK_FALSE(closing.expired);
    closing.release();
    rig.engine.reset();
    CHECK(rig.count.balanced());
}

TEST_CASE("AC-02-8（T-229）：換掉提供者與解構引擎時，等進行中的呼叫結束才回來") {
    const bool destroy = GENERATE(false, true);
    CAPTURE(destroy);
    Gate gate;
    Rig rig;
    StallTrack next = track(2, 0.5);
    next.openGate = &gate;
    rig.provider.offer(1, next);
    rig.play(track(1, 3.0));
    REQUIRE(waitUntil([&] { return gate.entered.load(); }));
    rig.engine->stop();
    // 設成同一個提供者（每次開始播放都會）不等
    rig.engine->setNextTrackProvider(&rig.provider);
    CHECK_FALSE(gate.released);
    CHECK_FALSE(gate.expired);
    auto releasing = std::async(std::launch::async, [&gate] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        gate.release();
    });
    if (destroy) {
        rig.engine.reset();
        CHECK(rig.count.balanced());
    } else {
        rig.engine->setNextTrackProvider(nullptr);
    }
    CHECK(gate.released);
    CHECK(rig.provider.calling == 0);
    releasing.wait();
    rig.engine.reset();
    CHECK(rig.count.balanced());
}

TEST_CASE("AC-05-1（T-229）：下一首還沒好就解到結尾，不算播完；可以跳回前面，好了照常接上") {
    Gate gate;
    Rig rig;
    const StallTrack first = track(1, 1.5);
    StallTrack next = track(2, 0.5);
    next.openGate = &gate;
    rig.provider.offer(1, next);
    rig.play(first);
    const qint64 length = rig.framesOf(first);
    REQUIRE(waitUntil([&] { return rig.engine->renderedFrames() == length; }));
    // 緩衝真的播空了：照實算欠載
    REQUIRE(waitUntil([&] { return rig.engine->underruns() > 0; }));
    CHECK_FALSE(rig.engine->isFinished());
    CHECK_FALSE(rig.engine->decodeError().has_value());
    CHECK(rig.engine->position().token == 1);
    CHECK(rig.engine->position().frames == length);
    CHECK_FALSE(rig.engine->position().ended);

    const qint64 target = 44100;
    REQUIRE(rig.engine->seek(target));
    REQUIRE(waitUntil([&] {
        const auto position = rig.engine->position();
        return position.token == 1 && position.frames > target && position.frames < length;
    }));
    // 再一次播到結尾，仍然在等同一個下一首
    REQUIRE(waitUntil([&] { return rig.engine->position().frames == length; }));
    CHECK_FALSE(rig.engine->isFinished());
    CHECK_FALSE(gate.expired);
    gate.release();
    REQUIRE(waitUntil([&] { return rig.engine->position().token == 2; }));
    REQUIRE(waitFinished(*rig.engine));
    CHECK_FALSE(rig.engine->decodeError().has_value());
    rig.engine.reset();
    CHECK(rig.provider.asked() == std::vector<quint64>{1, 2});
    CHECK(rig.count.balanced());
    REQUIRE(rig.backend.sessions().size() == 1);
    const QByteArray captured = rig.backend.captured();
    const qsizetype at = captured.indexOf(next.data);
    REQUIRE(at > 0);
    CHECK(startsWithThenSilence(captured.mid(at), next.data));
}

TEST_CASE("AC-02-7（T-229）：等下一首的時候改音量，緩衝照常重做，好了照常接上") {
    Gate gate;
    Rig rig(0.5); // 半速：電腦忙時也來得及在播完之前重做
    const StallTrack first = track(1, 1.5);
    StallTrack next = track(2, 0.5);
    next.openGate = &gate;
    rig.provider.offer(1, next);
    rig.play(first);
    const qint64 length = rig.framesOf(first);
    // 目前這首已經解完（緩衝約 0.74 秒），還沒播完
    REQUIRE(waitUntil([&] { return rig.engine->renderedFrames() > length - 44100 / 2; }));
    rig.engine->setVolume(0);
    REQUIRE(waitUntil([&] { return rig.engine->renderedFrames() >= length; }));
    CHECK(rig.engine->position().token == 1);
    CHECK_FALSE(rig.engine->isFinished());
    CHECK_FALSE(gate.expired);
    gate.release();
    REQUIRE(waitFinished(*rig.engine));
    CHECK(rig.engine->renderedFrames() == length + rig.framesOf(next)); // 沒掉也沒重複樣本
    rig.engine.reset();
    // 收回重做之後是靜音：這首的結尾沒有聲音
    const qsizetype bytes = first.data.size();
    const QByteArray tail = rig.backend.captured().mid(bytes - 4096, 4096);
    CHECK(tail.count('\0') == tail.size());
    CHECK(rig.count.balanced());
}

TEST_CASE("AC-05-1（T-229）：第一首比緩衝短，開始播放先等下一首準備好再啟動；等待中可以取消") {
    const bool cancel = GENERATE(false, true);
    CAPTURE(cancel);
    Gate gate;
    std::atomic<bool> cancelled{false};
    Rig rig;
    const StallTrack first = track(1, 0.2);
    StallTrack next = track(2, 1.0);
    next.openGate = &gate;
    rig.provider.offer(1, next);
    auto started = std::async(std::launch::async, [&] {
        return rig.engine
            ->play(openStalled(first, rig.count), rig.backend, [&] { return cancelled.load(); })
            .hasValue();
    });
    REQUIRE(waitUntil([&] { return gate.entered.load(); }));
    CHECK(started.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout);
    if (cancel) {
        cancelled = true;
        CHECK_FALSE(started.get());
        CHECK_FALSE(gate.released);
        CHECK_FALSE(gate.expired);
        CHECK_FALSE(rig.engine->isPlaying());
        gate.release();
    } else {
        gate.release();
        REQUIRE(started.get());
        REQUIRE(waitFinished(*rig.engine));
        CHECK(rig.engine->underruns() == 0);
        CHECK(startsWithThenSilence(rig.backend.captured(), first.data + next.data));
    }
    rig.engine.reset();
    CHECK(rig.count.balanced());
}

TEST_CASE("AC-01-3（T-229）：下一首跳不到起點，播完目前這首後停在那一首的錯誤") {
    Rig rig;
    const StallTrack first = track(1, 1.0);
    StallTrack next = track(2, 0.5);
    next.startFrame = 441;
    next.seekFails = true;
    rig.provider.offer(1, next);
    rig.play(first);
    REQUIRE(waitUntil([&] { return rig.engine->isFinished(); }));
    REQUIRE(rig.engine->decodeError().has_value());
    CHECK(rig.engine->decodeError()->message == QStringLiteral("跳轉失敗"));
    CHECK(rig.engine->position().token == 2);
    rig.engine->stop();
    rig.engine.reset();
    CHECK(rig.count.balanced());
    CHECK(startsWithThenSilence(rig.backend.captured(), first.data));
}
