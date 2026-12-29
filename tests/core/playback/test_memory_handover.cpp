// 記憶體播放讀到一半換了要求（US-32 AC-32-1）：同一個檔接著讀、不同的檔馬上放棄；自動接續不等讀檔；
// 上限調低時已經讀好的下一首重新判斷。
#include "memory_fixture.h"

#include "../library/library_fixtures.h"

#include "library/cue_tracks.h"

namespace {

/// 一份 .cue 指到兩個音訊檔：第 1、2 軌在 x（四塊），第 3 軌在 y（兩塊）。.cue 與音訊檔要真的在
/// 磁碟上才解析得過，內容由假硬碟給。測試會同時跑，folder 每一項各用各的。
struct CueAlbum {
    CueAlbum(MemoryFixture& f, const QString& folder,
             const QString& xName = QStringLiteral("x.flac"),
             const QString& yName = QStringLiteral("y.flac")) {
        const QString dir = auralis::test::freshTestDir(folder);
        cue = dir + QStringLiteral("\\album.cue");
        auralis::test::writeBytes(dir + QStringLiteral("\\") + xName, "x");
        auralis::test::writeBytes(dir + QStringLiteral("\\") + yName, "y");
        auralis::test::writeBytes(cue, "FILE \"" + xName.toUtf8() +
                                           "\" WAVE\r\n"
                                           "  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n"
                                           "  TRACK 02 AUDIO\r\n    INDEX 01 00:40:00\r\n"
                                           "FILE \"" +
                                           yName.toUtf8() +
                                           "\" WAVE\r\n"
                                           "  TRACK 03 AUDIO\r\n    INDEX 01 00:00:00\r\n");
        const auto loaded = auralis::core::loadCue(cue);
        REQUIRE(loaded.hasValue());
        x = loaded.value().audioPaths.at(0);
        y = loaded.value().audioPaths.at(1);
        f.disk->put(x, makeNoise(cd(), 44100 * 80, 1));
        f.disk->put(y, makeNoise(cd(), 44100 * 34, 2));
        f.sources.add(std::make_shared<RawFactory>(f.disk, true, QStringLiteral("flac")));
    }
    TrackRef track(quint32 number) const { return {cue, number}; }
    QString cue;
    QString x;
    QString y;
};

} // namespace

TEST_CASE("AC-32-1：讀目前曲目的途中跳轉或再點同一首，接著讀，不從頭重來") {
    MemoryFixture f;
    const TrackRef a = f.add("a"); // 兩塊
    const TrackRef c = f.add("c");
    f.reader->gated = a.path;
    f.service.playFrom({a, c}, 0);
    REQUIRE(waitUntil([&] { return f.reader->gate.entered.load(); }));
    int from = 0;
    SECTION("跳轉") {
        f.service.seek(5000);
        from = 5;
    }
    SECTION("再點同一首") {
        f.service.playAt(0);
    }
    SECTION("跳轉之後又點同一首") {
        f.service.seek(5000);
        f.service.playAt(0);
    }
    f.reader->gate.release();
    f.service.waitForStart();
    REQUIRE(f.service.state() == State::Playing);
    CHECK(f.reader->opens(a) == 1);
    CHECK(f.reader->reads == 2);
    CHECK(f.files->contentOpens(a) == 1); // 被取代的那次讀完就好，不開音源
    CHECK(f.files->opens(a) == 0);
    CHECK(f.memory() == Item::On);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= from * 1000 + 1000; }));
    f.service.stop();
    const QByteArray sent = f.captured();
    CHECK(sent == f.dataFrom(a, from).left(sent.size()));
}

TEST_CASE("AC-32-1：讀目前曲目的途中跳轉之後才換首、停止、關閉，仍在下一塊之前放棄") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef c = f.add("c");
    f.reader->gated = a.path;
    f.service.playFrom({a, c}, 0);
    REQUIRE(waitUntil([&] { return f.reader->gate.entered.load(); }));
    f.service.seek(5000);
    int after = 0;
    SECTION("換首") {
        f.service.playAt(1);
        after = 2; // c 的兩塊
    }
    SECTION("停止") {
        f.service.stop();
    }
    SECTION("關閉之後再跳轉") {
        f.disable();
        f.service.seek(6000);
    }
    f.reader->gate.release();
    f.service.waitForStart();
    CHECK(f.reader->reads == 1 + after);
    CHECK(f.reader->opens(a) == 1);
    CHECK(f.files->contentOpens(a) == 0);
}

TEST_CASE("AC-32-1：一份 .cue 有兩個音訊檔，預讀途中下一首換到另一個檔就放棄，同一個檔接著讀") {
    MemoryFixture f;
    const CueAlbum album(f, QStringLiteral("t-222-two-files-queue"));
    const TrackRef a = f.add("a");
    f.reader->gated = album.x;
    f.start({a, album.track(1)});
    REQUIRE(f.drive([&] { return f.reader->gate.entered.load(); }));
    const int reads = f.reader->reads;
    SECTION("另一個檔") {
        f.service.enqueueNext({album.track(3)});
        f.service.poll();
        f.reader->gate.release();
        REQUIRE(f.untilCached({album.y, 0}));
        CHECK(f.reader->reads == reads + 2); // 只有 y 的兩塊
        CHECK_FALSE(f.cached({album.x, 0}));
    }
    SECTION("同一個檔的另一軌") {
        f.service.enqueueNext({album.track(2)});
        f.service.poll();
        f.reader->gate.release();
        REQUIRE(f.untilCached({album.x, 0}));
        CHECK(f.reader->reads == reads + 3);
        CHECK(f.reader->opens(album.x) == 1);
    }
    SECTION("換到另一個檔又換回來") {
        f.service.enqueueNext({album.track(3)});
        f.service.poll();
        f.service.remove({f.service.queue().at(1).id});
        f.service.poll();
        f.reader->gate.release();
        REQUIRE(f.untilCached({album.x, 0}));
        CHECK(f.reader->opens(album.x) == 1);
        CHECK(f.reader->opens(album.y) == 0);
    }
}

TEST_CASE("AC-32-1：兩個音訊檔的檔名只差 U+212A 與 k，預讀途中下一首換過去時也算另一個檔") {
    MemoryFixture f;
    const CueAlbum album(f, QStringLiteral("t-261-kelvin"), QStringLiteral("k.flac"),
                         QStringLiteral("\u212A.flac"));
    REQUIRE(album.x != album.y);
    const TrackRef a = f.add("a");
    f.reader->gated = album.x;
    f.start({a, album.track(1)});
    REQUIRE(f.drive([&] { return f.reader->gate.entered.load(); }));
    const int reads = f.reader->reads;
    f.service.enqueueNext({album.track(3)});
    f.service.poll();
    f.reader->gate.release();
    REQUIRE(f.drive([&] { return f.reader->opens(album.y) == 1; }));
    REQUIRE(f.untilCached({album.y, 0}));
    CHECK(f.reader->reads == reads + 2); // k.flac 不讀完，只有另一個檔的兩塊
    CHECK_FALSE(f.cached({album.x, 0}));
}

TEST_CASE("AC-32-1：一份 .cue 有兩個音訊檔，預讀途中改播另一個檔的分軌就放棄，同一個檔接著讀") {
    MemoryFixture f;
    const CueAlbum album(f, QStringLiteral("t-222-two-files-play"));
    const TrackRef a = f.add("a");
    f.reader->gated = album.x;
    f.start({a, album.track(1), album.track(2), album.track(3)});
    REQUIRE(f.drive([&] { return f.reader->gate.entered.load(); }));
    const int reads = f.reader->reads;
    const auto playing = [&](int index) {
        return f.drive([&] {
            return f.service.state() == State::Playing && f.service.currentIndex() == index;
        });
    };
    SECTION("另一個檔") {
        f.service.playAt(3);
        REQUIRE(playing(3)); // 不用等 x
        CHECK_FALSE(f.reader->gate.released);
        CHECK_FALSE(f.reader->gate.expired);
        f.reader->gate.release();
        REQUIRE(waitUntil([&] { return f.reader->openHandles == 0; }));
        CHECK(f.reader->reads == reads + 2);
    }
    SECTION("同一個檔的另一軌") {
        f.service.playAt(2);
        f.reader->gate.release();
        REQUIRE(playing(2));
        CHECK(f.reader->opens(album.x) == 1);
    }
    CHECK(f.memory() == Item::On);
}

TEST_CASE("AC-32-1：讀下一首的途中換回正在播的那首，不等不要的那首讀完") {
    Gate stat; // 讓預讀執行緒晚一步，變成等開始播放那條讀完的一方
    std::atomic<int> asked{0};
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    f.reader->onStat = [&](const QString& path) {
        if (path == b.path && asked++ == 0) {
            stat.pass();
        }
    };
    f.reader->gated = b.path;
    f.start({a, b});
    f.service.poll();
    REQUIRE(waitUntil([&] { return stat.entered.load(); }));
    f.service.next();
    REQUIRE(waitUntil([&] { return f.reader->gate.entered.load(); }));
    stat.release();
    REQUIRE(waitUntil([&] { return f.service.contentCache().waitingCount() == 1; }));
    const int reads = f.reader->reads;
    SECTION("點正在播的那首") {
        f.service.playAt(0);
    }
    SECTION("暫停再繼續") {
        f.service.pause();
        f.service.play();
    }
    CHECK(waitUntil([&] { return f.service.contentCache().waitingCount() == 0; }, 2000));
    f.reader->gate.release();
    f.service.waitForStart();
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.currentIndex() == 0);
    CHECK(f.memory() == Item::On);
    CHECK(f.reader->reads == reads); // b 停住的那一塊之後沒有再讀
}

TEST_CASE("AC-32-1：自動接續不等讀檔：曲目最後才改的下一首照一般方式開") {
    MemoryFixture f;
    const TrackRef a = f.add("a");
    const TrackRef b = f.add("b");
    const TrackRef c = f.add("c");
    f.reader->gated = c.path;
    SECTION("播完了才加的下一首") {
        f.start({a});
        f.resumeAt(33);
        REQUIRE(waitUntil([&] { return f.service.engine().isFinished(); }));
    }
    SECTION("已經接到舊的下一首") {
        f.start({a, b});
        REQUIRE(f.untilCached(b));
        f.resumeAt(33);
        const quint64 token = f.service.engine().position().token;
        REQUIRE(waitUntil([&] { return f.service.engine().position().token != token; }));
    }
    f.service.enqueueNext({c}); // 還沒輪詢：服務以為還在播 a
    REQUIRE(f.untilPlaying(c));
    CHECK_FALSE(f.reader->gate.entered);
    CHECK(f.reader->opens(c) == 0);
    CHECK(f.files->opens(c) == 1);
    CHECK(f.fallback() == MemoryFallback::NotReady);
}

TEST_CASE("AC-32-1：播放中把上限調低，讀好的下一首重新判斷，正在播的不受影響") {
    MemoryFixture f;
    const TrackRef a = f.add("a", 45.0);
    const TrackRef b = f.add("b");
    f.start({a, b});
    REQUIRE(f.untilCached(b));
    const int stats = f.reader->stats;
    f.enable(kMiB);
    CHECK(f.cached(a));
    CHECK_FALSE(f.cached(b));
    CHECK(f.memory() == Item::On);
    REQUIRE(waitUntil([&] { return f.reader->stats > stats; })); // 預讀執行緒重新看過
    f.service.seek(44000);
    REQUIRE(f.untilPlaying(b));
    CHECK(f.memory() == Item::Off);
    CHECK(f.fallback() == MemoryFallback::TooLarge);
    CHECK(f.reader->opens(b) == 1);
}
