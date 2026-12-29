// 記憶體播放（US-32 AC-32-1）：接續、跳轉、隨機、重複單曲、佇列在預讀途中改變、重開、停止、播放中
// 開關設定時各讀幾次檔，送出的資料和關閉時逐位元相同。
#include "memory_fixture.h"

#include <catch2/generators/catch_generators.hpp>

namespace {

/// 播到 track 的第 1 秒之後停止，送出的是 expected 的開頭（開著與關閉都跟同一份比，所以兩者相同）。
void checkPlaysInto(MemoryFixture& f, const TrackRef& track, const QByteArray& expected) {
    REQUIRE(f.untilPlaying(track));
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 1000; }));
    CHECK(f.service.engine().underruns() == 0);
    f.service.stop();
    const QByteArray sent = f.captured();
    REQUIRE(sent.size() > 44100 * 4);
    CHECK(sent == expected.left(sent.size()));
}

} // namespace

TEST_CASE("AC-32-1：接續播放時每首只讀一次，讀完後不再碰檔案，送出的和關閉時逐位元相同") {
    const bool on = GENERATE(true, false);
    CAPTURE(on);
    MemoryFixture f(on);
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    const QByteArray expected = f.dataFrom(a, 33) + f.data(b);
    f.start({a, b});
    if (on) {
        REQUIRE(f.untilCached(b));
        // 兩首都在記憶體裡：檔案不見了也照樣播完
        f.disk->remove(a.path);
        f.disk->remove(b.path);
    }
    const int readsBefore = f.reader->reads;
    f.resumeAt(33);
    checkPlaysInto(f, b, expected);
    CHECK(f.reader->reads == readsBefore);
    CHECK(f.reader->opens(a) == (on ? 1 : 0));
    CHECK(f.reader->opens(b) == (on ? 1 : 0));
    CHECK(f.files->opens(a) == (on ? 0 : 2)); // 關閉時開始與繼續各開一次
    CHECK(f.files->opens(b) == (on ? 0 : 1));
}

TEST_CASE("AC-32-1：關閉時不查也不讀檔案、不留內容") {
    MemoryFixture f(false);
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    f.start({a, b});
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
    CHECK(f.reader->stats == 0);
    CHECK(f.reader->opens(a) + f.reader->opens(b) == 0);
    CHECK(f.service.contentCache().heldCount() == 0);
    CHECK(f.files->contentOpens(a) == 0);
    CHECK(f.files->opens(a) == 1);
    CHECK(f.files->opens(b) == 0);
}

TEST_CASE("AC-32-1：播放中跳轉、換輸出、改緩衝、暫停再繼續都不重讀，也不打斷下一首") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    f.start({a, b});
    REQUIRE(f.untilCached(b));
    f.service.seek(20000);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 20200; }));
    REQUIRE(f.service.switchOutput(f.choice("b")).hasValue());
    CHECK(f.memory() == Item::On);
    f.service.setBuffering(1000, 0);
    REQUIRE(f.drive([&] { return f.device("b").opens == 2; }));
    f.service.pause();
    CHECK(f.cached(a)); // 暫停時保留
    CHECK(f.cached(b));
    CHECK(f.memory() == Item::On);
    f.resumeAt(33);
    checkPlaysInto(f, b, f.dataFrom(a, 33) + f.data(b));
    CHECK(f.reader->opens(a) == 1);
    CHECK(f.reader->opens(b) == 1);
}

TEST_CASE("AC-32-1（AC-02-6）：新裝置開不了而換回原本的輸出時，內容還在，不重讀") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    f.start({a});
    f.device("b").busy = true;
    CHECK_FALSE(f.service.switchOutput(f.choice("b")).hasValue());
    CHECK(f.service.state() == State::Playing);
    CHECK(f.memory() == Item::On);
    CHECK(f.reader->opens(a) == 1);
    CHECK(f.files->opens(a) == 0);
}

TEST_CASE("AC-32-1（AC-02-6）：正在播的不在記憶體裡時，換輸出、改緩衝不停下來等讀檔") {
    MemoryFixture f(false);
    const TrackRef a = f.add("a");
    f.start({a});
    f.reader->gated = a.path;
    f.enable();
    REQUIRE(f.service.switchOutput(f.choice("b")).hasValue()); // 有讀的話會停在 gate 10 秒
    f.service.setBuffering(1000, 0);
    REQUIRE(f.drive([&] { return f.device("b").opens == 2; }));
    CHECK_FALSE(f.reader->gate.entered);
    CHECK(f.reader->opens(a) == 0);
    CHECK(f.memory() == Item::Off);
    CHECK(f.fallback() == MemoryFallback::NotReady);
}

TEST_CASE("AC-32-1：重複單曲重播直接用同一份") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    f.service.setRepeatMode(RepeatMode::One);
    f.start({a});
    f.resumeAt(33);
    int changes = 0;
    QObject::connect(&f.service, &PlaybackService::trackChanged, &f.service, [&] { ++changes; });
    REQUIRE(f.drive([&] { return changes == 1; }));
    checkPlaysInto(f, a, f.dataFrom(a, 33) + f.data(a));
    CHECK(f.reader->opens(a) == 1);
    CHECK(f.files->contentOpens(a) >= 3);
    CHECK(f.files->opens(a) == 0);
}

TEST_CASE("AC-32-1：預讀途中佇列改了就放棄，改讀新的下一首") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    const TrackRef c = f.add("c");
    f.reader->gated = b.path;
    f.start({a, b});
    REQUIRE(f.drive([&] { return f.reader->gate.entered.load(); }));
    const int readsBefore = f.reader->reads;
    f.service.enqueueNext({c});
    f.service.poll();
    f.reader->gate.release();
    REQUIRE(f.untilCached(c));
    CHECK_FALSE(f.cached(b));
    // b 有 5.7 MiB，要讀兩塊：停住的那一塊之後沒有再讀；c 是兩塊
    CHECK(f.reader->reads == readsBefore + 2);
    f.resumeAt(33);
    checkPlaysInto(f, c, f.dataFrom(a, 33) + f.data(c));
    CHECK(f.files->opens(c) == 0);
}

TEST_CASE("AC-32-1：隨機播放照打亂後的順序預讀，隨時最多兩份") {
    std::atomic<int> most{0}; // 預讀執行緒到夾具解構時才停
    MemoryFixture f;
    QList<TrackRef> list;
    for (const char* name : {"a", "b", "c", "d", "e"}) {
        list << f.add(name);
    }
    f.reader->onOpen = [&] {
        const int count = f.service.contentCache().heldCount();
        most = std::max(most.load(), count);
    };
    f.start(list);
    REQUIRE(f.untilCached(list[1]));
    f.service.setShuffle(true);
    for (int i = 0; i < 4; ++i) {
        const TrackRef next = f.service.queue().at(f.service.currentIndex() + 1).track;
        REQUIRE(f.untilCached(next));
        CHECK(f.service.contentCache().heldCount() <= 2);
        f.service.next();
        REQUIRE(f.untilPlaying(next));
        CHECK(f.memory() == Item::On);
        CHECK(f.files->aliveContents() <= 3); // 兩份強參考，加上還沒關的音源
    }
    CHECK(most == 2);
    for (const TrackRef& track : list) {
        CHECK(f.files->opens(track) == 0);
    }
}

TEST_CASE("AC-32-1：直接播正在預讀的那首，等它讀完接手，不讀第二次") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    f.reader->gated = b.path;
    f.start({a, b});
    REQUIRE(f.drive([&] { return f.reader->gate.entered.load(); }));
    const int stats = f.reader->stats;
    f.service.next();
    REQUIRE(waitUntil([&] { return f.reader->stats > stats; })); // 開始播放的那條查過、在等了
    f.reader->gate.release();
    checkPlaysInto(f, b, f.data(b));
    CHECK(f.reader->opens(b) == 1);
    CHECK(f.files->opens(b) == 0);
    CHECK(f.files->contentOpens(b) == 1);
}

TEST_CASE("AC-32-1：讀目前曲目的途中換首、停止：放棄那一份，不留在記憶體") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef c = f.add("c");
    f.reader->gated = a.path;
    f.service.playFrom({a, c}, 0);
    REQUIRE(waitUntil([&] { return f.reader->gate.entered.load(); }));
    SECTION("換首") {
        f.service.playAt(1);
        f.reader->gate.release();
        REQUIRE(f.untilPlaying(c));
        CHECK(f.memory() == Item::On);
        CHECK(f.files->contentOpens(a) == 0);
        CHECK_FALSE(f.cached(a));
    }
    SECTION("停止") {
        f.service.stop();
        f.reader->gate.release();
        f.service.waitForStart();
        CHECK(f.service.state() == State::Stopped);
        CHECK(f.service.contentCache().heldCount() == 0);
        CHECK(f.files->contentOpens(a) == 0);
    }
    CHECK(f.files->opens(a) == 0); // 放棄之後沒有改用一般方式開
}

TEST_CASE("AC-32-1：停止時全部放掉") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    f.start({a, b});
    REQUIRE(f.untilCached(b));
    f.service.stop();
    CHECK(f.service.contentCache().heldCount() == 0);
    CHECK(waitUntil([&] { return f.files->aliveContents() == 0; }));
    CHECK(f.memory() == Item::Unknown);
    // 再播一次要重讀
    f.service.play();
    REQUIRE(f.untilPlaying(a));
    CHECK(f.reader->opens(a) == 2);
}

TEST_CASE("AC-32-1：播放中開啟，目前這首不重開，下一首生效而且馬上開始讀") {
    MemoryFixture f(false);
    const TrackRef a = f.add("a", 45.0); // 剩 30 秒以前有足夠的時間開啟、讀好下一首
    const TrackRef b = f.add("b");
    f.start({a, b});
    CHECK(f.memory() == Item::Off);
    CHECK(f.fallback() == MemoryFallback::None);
    f.enable();
    CHECK(f.memory() == Item::Off);
    CHECK(f.fallback() == MemoryFallback::NextTrack);
    REQUIRE(f.untilCached(b));
    CHECK(f.files->opens(a) == 1);
    CHECK(f.reader->opens(a) == 0);
    f.service.seek(44000); // 不重開裝置的跳轉
    REQUIRE(f.untilPlaying(b));
    CHECK(f.memory() == Item::On);
    CHECK(f.fallback() == MemoryFallback::None);
    CHECK(f.files->opens(b) == 0);
    CHECK(f.device("a").opens == 1);
}

TEST_CASE("AC-32-1：播放中關閉，正在播的用記憶體到這首結束，下一首照一般方式") {
    MemoryFixture f;
    const TrackRef a = f.add("a", 45.0);
    const TrackRef b = f.add("b");
    f.start({a, b});
    REQUIRE(f.untilCached(b));
    f.disable();
    CHECK(f.memory() == Item::On);
    CHECK(f.fallback() == MemoryFallback::None);
    CHECK_FALSE(f.cached(b));
    f.service.seek(44000);
    REQUIRE(f.untilPlaying(b));
    CHECK(f.memory() == Item::Off);
    CHECK(f.fallback() == MemoryFallback::None);
    CHECK(f.files->opens(b) == 1);
    CHECK(f.files->contentOpens(b) == 0);
    CHECK(f.service.contentCache().heldCount() == 0);
    CHECK(waitUntil([&] { return f.files->aliveContents() == 0; }));
}

TEST_CASE("AC-32-1：暫停中關閉就全部放掉，繼續時照一般方式從原位置播") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    f.start({a});
    f.service.pause();
    CHECK(f.cached(a));
    f.disable();
    CHECK(f.service.contentCache().heldCount() == 0);
    f.resumeAt(10);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 11000; }));
    f.service.stop();
    const QByteArray sent = f.captured();
    CHECK(sent == f.dataFrom(a, 10).left(sent.size()));
    CHECK(f.files->opens(a) == 1);
}
