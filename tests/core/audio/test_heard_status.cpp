// 引擎狀態跟著正在聽到的曲目換（AC-32-6，T-221）：解碼執行緒早一個緩衝就換到下一首，
// status() 要等送進裝置的資料越過交界才換；另一條執行緒連續讀也不會讀到壞值。
#include "engine_helpers.h"
#include "fake_rate_converter.h"
#include "signal_writer.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <atomic>
#include <deque>

using auralis::AudioFormat;
using auralis::RateConversionStatus;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::capsTo192;
using auralis::test::cd;
using auralis::test::FakeRateConverter;
using auralis::test::fastCapture;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using RateState = RateConversionStatus::State;

namespace {

AudioFormat pcm(quint32 rate, quint16 bits) {
    return AudioFormat{rate, bits, static_cast<quint16>(bits == 16 ? 16 : 32), 2, false, 0};
}

EngineTrack makeTrack(const AudioFormat& format, double seconds, quint64 token) {
    EngineTrack track;
    track.source = std::make_unique<MemorySource>(
        format,
        makeNoise(format, static_cast<int>(format.rate * seconds), static_cast<quint32>(token)));
    track.token = token;
    return track;
}

class ListProvider final : public auralis::core::NextTrackProvider {
public:
    std::optional<EngineTrack> nextTrack() override {
        if (tracks.empty()) {
            return std::nullopt;
        }
        EngineTrack next = std::move(tracks.front());
        tracks.pop_front();
        return next;
    }
    std::deque<EngineTrack> tracks;
};

} // namespace

TEST_CASE("AC-32-6：同一個裝置接續與換格式接續時，狀態在聽到的曲目換的那一刻才換") {
    // 解碼超前 2 秒：第二首早就寫進緩衝，聽到的還是第一首
    enum class Join { SameDevice, Reopen };
    const Join join = GENERATE(Join::SameDevice, Join::Reopen);
    const AudioFormat second = join == Join::SameDevice ? pcm(176400, 24) : pcm(48000, 16);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(16, 176400);
    if (join == Join::SameDevice) {
        // 44.1 升頻到 176.4，下一首本來就是 176.4：同一個裝置接著播，來源格式與升頻狀態不同
        chain.setRateConverter(converter);
    }
    PlaybackEngine engine(chain);
    engine.setDecodeAheadMs(2000);
    ListProvider provider;
    provider.tracks.push_back(makeTrack(second, 1.0, 2));
    engine.setNextTrackProvider(&provider);
    CaptureBackend::Options options = fastCapture();
    options.speed = 1.0;
    CaptureBackend capture(options);
    capture.setDeviceCaps(capsTo192());

    std::atomic<bool> ready{false};
    std::atomic<bool> done{false};
    int first = 0;
    int next = 0;
    int bad = 0;
    std::thread reader([&] {
        while (!ready.load()) {
            std::this_thread::yield();
        }
        while (!done.load()) {
            const quint64 before = engine.position().token;
            const PlaybackEngine::Status status = engine.status();
            if (before == 0 || engine.position().token != before) {
                continue; // 剛好在交界，或換裝置的空檔
            }
            const AudioFormat expected = before == 1 ? cd() : second;
            const RateState rate =
                before == 2 ? (join == Join::SameDevice ? RateState::NotHigher : RateState::Off)
                : join == Join::SameDevice ? RateState::Converting
                                           : RateState::Off;
            const bool ok = status.sourceFormat == expected && status.rate.state == rate &&
                            status.reasons.isEmpty() == (rate != RateState::Converting) &&
                            status.outputFormat.rate ==
                                (before == 1 && join == Join::Reopen ? 44100u : second.rate);
            bad += ok ? 0 : 1;
            (before == 1 ? first : next) += 1;
        }
    });
    const auto started = engine.play(makeTrack(cd(), 1.0, 1), capture);
    // 1 秒的第一首在開始播放前就解完，第二首（同一個裝置時）也已經寫進緩衝：
    // 開始播放回傳的是第一首的狀態
    ready = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (started && !engine.isFinished() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const bool finished = engine.isFinished();
    done = true;
    reader.join();
    engine.stop();
    REQUIRE(started.hasValue());
    REQUIRE(finished);
    CHECK(started.value().sourceFormat == cd());
    CHECK(engine.underruns() == 0);
    CHECK(capture.sessions().size() == (join == Join::SameDevice ? 1 : 2));
    CHECK(first > 100);
    CHECK(next > 100);
    CHECK(bad == 0);
}

TEST_CASE("AC-32-6：換到下一首之後跳轉，狀態一直是正在聽的這首") {
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeRateConverter>(0, 176400));
    ListProvider provider; // 要活得比引擎久
    PlaybackEngine engine(chain);
    engine.setDecodeAheadMs(1000);
    provider.tracks.push_back(makeTrack(pcm(88200, 16), 6.0, 2));
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    REQUIRE(engine.play(makeTrack(cd(), 1.0, 1), capture).hasValue());
    const auto waitFor = [](const auto& condition) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (!condition() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return condition();
    };
    REQUIRE(waitFor([&] { return engine.position().token == 2; }));
    CHECK(engine.status().sourceFormat == pcm(88200, 16));
    CHECK(engine.status().rate.sourceRate == 88200);
    // 跳轉重設標記：狀態仍是這一首的，跳轉還沒處理完時也一樣
    REQUIRE(engine.seek(88200 * 3));
    CHECK(engine.status().sourceFormat == pcm(88200, 16));
    REQUIRE(waitFor([&] { return engine.position().frames > 176400 * 3; }));
    CHECK(engine.status().sourceFormat == pcm(88200, 16));
    CHECK(engine.status().rate.state == RateState::Converting);
    engine.stop();
}
