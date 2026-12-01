// 取樣率轉換的關閉與出錯（US-20 AC-20-3、AC-20-7，T-129）：播放中關閉或轉換器回報錯誤時，
// 丟掉緩衝裡還沒播的部分、從目前位置以原取樣率重開裝置，之後逐位元相同（同 AC-02-1）。
#include "output_fixture.h"

#include "../audio/dop_test_sink.h"
#include "../audio/fake_dsd_converter.h"
#include "../audio/fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>

using auralis::RateConversionStatus;
using auralis::test::capsTo192;
using auralis::test::FakeRateConverter;
using RateState = RateConversionStatus::State;

namespace {

/// 第二次開裝置的那一段：照原取樣率、從某個位置起和來源逐位元相同，回傳那個位置（框）。
/// 對不上時回傳 -1。
qint64 resumedBitPerfect(const CaptureBackend::Session& session, const QByteArray& pcm) {
    if (!(session.format == cd()) || session.data.size() < 1024) {
        return -1;
    }
    const qsizetype at = pcm.indexOf(session.data.left(1024));
    if (at < 0 || at % cd().bytesPerFrame() != 0) {
        return -1;
    }
    return startsWithThenSilence(session.data, pcm.mid(at)) ? at / cd().bytesPerFrame() : -1;
}

struct ConverterFixture : Fixture {
    ConverterFixture() {
        device("a").caps = capsTo192();
        track = add(QStringLiteral("t"), 4.0);
        pcm = sourceFactory->tracks.at(track.path).second;
        processors.setRateConverter(converter);
        REQUIRE(service.switchOutput(choice("a")).hasValue());
    }
    QList<CaptureBackend::Session> sessions() const { return factory->last->capture().sessions(); }

    std::shared_ptr<FakeRateConverter> converter = std::make_shared<FakeRateConverter>(16, 176400);
    TrackRef track;
    QByteArray pcm;
};

} // namespace

TEST_CASE("AC-20-3：播放中關閉轉換器，從目前位置以原取樣率重開，之後回到位元完美") {
    ConverterFixture f;
    QSignalSpy rateChanged(&f.service, &PlaybackService::rateConversionChanged);
    f.service.playFrom({f.track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 1000; }));
    CHECK(f.service.rateConversion().state == RateState::Converting);
    CHECK(f.service.rateConversion().outputRate == 176400);
    CHECK(f.service.outputStatus().deviceFormat.rate == 176400);
    CHECK_FALSE(f.service.outputStatus().bitPerfect);
    REQUIRE(rateChanged.size() >= 1);

    const qint64 at = f.service.positionMs();
    f.processors.setRateConverter(nullptr);
    REQUIRE(f.drive([&] { return f.sessions().size() == 2; }));
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.rateConversion().state == RateState::Off);
    CHECK(f.service.outputStatus().bitPerfect);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    const auto sessions = f.sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(sessions[0].format.rate == 176400);
    const qint64 resumed = resumedBitPerfect(sessions[1], f.pcm);
    REQUIRE(resumed >= 0);
    // 從關閉時的位置附近繼續（輪詢的間隔加上判斷的時間）
    CHECK(std::abs(resumed * 1000 / 44100 - at) <= 300);
}

TEST_CASE("AC-20-7：轉換器回報錯誤時核心關掉它、發通知，以原取樣率從目前位置繼續") {
    ConverterFixture f;
    QSignalSpy failed(&f.service, &PlaybackService::rateConverterFailed);
    f.service.playFrom({f.track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
    f.converter->failAfter = f.converter->processCalls.load() + 3;
    REQUIRE(f.drive([&] { return failed.size() == 1 && f.sessions().size() == 2; }));
    CHECK(failed.at(0).at(0).toString() == QStringLiteral("假的轉換器錯誤"));
    // 處理器鏈裡的轉換器被拿掉（等於模組呼叫 setRateConverter(nullptr)）
    CHECK(f.processors.rateConverter().converter == nullptr);
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.rateConversion().state == RateState::Off);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    const auto sessions = f.sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(resumedBitPerfect(sessions[1], f.pcm) >= 0);
    CHECK(failed.size() == 1);
}

TEST_CASE("AC-20-1：播放中開啟轉換器，從目前位置以升頻後的取樣率重開") {
    ConverterFixture f;
    f.processors.setRateConverter(nullptr);
    f.service.playFrom({f.track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
    CHECK(f.service.rateConversion().state == RateState::Off);
    CHECK(f.service.outputStatus().bitPerfect);
    f.processors.setRateConverter(f.converter);
    REQUIRE(f.drive([&] { return f.sessions().size() == 2; }));
    CHECK(f.service.rateConversion().state == RateState::Converting);
    CHECK(f.sessions()[1].format.rate == 176400);
    f.service.stop();
    CHECK(f.service.rateConversion().state == RateState::Off);
}

TEST_CASE("AC-28-5：調變成 DSD 時狀態是 ToDsd、非位元完美；關閉時回到原取樣率的 PCM") {
    ConverterFixture f;
    f.outputs.setDsdSink(std::make_shared<auralis::test::StatelessDopSink>());
    f.processors.setRateConverter(std::make_shared<auralis::test::FakeDsdConverter>(2822400));
    f.service.playFrom({f.track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
    CHECK(f.service.rateConversion().state == RateState::ToDsd);
    CHECK(f.service.rateConversion().outputRate == 2822400);
    CHECK(f.service.outputStatus().deviceFormat.rate == 176400); // DoP：DSD64 ÷ 16
    CHECK_FALSE(f.service.outputStatus().bitPerfect);
    f.processors.setRateConverter(nullptr);
    REQUIRE(f.drive([&] { return f.sessions().size() == 2; }));
    CHECK(f.service.rateConversion().state == RateState::Off);
    CHECK(f.service.outputStatus().bitPerfect);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    CHECK(resumedBitPerfect(f.sessions()[1], f.pcm) >= 0);
}

TEST_CASE("AC-20-1：暫停時保留這首的轉換狀態，處理說明照處理順序") {
    ConverterFixture f;
    f.service.setVolume(70);
    f.service.playFrom({f.track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 200; }));
    CHECK(f.service.outputStatus().reasons ==
          QStringList{QStringLiteral("升頻 44.1 → 176.4 kHz"), QStringLiteral("音量 70%")});
    f.service.pause();
    CHECK(f.service.rateConversion().state == RateState::Converting);
    CHECK(f.service.rateConversion().sourceRate == 44100);
    f.service.stop();
}
