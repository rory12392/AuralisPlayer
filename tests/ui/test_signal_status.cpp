// 播放引擎狀態的 QML 單例 SignalStatus（US-37 AC-37-4、US-32 AC-32-6，T-211）：
// 有人看才更新、每秒 4 次；停止時數值是「不知道」（-1）。用假的 PlaybackService。
#include "fake_playback_service.h"
#include "shell/signal_status_controller.h"

#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>
#include <QTest>

using auralis::AudioFormat;
using auralis::PlaybackSnapshot;
using auralis::test::FakePlaybackService;
using auralis::ui::SignalStatusController;

TEST_CASE("AC-37-4：沒有觀看者時計時器不跑、不讀快照；有人看才更新，最後一個離開就停") {
    FakePlaybackService service;
    SignalStatusController status(service);
    QTest::qWait(SignalStatusController::kUpdateMs * 2);
    CHECK_FALSE(status.isUpdating());
    CHECK(service.snapshotReads == 0);

    status.addViewer();
    CHECK(status.isUpdating());
    CHECK(service.snapshotReads == 1); // 立刻更新一次
    status.addViewer();
    QTest::qWait(1100);
    CHECK(service.snapshotReads >= 3);
    CHECK(service.snapshotReads <= 6); // 每秒 4 次

    status.removeViewer();
    CHECK(status.isUpdating());
    status.removeViewer();
    CHECK_FALSE(status.isUpdating());
    const int reads = service.snapshotReads;
    QTest::qWait(SignalStatusController::kUpdateMs * 2);
    CHECK(service.snapshotReads == reads);

    // 多呼叫的 removeViewer() 不會讓下一個觀看者收不到更新
    status.removeViewer();
    status.addViewer();
    CHECK(status.isUpdating());
}

TEST_CASE("AC-32-6：停止時數值是不知道（-1）、六段都沒有格式") {
    FakePlaybackService service;
    SignalStatusController status(service);
    status.addViewer();
    CHECK(status.state() == SignalStatusController::State::Stopped);
    CHECK(status.bufferMs() == -1);
    CHECK(status.bufferFullMs() == -1);
    CHECK(status.bufferLowestMs() == -1);
    CHECK(status.bufferHistoryMs().isEmpty());
    CHECK(status.underruns() == -1);
    CHECK(status.playedMs() == -1);
    CHECK(status.deviceBufferMs() == -1);
    REQUIRE(status.path().size() == 6);
    for (const QVariant& stage : status.path()) {
        CHECK_FALSE(stage.toMap().value(QStringLiteral("valid")).toBool());
    }
    const QVariantMap low = status.lowInterference();
    CHECK(low.size() == 6);
    for (const QVariant& item : low) {
        CHECK(item.toInt() == -1);
    }
}

TEST_CASE("AC-37-4：播放中照快照交出原始數值，內容改變才發 changed") {
    FakePlaybackService service;
    SignalStatusController status(service);
    QSignalSpy changed(&status, &SignalStatusController::changed);
    status.addViewer();
    CHECK(changed.isEmpty()); // 還是停止

    PlaybackSnapshot& snapshot = service.snapshotValue;
    snapshot.state = PlaybackSnapshot::State::Paused;
    snapshot.path[PlaybackSnapshot::RateConversion] = {
        false, AudioFormat{352800, 24, 32, 2, false, 0}, QStringLiteral("44.1 → 352.8 kHz")};
    snapshot.processors = {QStringLiteral("等化器")};
    snapshot.bitPerfect = false;
    snapshot.reasons = {QStringLiteral("等化器")};
    snapshot.bufferMs = 612.5;
    snapshot.bufferHistoryMs = {600, 0};
    snapshot.underruns = 2;
    snapshot.playedMs = 31000;
    REQUIRE(changed.wait(2000));
    CHECK(status.state() == SignalStatusController::State::Paused);
    const QVariantMap stage =
        status.path().at(static_cast<int>(SignalStatusController::Stage::RateConversion)).toMap();
    CHECK_FALSE(stage.value(QStringLiteral("bypassed")).toBool());
    CHECK(stage.value(QStringLiteral("rate")).toInt() == 352800);
    CHECK(stage.value(QStringLiteral("bits")).toInt() == 24);
    CHECK(stage.value(QStringLiteral("detail")).toString() == QStringLiteral("44.1 → 352.8 kHz"));
    CHECK(status.processors() == QStringList{QStringLiteral("等化器")});
    CHECK_FALSE(status.bitPerfect());
    CHECK(status.bufferMs() == 612.5);
    CHECK(status.bufferHistoryMs() == QList<double>{600, 0});
    CHECK(status.underruns() == 2);
    CHECK(status.playedMs() == 31000);
    QTest::qWait(SignalStatusController::kUpdateMs * 2);
    CHECK(changed.size() == 1);
}

TEST_CASE("AC-32-6：記憶體播放退回的原因換成固定的字串，沒有退回時是空的") {
    using auralis::MemoryFallback;
    FakePlaybackService service;
    service.snapshotValue.state = PlaybackSnapshot::State::Playing;
    SignalStatusController status(service);
    const std::pair<MemoryFallback, const char*> cases[]{
        {MemoryFallback::TooLarge, "tooLarge"},
        {MemoryFallback::LowMemory, "lowMemory"},
        {MemoryFallback::Unsupported, "unsupported"},
        {MemoryFallback::ReadFailed, "readFailed"},
        {MemoryFallback::NotReady, "notReady"},
        {MemoryFallback::NextTrack, "nextTrack"},
        {MemoryFallback::None, ""}};
    for (const auto& [reason, text] : cases) {
        CAPTURE(text);
        service.snapshotValue.lowInterference.memoryFallback = reason;
        status.addViewer(); // 第一個觀看者馬上讀一次
        CHECK(status.memoryFallback() == QLatin1String(text));
        CHECK(status.property("memoryFallback").toString() == QLatin1String(text));
        status.removeViewer();
    }
}

TEST_CASE("AC-32-6：裝置緩衝的實際長度與有沒有退回裝置預設照快照交出") {
    FakePlaybackService service;
    SignalStatusController status(service);
    QSignalSpy changed(&status, &SignalStatusController::changed);
    status.addViewer();
    CHECK_FALSE(status.deviceBufferFellBack());

    service.snapshotValue.state = PlaybackSnapshot::State::Playing;
    service.snapshotValue.deviceBufferMs = 10;
    service.snapshotValue.deviceBufferFellBack = true;
    REQUIRE(changed.wait(2000));
    CHECK(status.deviceBufferMs() == 10);
    CHECK(status.deviceBufferFellBack());
    CHECK(status.property("deviceBufferFellBack").toBool());
}
