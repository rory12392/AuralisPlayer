// 狀態快照的訊號路徑（US-37 AC-37-4，T-211）：六段各自的格式、旁通與說明，
// 位元完美與原因和 outputStatus() 相同。
#include "output_fixture.h"

#include "../audio/dop_test_sink.h"
#include "../audio/fake_dsd_converter.h"
#include "../audio/fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using auralis::PlaybackSnapshot;
using auralis::SignalStage;
using auralis::test::capsTo192;
using auralis::test::dsdOutputFormat;
using auralis::test::FakeDsdConverter;
using auralis::test::FakeRateConverter;
using auralis::test::RecordingProcessorFactory;
using auralis::test::StatelessDopSink;
using auralis::test::ToPcmDsdSink;

namespace {

AudioFormat pcm24(quint32 rate) {
    return AudioFormat{rate, 24, 32, 2, false, 0};
}

struct PathFixture : Fixture {
    PathFixture() {
        device("a").caps = capsTo192();
        REQUIRE(service.switchOutput(choice("a")).hasValue());
    }
    TrackRef addDsd() {
        const QString path = QStringLiteral("dsd.mem");
        sourceFactory->tracks[path] = {dsdOutputFormat(2822400), QByteArray(88200 * 8 * 2, 0x69)};
        return TrackRef{path, 0};
    }
    /// 播 track 到有聲音，取快照；位元完美與原因一定要和 outputStatus() 相同。
    PlaybackSnapshot play(const TrackRef& track) {
        service.playFrom({track}, 0);
        REQUIRE(drive([&] { return service.positionMs() >= 100; }));
        const PlaybackSnapshot snapshot = service.snapshot();
        CHECK(snapshot.state == PlaybackSnapshot::State::Playing);
        CHECK(snapshot.bitPerfect == service.outputStatus().bitPerfect);
        CHECK(snapshot.reasons == service.outputStatus().reasons);
        CHECK(snapshot.path[PlaybackSnapshot::Output].detail == QStringLiteral("測試輸出"));
        return snapshot;
    }
};

std::vector<AudioFormat> formats(const PlaybackSnapshot& snapshot) {
    std::vector<AudioFormat> list;
    for (const SignalStage& stage : snapshot.path) {
        list.push_back(stage.format);
    }
    return list;
}

/// 中間四段（解碼、DSP、升頻、調變）是不是旁通；頭尾一律不是。
std::vector<bool> bypassed(const PlaybackSnapshot& snapshot) {
    CHECK_FALSE(snapshot.path[PlaybackSnapshot::Source].bypassed);
    CHECK_FALSE(snapshot.path[PlaybackSnapshot::Output].bypassed);
    std::vector<bool> list;
    for (std::size_t i = PlaybackSnapshot::Decode; i <= PlaybackSnapshot::Modulation; ++i) {
        list.push_back(snapshot.path[i].bypassed);
    }
    return list;
}

} // namespace

TEST_CASE("AC-37-4：一般 PCM 沒有處理時，中間各段都是旁通、六段格式相同、位元完美") {
    PathFixture f;
    const auto snapshot = f.play(f.add(QStringLiteral("t"), 2.0));
    CHECK(formats(snapshot) == std::vector<AudioFormat>(6, cd()));
    CHECK(bypassed(snapshot) == std::vector<bool>{true, true, true, true});
    CHECK(snapshot.processors.isEmpty());
    CHECK(snapshot.bitPerfect);
    CHECK(snapshot.reasons.isEmpty());
}

TEST_CASE("AC-37-4：有處理器作用時 DSP 段不是旁通，列出處理器名稱") {
    PathFixture f;
    f.processors.add(std::make_shared<RecordingProcessorFactory>(QStringLiteral("增益"), 0.5), 100);
    f.processors.add(std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 1.0),
                     200);
    const auto snapshot = f.play(f.add(QStringLiteral("t"), 2.0));
    CHECK(formats(snapshot) == std::vector<AudioFormat>(6, cd()));
    CHECK(bypassed(snapshot) == std::vector<bool>{true, false, true, true});
    CHECK(snapshot.processors == QStringList{QStringLiteral("增益"), QStringLiteral("等化器")});
    CHECK(snapshot.path[PlaybackSnapshot::Dsp].detail == QStringLiteral("增益、等化器"));
    CHECK_FALSE(snapshot.bitPerfect);
}

TEST_CASE("AC-37-4：升頻時升頻段之後是轉換後的格式") {
    PathFixture f;
    f.processors.setRateConverter(std::make_shared<FakeRateConverter>(16, 176400));
    const auto snapshot = f.play(f.add(QStringLiteral("t"), 2.0));
    const AudioFormat out = pcm24(176400);
    CHECK(formats(snapshot) == std::vector<AudioFormat>{cd(), cd(), cd(), out, out, out});
    CHECK(bypassed(snapshot) == std::vector<bool>{true, true, false, true});
    CHECK(snapshot.path[PlaybackSnapshot::RateConversion].detail ==
          QStringLiteral("44.1 → 176.4 kHz"));
    CHECK(snapshot.reasons == QStringList{QStringLiteral("升頻 44.1 → 176.4 kHz")});
}

TEST_CASE("AC-37-4：PCM 調變成 DSD 時調變段之後是 DSD，輸出段是 DoP 包成的 PCM") {
    PathFixture f;
    f.outputs.setDsdSink(std::make_shared<StatelessDopSink>());
    f.processors.setRateConverter(std::make_shared<FakeDsdConverter>(2822400));
    const auto snapshot = f.play(f.add(QStringLiteral("t"), 2.0));
    CHECK(formats(snapshot) == std::vector<AudioFormat>{cd(), cd(), cd(), cd(),
                                                        dsdOutputFormat(2822400), pcm24(176400)});
    CHECK(bypassed(snapshot) == std::vector<bool>{true, true, true, false});
    CHECK(snapshot.path[PlaybackSnapshot::Modulation].detail == QStringLiteral("DSD64"));
    CHECK_FALSE(snapshot.bitPerfect);
}

TEST_CASE("AC-37-4：DSD 轉 PCM 算在解碼段，之後都是 PCM") {
    PathFixture f;
    f.outputs.setDsdSink(std::make_shared<ToPcmDsdSink>());
    const auto snapshot = f.play(f.addDsd());
    const AudioFormat pcm = pcm24(176400);
    CHECK(formats(snapshot) ==
          std::vector<AudioFormat>{dsdOutputFormat(2822400), pcm, pcm, pcm, pcm, pcm});
    CHECK(bypassed(snapshot) == std::vector<bool>{false, true, true, true});
    CHECK(snapshot.path[PlaybackSnapshot::Decode].detail == QStringLiteral("DSD 轉 PCM"));
    CHECK_FALSE(snapshot.bitPerfect);
}

TEST_CASE("AC-37-4：DoP 直通時中間各段都是旁通、格式仍是 DSD，輸出段是包成的 PCM") {
    PathFixture f;
    f.outputs.setDsdSink(std::make_shared<StatelessDopSink>());
    const auto snapshot = f.play(f.addDsd());
    const AudioFormat dsd = dsdOutputFormat(2822400);
    CHECK(formats(snapshot) == std::vector<AudioFormat>{dsd, dsd, dsd, dsd, dsd, pcm24(176400)});
    CHECK(bypassed(snapshot) == std::vector<bool>{true, true, true, true});
    CHECK(snapshot.bitPerfect);
}

TEST_CASE("AC-37-4：音量 50% 不是一段，只出現在原因裡；暫停中改音量時原因跟著變") {
    PathFixture f;
    f.service.setVolume(50);
    const auto snapshot = f.play(f.add(QStringLiteral("t"), 2.0));
    CHECK(formats(snapshot) == std::vector<AudioFormat>(6, cd()));
    CHECK(bypassed(snapshot) == std::vector<bool>{true, true, true, true});
    CHECK(snapshot.processors.isEmpty());
    CHECK_FALSE(snapshot.bitPerfect);
    CHECK(snapshot.reasons == QStringList{QStringLiteral("音量 50%")});

    f.service.pause();
    f.service.setVolume(100);
    const auto paused = f.service.snapshot();
    CHECK(paused.state == PlaybackSnapshot::State::Paused);
    CHECK(paused.bitPerfect);
    CHECK(paused.reasons == f.service.outputStatus().reasons);
    CHECK(formats(paused) == std::vector<AudioFormat>(6, cd()));
}
