// 狀態快照的「這次播放」（US-32 AC-32-6、US-37 AC-37-4，T-211）：欠載與時間跨暫停、換首、
// 重開裝置累計，停止才歸零；30 秒一格的最低水位最多 60 格。
#include "snapshot_fixture.h"

#include "../audio/fake_rate_converter.h"
#include "playback/playback_service_session.h"

using auralis::core::PlaybackSession;
using auralis::test::capsTo192;
using auralis::test::FakeRateConverter;

TEST_CASE("AC-32-6：30 秒播放時間一格，最多 60 格；沒量到的格是 -1") {
    PlaybackSession session;
    CHECK_FALSE(session.isActive());
    session.begin(5);
    CHECK(session.isActive());
    CHECK(session.history() == QList<double>{-1});
    CHECK(session.lowestMs() == -1);

    session.advance(20000, 600, 5);
    session.advance(9999, 500, 5);
    CHECK(session.history() == QList<double>{500});
    session.advance(1, 550, 5); // 剛好 30 秒：換下一格
    CHECK(session.history() == QList<double>{500, -1});
    session.advance(100, 620, 5);
    session.advance(100, -1, 5); // 這段沒量到，不改變
    CHECK(session.history() == QList<double>{500, 620});
    CHECK(session.lowestMs() == 500);
    CHECK(session.playedMs() == 30200);

    for (int slot = 0; slot < 100; ++slot) {
        session.advance(PlaybackSession::kSlotMs, 1000 + slot, 5);
    }
    REQUIRE(session.history().size() == PlaybackSession::kMaxSlots);
    // 最後一格是剛開始的這 30 秒，它的前一格是最後量到的
    CHECK(session.history().last() == -1);
    CHECK(session.history().at(58) == 1099);
    CHECK(session.history().first() == 1041);
    CHECK(session.lowestMs() == 500);

    session.advance(PlaybackSession::kSlotMs * 1000, -1, 5);
    CHECK(session.history() == QList<double>(60, -1));
}

TEST_CASE("AC-32-6：欠載的那一格與整次的最低水位是 0，次數只算這次播放開始之後的") {
    PlaybackSession session;
    session.begin(7);
    session.advance(30000, 600, 7);
    CHECK(session.underruns() == 0);
    session.advance(100, 580, 9);
    CHECK(session.underruns() == 2);
    CHECK(session.lowestMs() == 0);
    CHECK(session.history() == QList<double>{600, 0});
    session.advance(30000, 600, 9);
    session.advance(100, 590, 9);
    CHECK(session.underruns() == 2);
    CHECK(session.history() == QList<double>{600, 0, 590});
    session.end();
    CHECK_FALSE(session.isActive());
    session.advance(100, 100, 10); // 沒有在播：不累計
    CHECK(session.playedMs() == 0);
}

TEST_CASE("AC-32-6：暫停再繼續時欠載與時間不歸零、不重複算，暫停的時間不計") {
    SnapshotFixture f;
    f.service.playFrom({f.add(QStringLiteral("t"), 9.0)}, 0);
    REQUIRE(f.measured());
    REQUIRE(f.holdUntil([&] { return f.service.engine().underruns() >= 2; }));
    REQUIRE(f.drive([&] { return f.service.snapshot().bufferMs > 300; }));
    f.service.pause();
    REQUIRE(f.service.state() == State::Paused);
    const PlaybackSnapshot paused = f.service.snapshot();
    CHECK(paused.state == SnapshotState::Paused);
    CHECK(paused.underruns == f.service.engine().underruns());
    CHECK(paused.underruns >= 2);
    CHECK(paused.playedMs > 0);
    CHECK(paused.bufferMs > 0); // 保留暫停前最後的值

    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(f.service.snapshot() == paused);
    f.service.play();
    CHECK(f.service.snapshot().underruns == paused.underruns); // 還在開檔：上一次的值
    f.service.waitForStart();
    REQUIRE(f.service.state() == State::Playing);
    CHECK(f.service.snapshot().playedMs == paused.playedMs);
    REQUIRE(f.drive([&] { return f.service.snapshot().playedMs >= paused.playedMs + 500; }));
    f.service.poll();
    const PlaybackSnapshot resumed = f.service.snapshot();
    CHECK(resumed.underruns == paused.underruns + f.service.engine().underruns());
    CHECK(resumed.playedMs < paused.playedMs + 5000);
    CHECK(resumed.bufferLowestMs == 0);

    // 繼續之後再欠載：引擎從 0 算起，這次播放接著累加
    REQUIRE(f.holdUntil([&] { return f.service.engine().underruns() >= 1; }));
    REQUIRE(f.drive([&] { return f.service.snapshot().bufferMs > 300; }));
    // 水位是即時值，次數在輪詢時才更新：最後一次輪詢之後可能又欠載過
    f.service.poll();
    CHECK(f.service.snapshot().underruns == paused.underruns + f.service.engine().underruns());
}

TEST_CASE("AC-32-6：播放中重開（關閉升頻）與換輸出失敗換回，都還是同一次播放") {
    SnapshotFixture f;
    f.device("a").caps = capsTo192();
    f.processors.setRateConverter(std::make_shared<FakeRateConverter>(16, 176400));
    f.service.playFrom({f.add(QStringLiteral("t"), 9.0)}, 0);
    REQUIRE(f.measured());
    REQUIRE(f.holdUntil([&] { return f.service.engine().underruns() >= 2; }));
    REQUIRE(f.drive([&] { return f.service.snapshot().bufferMs > 300; }));
    f.service.poll(); // 次數在輪詢時才更新
    const PlaybackSnapshot before = f.service.snapshot();
    CHECK(before.underruns >= 2);

    f.processors.setRateConverter(nullptr);
    REQUIRE(f.drive([&] { return f.service.outputStatus().deviceFormat.rate == 44100; }));
    f.service.poll(); // 重開只結算關掉前的次數，新的要輪詢才有
    PlaybackSnapshot after = f.service.snapshot();
    CHECK(after.underruns == before.underruns + f.service.engine().underruns());
    CHECK(after.playedMs >= before.playedMs);
    CHECK(after.path[PlaybackSnapshot::Output].format == cd());

    f.device("b").busy = true;
    const qint64 total = after.underruns;
    const qint64 played = after.playedMs;
    CHECK_FALSE(f.service.switchOutput(f.choice("b")).hasValue());
    REQUIRE(f.service.state() == State::Playing);
    after = f.service.snapshot();
    CHECK(after.underruns >= total);
    CHECK(after.playedMs >= played);
    CHECK(after.bufferLowestMs == 0);
}

TEST_CASE("AC-37-4：換首的空檔回傳上一次的值；停止後與還沒播時全部是不知道") {
    SnapshotFixture f;
    CHECK(f.service.snapshot() == PlaybackSnapshot{});
    f.service.playFrom({f.add(QStringLiteral("t1"), 5.0), f.add(QStringLiteral("t2"), 5.0)}, 0);
    CHECK(f.service.snapshot() == PlaybackSnapshot{}); // 還在開檔、狀態仍是停止
    REQUIRE(f.measured());
    f.service.next();
    const PlaybackSnapshot between = f.service.snapshot(); // 引擎在背景執行緒手上
    CHECK(between.state == SnapshotState::Playing);
    CHECK(between.bufferMs > 0);
    CHECK(between.path[PlaybackSnapshot::Source].format == cd());
    f.service.waitForStart();
    CHECK(f.service.snapshot().playedMs >= between.playedMs);

    f.service.stop();
    const PlaybackSnapshot stopped = f.service.snapshot();
    CHECK(stopped == PlaybackSnapshot{});
    CHECK(stopped.bufferMs == -1);
    CHECK(stopped.bufferLowestMs == -1);
    CHECK(stopped.underruns == -1);
    CHECK(stopped.playedMs == -1);
    CHECK(stopped.deviceBufferMs == -1);
    CHECK(stopped.lowInterference.deferredJobs == -1);
    CHECK(stopped.bufferHistoryMs.isEmpty());

    // 停止之後再播是新的一次
    f.service.play();
    f.service.waitForStart();
    REQUIRE(f.service.state() == State::Playing);
    CHECK(f.service.snapshot().playedMs < between.playedMs);
}
