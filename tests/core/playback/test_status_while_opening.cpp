// 換首開檔途中的輸出狀態（AC-02-3，T-215）：下一首還在背景開檔時改音量、暫停，位元完美與原因
// 要保留換首前的樣子、只換音量那一項；開好之後才換成新曲目的實際狀態。
#include "gated_factory.h"

#include "../audio/dop_test_sink.h"
#include "../audio/fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>

using auralis::RateConversionStatus;
using auralis::test::capsTo192;
using auralis::test::FakeRateConverter;
using auralis::test::StatelessDopSink;
using RateState = RateConversionStatus::State;

namespace {

struct OpeningFixture : Fixture {
    OpeningFixture() {
        sources.add(gate); // 後註冊的優先
        // 1 倍速，曲目 60 秒：換首之前不會自己預開下一首
        device("a").speed = 1.0;
    }
    ~OpeningFixture() { gate->released = true; } // 中途失敗時解構服務會等開檔

    /// 播 a；b 是開檔會卡住的下一首。
    void playFirst(const TrackRef& a, const TrackRef& b) {
        gate->gatedPath = b.path;
        service.playFrom({a, b}, 0);
        service.waitForStart();
        REQUIRE(service.state() == State::Playing);
    }
    /// 按下一首，等背景真的在開檔（引擎已經停了）。
    void nextUntilOpening() {
        service.next();
        waitOpening();
        REQUIRE(service.state() == State::Playing);
    }
    void waitOpening() {
        for (int i = 0; i < 5000 && !gate->opening.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(gate->opening.load());
    }
    void finishOpening() {
        gate->released = true;
        service.waitForStart();
    }
    /// 輸出狀態與快照都是這些原因（有原因就不是位元完美）。
    void checkReasons(const QStringList& reasons) const {
        CHECK(service.outputStatus().reasons == reasons);
        CHECK(service.outputStatus().bitPerfect == reasons.isEmpty());
        CHECK(service.snapshot().reasons == reasons);
        CHECK(service.snapshot().bitPerfect == reasons.isEmpty());
    }

    std::shared_ptr<GatedFactory> gate = std::make_shared<GatedFactory>(sourceFactory);
};

const QString kShared = QStringLiteral("共享模式");

AudioFormat cd48() {
    AudioFormat format = cd();
    format.rate = 48000;
    return format;
}

} // namespace

TEST_CASE("AC-02-3：換首開檔途中改音量，輸出本身的原因還在、只換音量那一項；接著暫停也正確") {
    OpeningFixture f;
    f.device("a").signalChange = kShared;
    f.playFirst(f.add("a", 60.0), f.add("b", 60.0));
    f.checkReasons({kShared});
    const OutputStatus before = f.service.outputStatus();

    f.nextUntilOpening();
    f.service.setVolume(50);
    f.checkReasons({QStringLiteral("音量 50%"), kShared});
    CHECK(f.service.outputStatus().backend == before.backend);
    CHECK(f.service.outputStatus().sourceFormat == before.sourceFormat);
    CHECK(f.service.outputStatus().deviceFormat == before.deviceFormat);
    f.service.setVolume(30);
    f.checkReasons({QStringLiteral("音量 30%"), kShared});

    // 開檔做完之前暫停：取消換首，停在原本那首
    f.service.pause();
    REQUIRE(f.service.state() == State::Paused);
    f.checkReasons({QStringLiteral("音量 30%"), kShared});
    f.service.setVolume(40);
    f.checkReasons({QStringLiteral("音量 40%"), kShared});
    f.service.setVolume(100);
    f.checkReasons({kShared});

    // 被取消的開檔晚到也不改變狀態
    f.finishOpening();
    CHECK(f.service.state() == State::Paused);
    CHECK(f.service.outputStatus() == before);
}

TEST_CASE("AC-02-3：本來位元完美，換首開檔途中改成 50% 立刻不是位元完美並列出音量") {
    OpeningFixture f;
    f.playFirst(f.add("a", 60.0), f.add("b", 60.0));
    f.checkReasons({});
    f.nextUntilOpening();
    QSignalSpy changed(&f.service, &PlaybackService::outputStatusChanged);
    f.service.setVolume(50);
    f.checkReasons({QStringLiteral("音量 50%")});
    CHECK(changed.size() == 1);
    f.service.setVolume(100);
    f.checkReasons({});
    CHECK(changed.size() == 2);
}

TEST_CASE("AC-02-3：換首開檔途中改過音量，開好之後換成新曲目的實際狀態") {
    OpeningFixture f;
    f.device("a").signalChange = kShared;
    f.playFirst(f.add("a", 60.0), f.add("b", 60.0, cd48()));
    f.nextUntilOpening();
    f.service.setVolume(50);
    CHECK(f.service.outputStatus().sourceFormat == cd());
    f.finishOpening();
    REQUIRE(f.service.state() == State::Playing);
    REQUIRE(f.service.currentIndex() == 1);
    CHECK(f.service.outputStatus().sourceFormat == cd48());
    CHECK(f.service.outputStatus().deviceFormat == cd48());
    f.checkReasons({QStringLiteral("音量 50%"), kShared});
}

TEST_CASE("AC-02-3：升頻播放中換首，開檔途中改音量與暫停都保留升頻狀態，不發假的變更") {
    OpeningFixture f;
    f.device("a").caps = capsTo192();
    f.processors.setRateConverter(std::make_shared<FakeRateConverter>(16, 176400));
    f.playFirst(f.add("a", 60.0), f.add("b", 60.0));
    const RateConversionStatus rate = f.service.rateConversion();
    REQUIRE(rate.state == RateState::Converting);
    const QStringList before = f.service.outputStatus().reasons;
    REQUIRE(before.size() == 1);

    f.nextUntilOpening();
    QSignalSpy rateChanged(&f.service, &PlaybackService::rateConversionChanged);
    QSignalSpy available(&f.service, &PlaybackService::volumeAvailableChanged);
    f.service.setVolume(50);
    f.checkReasons({before.at(0), QStringLiteral("音量 50%")});
    f.service.pause();
    f.service.setVolume(100);
    f.checkReasons(before);
    CHECK(f.service.rateConversion() == rate);
    CHECK(rateChanged.isEmpty());
    CHECK(available.isEmpty());
}

TEST_CASE("AC-02-3：DSD 直通播放中換首，開檔途中改音量不會變成可以調音量，也不列出音量") {
    OpeningFixture f;
    f.outputs.setDsdSink(std::make_shared<StatelessDopSink>());
    AudioFormat dsd64;
    dsd64.dsdRate = 2822400;
    dsd64.bits = 1;
    dsd64.container = 32;
    dsd64.channels = 2;
    const TrackRef a{QStringLiteral("dsd.mem"), 0};
    f.sourceFactory->tracks[a.path] = {
        dsd64, QByteArray(qsizetype{2822400 / 32} * 20 * dsd64.bytesPerFrame(), '\x69')};
    f.playFirst(a, f.add("b", 60.0));
    REQUIRE_FALSE(f.service.volumeAvailable());

    f.nextUntilOpening();
    QSignalSpy available(&f.service, &PlaybackService::volumeAvailableChanged);
    f.service.setVolume(50);
    CHECK_FALSE(f.service.volumeAvailable());
    CHECK(available.isEmpty());
    f.checkReasons({});
    // 開好的下一首是 PCM：這時才能調，音量列進原因
    f.finishOpening();
    REQUIRE(f.service.state() == State::Playing);
    CHECK(f.service.volumeAvailable());
    CHECK(available.size() == 1);
    f.checkReasons({QStringLiteral("音量 50%")});
}

TEST_CASE("AC-02-3：從停止開始播的開檔途中改音量，照舊沒有輸出狀態，開好才有") {
    OpeningFixture f;
    f.device("a").signalChange = kShared;
    const TrackRef a = f.add("a", 60.0);
    f.gate->gatedPath = a.path;
    f.service.playFrom({a}, 0);
    f.waitOpening();
    REQUIRE(f.service.state() == State::Stopped);
    f.service.setVolume(50);
    CHECK(f.service.outputStatus() == OutputStatus{});
    f.finishOpening();
    REQUIRE(f.service.state() == State::Playing);
    f.checkReasons({QStringLiteral("音量 50%"), kShared});
}

TEST_CASE("AC-02-3：換首開檔途中改過音量，按停止或裝置錯誤停止後清掉輸出狀態") {
    OpeningFixture f;
    f.device("a").signalChange = kShared;
    f.playFirst(f.add("a", 60.0), f.add("b", 60.0));
    OutputStatus expected;
    SECTION("按停止") {
        f.nextUntilOpening();
        f.service.setVolume(50);
        f.service.stop();
    }
    SECTION("下一首開裝置時被佔用") {
        f.device("a").busy = true;
        f.nextUntilOpening();
        f.service.setVolume(50);
        f.finishOpening();
        expected.error = QStringLiteral("裝置被其他程式使用中");
    }
    CHECK(f.service.state() == State::Stopped);
    CHECK(f.service.outputStatus() == expected);
}
