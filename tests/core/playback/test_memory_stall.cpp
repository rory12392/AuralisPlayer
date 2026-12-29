// 記憶體播放時硬碟停住（US-32 AC-32-1，P-186 剩下的讀檔停住）：在記憶體裡的曲目播放中與換曲都不
// 欠載；UI 執行緒、換首、停止、解構不多等。
#include "memory_fixture.h"

#include <catch2/generators/catch_generators.hpp>

#include <random>

namespace {

constexpr auto kStall = std::chrono::seconds(2);

double millisecondsOf(const std::function<void()>& work) {
    const auto begin = std::chrono::steady_clock::now();
    work();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin)
        .count();
}

} // namespace

TEST_CASE("AC-32-1：下一首已在記憶體時，硬碟停 2 秒，播放中與換曲都不欠載") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    f.start({a, b});
    REQUIRE(f.untilCached(b));
    f.resumeAt(1); // 還沒剩 30 秒：下一首在硬碟停住之後才要
    f.disk->stalled = true;
    const auto begin = std::chrono::steady_clock::now();
    f.service.seek(32000);
    REQUIRE(f.untilPlaying(b));
    REQUIRE(f.drive([&] {
        return f.service.positionMs() >= 1000 && std::chrono::steady_clock::now() - begin >= kStall;
    }));
    CHECK(f.service.engine().underruns() == 0);
    CHECK(f.memory() == Item::On);
    f.disk->stalled = false;
    f.service.stop();
    CHECK(f.captured().contains(f.dataFrom(a, 33) + f.data(b).left(44100 * 4)));
}

TEST_CASE("AC-32-1（對照）：關閉時同一顆硬碟停 2 秒會欠載，所以上一項量得到") {
    MemoryFixture f(false);
    const TrackRef a = f.add("a");
    f.start({a});
    f.disk->stalled = true;
    std::this_thread::sleep_for(kStall);
    f.disk->stalled = false;
    f.service.poll();
    CHECK(f.service.engine().underruns() > 0);
}

TEST_CASE("AC-32-1：讀檔停住時，UI 執行緒的操作都不等") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    const TrackRef c = f.add("c");
    const bool preloading = GENERATE(false, true);
    CAPTURE(preloading);
    if (preloading) {
        f.start({a, b, c}); // 目前這首在記憶體裡，停住的是預讀
    }
    f.disk->stalled = true;
    const int stats = f.reader->stats;
    if (preloading) {
        f.service.poll(); // 第一次輪詢才要求預讀
    } else {
        f.service.playFrom({a, b, c}, 0);
    }
    REQUIRE(waitUntil([&] { return f.reader->stats > stats; })); // 讀檔的那條停在硬碟上了
    double longest = 0;
    const auto measure = [&](const char* what, const std::function<void()>& work) {
        const double took = millisecondsOf(work);
        UNSCOPED_INFO(what << "：" << took << " 毫秒");
        longest = std::max(longest, took);
    };
    measure("輪詢", [&] { f.service.poll(); });
    measure("排到下一首", [&] { f.service.enqueueNext({c}); });
    measure("快照", [&] { f.service.snapshot(); });
    measure("換首", [&] { f.service.next(); });
    measure("關閉", [&] { f.disable(); });
    measure("開啟", [&] { f.enable(); });
    measure("暫停", [&] { f.service.pause(); });
    measure("停止", [&] { f.service.stop(); });
    CHECK(longest < 500); // 硬碟一直停著，有等的話會等到測試的 10 秒上限
    WARN("讀檔停住時 UI 執行緒單次最久 " << longest << " 毫秒（預讀中：" << preloading << "）");
    CHECK(f.disk->stalled);
}

TEST_CASE("AC-32-1：解構只等目前這一塊讀完，兩條讀檔的執行緒都不再讀下一塊") {
    MemoryFixture f;
    const TrackRef a = f.add("a", 60.0); // 10 MiB，三塊
    const TrackRef b = f.add("b", 60.0);
    const bool preloading = GENERATE(false, true);
    CAPTURE(preloading);
    f.reader->gated = preloading ? b.path : a.path;
    auto capture = std::make_unique<CaptureBackend>(fastCapture());
    auto service = std::make_unique<PlaybackServiceImpl>(f.sources, f.outputs, f.processors, 17);
    service->contentCache().setReader(f.reader);
    service->setOutputBackend(std::move(capture));
    service->setMemoryPlayback(true, 2 * kGiB);
    service->playFrom({a, b}, 0);
    if (preloading) {
        service->waitForStart();
        service->poll();
    }
    REQUIRE(waitUntil([&] { return f.reader->gate.entered.load(); }));
    const int reads = f.reader->reads;
    std::thread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        f.reader->gate.release();
    });
    const double took = millisecondsOf([&] { service.reset(); });
    later.join();
    CHECK(f.reader->reads == reads);
    CHECK(f.reader->openHandles == 0);
    CHECK(took < 5000);
    WARN("這一塊停 300 毫秒時解構共 " << took << " 毫秒（預讀中：" << preloading << "）");
}

TEST_CASE("AC-32-1：讀檔慢的時候連續亂按 300 次，不卡死，份數不超過上限，停止後全部放掉") {
    std::atomic<int> most{0};
    MemoryFixture f;
    QList<TrackRef> list;
    for (const char* name : {"a", "b", "c", "d"}) {
        list << f.add(name);
    }
    f.reader->onOpen = [&] {
        const int count = f.service.contentCache().heldCount();
        most = std::max(most.load(), count);
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
    };
    f.service.setRepeatMode(RepeatMode::All);
    f.service.playFrom(list, 0);
    std::mt19937 random(222);
    int alive = 0;
    const std::vector<std::function<void()>> actions = {
        [&] { f.service.next(); },
        [&] { f.service.previous(); },
        [&] { f.service.playAt(static_cast<int>(random() % 4)); },
        [&] { f.service.seek(static_cast<qint64>(random() % 34000)); },
        [&] { f.service.togglePause(); },
        [&] { f.service.stop(); },
        [&] { f.service.play(); },
        [&] { f.service.setShuffle(random() % 2 == 0); },
        [&] { f.service.move(static_cast<int>(random() % 4), static_cast<int>(random() % 4)); },
        [&] { f.service.setBuffering(random() % 2 == 0 ? 500 : 1000, 0); },
        [&] { f.disable(); },
        [&] { f.enable(); },
        [&] { f.enable(); },
    };
    for (int i = 0; i < 300; ++i) {
        actions[random() % actions.size()]();
        std::this_thread::sleep_for(std::chrono::milliseconds(random() % 12));
        QCoreApplication::processEvents();
        f.service.poll();
        alive = std::max(alive, f.files->aliveContents());
    }
    f.service.stop();
    f.service.waitForStart();
    CHECK(f.service.state() == State::Stopped);
    CHECK(waitUntil([&] { return f.service.contentCache().heldCount() == 0; }));
    CHECK(waitUntil([&] { return f.files->aliveContents() == 0; }));
    CHECK(f.reader->openHandles == 0);
    CHECK(most <= 2);
    CHECK(alive <= 4); // 兩份強參考，加上換掉途中還沒關的音源
    WARN("同時持有與正在讀最多 " << most.load() << " 份，連還沒關的音源最多 " << alive << " 份");
}

TEST_CASE("AC-32-1：預讀停住時換到另一首，新的那首不用等它") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    const TrackRef c = f.add("c");
    f.reader->gated = b.path;
    f.start({a, b, c});
    REQUIRE(f.drive([&] { return f.reader->gate.entered.load(); }));
    f.service.playAt(2);
    REQUIRE(f.untilPlaying(c));
    CHECK_FALSE(f.reader->gate.released);
    CHECK_FALSE(f.reader->gate.expired);
    CHECK(f.memory() == Item::On);
    CHECK(f.service.contentCache().heldCount() <= 2); // 還停著的那份也算
}
