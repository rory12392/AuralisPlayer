// 記憶體播放退回一般讀檔（US-32 AC-32-1、AC-32-6）：每一種原因各一項，播放照常，
// 快照分得出不知道、關閉、生效與退回。
#include "memory_fixture.h"

#include <catch2/generators/catch_generators.hpp>

#include <QSignalSpy>

namespace {

struct Reason {
    const char* name;
    MemoryFallback expected;
};

/// 讓 track 因為這個原因不能放進記憶體。
void arrange(MemoryFixture& f, MemoryFallback reason, const TrackRef& track) {
    switch (reason) {
    case MemoryFallback::TooLarge:
        f.enable(f.data(track).size() - 1);
        break;
    case MemoryFallback::LowMemory:
        f.reader->available = f.data(track).size() + kGiB - 1;
        break;
    case MemoryFallback::ReadFailed:
        f.reader->failOpen.insert(track.path);
        break;
    default:
        break; // Unsupported：由副檔名決定
    }
}

const char* suffixFor(MemoryFallback reason) {
    return reason == MemoryFallback::Unsupported ? ".old" : ".raw";
}

} // namespace

TEST_CASE("AC-32-1：目前曲目放不進記憶體時照一般方式播，快照寫出原因") {
    const auto reason = GENERATE(MemoryFallback::TooLarge, MemoryFallback::LowMemory,
                                 MemoryFallback::Unsupported, MemoryFallback::ReadFailed);
    CAPTURE(static_cast<int>(reason));
    MemoryFixture f;
    CHECK(f.memory() == Item::Unknown); // 停止時
    const TrackRef a = f.add("a", 34.0, suffixFor(reason));
    arrange(f, reason, a);
    f.start({a});
    CHECK(f.memory() == Item::Off);
    CHECK(f.fallback() == reason);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
    f.service.pause();
    CHECK(f.fallback() == reason); // 暫停時保留
    const QByteArray sent = f.captured();
    REQUIRE(sent.size() > 0);
    CHECK(sent == f.data(a).left(sent.size()));
    const auto& factory = reason == MemoryFallback::Unsupported ? f.oldFiles : f.files;
    CHECK(factory->opens(a) == 1);
    CHECK(factory->contentOpens(a) == 0);
    // 關掉之後就只是關閉，不再說退回的原因
    f.disable();
    CHECK(f.memory() == Item::Off);
    CHECK(f.fallback() == MemoryFallback::None);
}

TEST_CASE("AC-32-1：下一首放不進記憶體時照一般方式接上，原因跟著聽到的曲目換") {
    const auto reason =
        GENERATE(MemoryFallback::TooLarge, MemoryFallback::LowMemory, MemoryFallback::Unsupported,
                 MemoryFallback::ReadFailed, MemoryFallback::NotReady);
    CAPTURE(static_cast<int>(reason));
    MemoryFixture f;
    const TrackRef a = f.add("a", 34.0);
    const TrackRef b = f.add("b", 35.0, suffixFor(reason));
    if (reason == MemoryFallback::NotReady) {
        f.reader->gated = b.path;
    }
    f.service.playFrom({a, b}, 0);
    f.service.waitForStart();
    REQUIRE(f.service.state() == State::Playing);
    REQUIRE(f.memory() == Item::On);
    arrange(f, reason, b);
    if (reason == MemoryFallback::NotReady) {
        REQUIRE(f.drive([&] { return f.reader->gate.entered.load(); }));
    } else {
        REQUIRE(f.drive([&] { return f.service.contentCache().find(b.path).reason == reason; }));
    }
    const QByteArray expected = f.dataFrom(a, 33) + f.data(b);
    f.resumeAt(33);
    CHECK(f.memory() == Item::On);
    CHECK(f.fallback() == MemoryFallback::None);
    REQUIRE(f.untilPlaying(b));
    CHECK(f.memory() == Item::Off);
    CHECK(f.fallback() == reason);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 1000; }));
    CHECK(f.service.engine().underruns() == 0);
    f.service.stop();
    const QByteArray sent = f.captured();
    REQUIRE(sent.size() > 44100 * 4);
    CHECK(sent == expected.left(sent.size()));
    const auto& factory = reason == MemoryFallback::Unsupported ? f.oldFiles : f.files;
    CHECK(factory->opens(b) == 1);
}

TEST_CASE("AC-32-1：配置不到記憶體時照一般方式播，記憶體夠了下一次就生效") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    f.reader->failAllocate = true;
    f.start({a});
    CHECK(f.fallback() == MemoryFallback::LowMemory);
    f.reader->failAllocate = false;
    f.resumeAt(1);
    CHECK(f.memory() == Item::On);
    CHECK(f.fallback() == MemoryFallback::None);
}

TEST_CASE("AC-32-1（AC-01-3）：讀不進記憶體、一般方式也開不了時照常跳過") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    f.disk->remove(a.path);
    QSignalSpy skipped(&f.service, &PlaybackService::trackSkipped);
    f.service.playFrom({a, b}, 0);
    REQUIRE(f.untilPlaying(b));
    REQUIRE(skipped.size() == 1);
    CHECK(skipped[0][0].value<TrackRef>().path == a.path);
    CHECK(f.memory() == Item::On);
}

TEST_CASE("AC-32-6：快照的其他低干擾項目照舊由來源填，記憶體播放由播放服務填") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    f.service.setLowInterferenceSource(
        [](LowInterferenceStatus& status) { status.sleepPrevented = Item::On; });
    f.start({a});
    const LowInterferenceStatus status = f.service.snapshot().lowInterference;
    CHECK(status.memoryPlayback == Item::On);
    CHECK(status.memoryFallback == MemoryFallback::None);
    CHECK(status.sleepPrevented == Item::On);
    CHECK(status.deferBackground == Item::Unknown);
    f.service.setLowInterferenceSource({});
}
