// DSD 重新調變經播放服務（US-31，T-223）：狀態快照的六段（AC-31-2）、播放中開關從目前位置重開、
// 播放中改音量與處理器設定（AC-31-3）、外掛出錯改回直通（AC-20-7）。
#include "output_fixture.h"

#include "../audio/fake_rate_converter.h"
#include "../audio/remodulate_fixture.h"

#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>

using auralis::PlaybackSnapshot;
using auralis::test::dsdCaps;
using auralis::test::dsdOutputFormat;
using auralis::test::FakeDsdToPcm;
using auralis::test::FakeRemodulator;
using auralis::test::floatPcm;
using auralis::test::PassthroughDsdSink;
using auralis::test::randomDsdBytes;
using auralis::test::RecordingProcessorFactory;
using RateState = auralis::RateConversionStatus::State;

namespace {

const QString kChain = QStringLiteral("DSD64 → PCM 352.8 kHz → DSD256（重新調變）");

struct RemodulateFixture : Fixture {
    explicit RemodulateFixture(bool on = true) {
        device("a").caps = dsdCaps();
        sourceFactory->tracks[track.path] = {dsdOutputFormat(2822400), dsd};
        outputs.setDsdSink(std::make_shared<PassthroughDsdSink>());
        outputs.setDsdToPcm(std::make_shared<FakeDsdToPcm>());
        processors.setRateConverter(converterFor(on));
        REQUIRE(service.switchOutput(choice("a")).hasValue());
    }
    /// 開關改變時模組會換一個新的轉換器。
    std::shared_ptr<FakeRemodulator> converterFor(bool on) {
        converter = std::make_shared<FakeRemodulator>();
        converter->accepts = on;
        return converter;
    }
    QList<CaptureBackend::Session> sessions() const { return factory->last->capture().sessions(); }
    /// 最後一段是 DSD64 直通、從 atMs 附近接續原本的位元流。
    bool directFrom(qint64 atMs) const {
        const auto last = sessions().last();
        const qsizetype at = dsd.indexOf(last.data.left(1024));
        const qsizetype size = std::min(last.data.size(), dsd.size() - at);
        return last.format == dsdOutputFormat(2822400) && at >= 0 && at % 8 == 0 &&
               std::abs(at / 8 * 1000 / 88200 - atMs) <= 300 &&
               last.data.left(size) == dsd.mid(at, size);
    }

    TrackRef track{QStringLiteral("dsd.mem"), 0};
    QByteArray dsd = randomDsdBytes(88200 * 4); // 4 秒
    std::shared_ptr<FakeRemodulator> converter;
};

} // namespace

TEST_CASE("AC-31-2：快照的六段寫出 DSD64、PCM 352.8 kHz、DSD256，標示非位元完美") {
    RemodulateFixture f;
    f.processors.add(std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 1.0),
                     200);
    f.service.playFrom({f.track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 100; }));
    const PlaybackSnapshot s = f.service.snapshot();
    const AudioFormat pcm = floatPcm(352800);
    const AudioFormat out = dsdOutputFormat(11289600);
    const auto stage = [&](std::size_t i, bool bypassed, const AudioFormat& format,
                           const QString& detail) {
        CAPTURE(i);
        CHECK(s.path[i].bypassed == bypassed);
        CHECK(s.path[i].format == format);
        CHECK(s.path[i].detail == detail);
    };
    stage(PlaybackSnapshot::Source, false, dsdOutputFormat(2822400), {});
    stage(PlaybackSnapshot::Decode, false, pcm, QStringLiteral("DSD 轉 PCM"));
    stage(PlaybackSnapshot::Dsp, false, pcm, QStringLiteral("等化器"));
    stage(PlaybackSnapshot::RateConversion, true, pcm, {});
    stage(PlaybackSnapshot::Modulation, false, out, QStringLiteral("DSD256"));
    stage(PlaybackSnapshot::Output, false, out, QStringLiteral("測試輸出"));
    CHECK_FALSE(s.bitPerfect);
    CHECK(s.reasons == QStringList{kChain, QStringLiteral("等化器")});
    CHECK(f.service.outputStatus().reasons == s.reasons);
    CHECK_FALSE(f.service.outputStatus().bitPerfect);
    CHECK(f.service.rateConversion().state == RateState::DsdRemodulated);
    CHECK(f.service.rateConversion().intermediateRate == 352800);
    CHECK(f.service.volumeAvailable());
}

TEST_CASE("AC-31-1：播放中開、關重新調變，都從目前位置重開；關閉後是原封不動的直通") {
    RemodulateFixture f(false);
    f.service.playFrom({f.track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
    CHECK(f.service.rateConversion().state == RateState::Dsd);
    CHECK(f.service.outputStatus().bitPerfect);

    qint64 at = f.service.positionMs();
    f.processors.setRateConverter(f.converterFor(true));
    REQUIRE(f.drive([&] { return f.sessions().size() == 2; }));
    REQUIRE(f.drive([&] { return f.service.positionMs() >= at + 300; }));
    CHECK(f.service.rateConversion().state == RateState::DsdRemodulated);
    CHECK(f.sessions()[1].format == dsdOutputFormat(11289600));
    CHECK(f.service.positionMs() < at + 1500);

    at = f.service.positionMs();
    f.processors.setRateConverter(f.converterFor(false));
    REQUIRE(f.drive([&] { return f.sessions().size() == 3; }));
    CHECK(f.service.rateConversion().state == RateState::Dsd);
    CHECK(f.service.outputStatus().bitPerfect);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    CHECK(f.directFrom(at));
}

TEST_CASE("AC-31-3：重新調變時可以調音量，播放中改音量不重開；處理器設定改變從目前位置重開") {
    RemodulateFixture f;
    f.service.playFrom({f.track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
    f.service.setVolume(50);
    CHECK(f.service.outputStatus().reasons == QStringList{kChain, QStringLiteral("音量 50%")});
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 1200; }));
    CHECK(f.sessions().size() == 1);
    const qint64 at = f.service.positionMs();
    f.processors.requestRedo();
    REQUIRE(f.drive([&] { return f.sessions().size() == 2; }));
    REQUIRE(f.drive([&] { return f.service.positionMs() >= at; }));
    CHECK(f.service.rateConversion().state == RateState::DsdRemodulated);
    CHECK(f.service.positionMs() < at + 1000);
}

TEST_CASE("AC-20-7：重新調變的外掛出錯時關掉它、發通知，從目前位置以直通繼續") {
    RemodulateFixture f;
    QSignalSpy failed(&f.service, &PlaybackService::rateConverterFailed);
    f.service.playFrom({f.track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
    const qint64 at = f.service.positionMs();
    f.converter->failAfter = f.converter->processCalls.load() + 3;
    REQUIRE(f.drive([&] { return failed.size() == 1 && f.sessions().size() == 2; }));
    CHECK(failed.at(0).at(0).toString() == QStringLiteral("假的調變錯誤"));
    CHECK(f.processors.rateConverter().converter == nullptr);
    CHECK(f.service.outputStatus().bitPerfect);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    // 出錯前緩衝裡已經轉好的（約半秒）會先送完
    CHECK((f.directFrom(at) || f.directFrom(at + 300) || f.directFrom(at + 600)));
}
