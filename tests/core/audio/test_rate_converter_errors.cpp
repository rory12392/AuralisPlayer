// 取樣率轉換器出錯（US-20 AC-20-7，M-08 審查修正）：引擎層各種錯誤都停止送轉換後的資料、
// 回報原因，之後補的靜音不算欠載（AC-20-6 的計數不失真）：準備失敗、不吃也不吐、
// 框數超出範圍、drain 出錯（曲尾與換格式前）、接續時準備失敗、出錯後跳轉。
#include "engine_helpers.h"
#include "fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <deque>

using auralis::AudioFormat;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::NextTrackProvider;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::capsTo192;
using auralis::test::cd;
using auralis::test::FakeRateConverter;
using auralis::test::fastCapture;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::pcmFormat;
using auralis::test::worstRepeatError;
using Failure = FakeRateConverter::Failure;

namespace {

class ListProvider final : public NextTrackProvider {
public:
    void add(AudioFormat format, QByteArray data, quint64 token) {
        m_tracks.push_back(
            EngineTrack{std::make_unique<MemorySource>(format, std::move(data)), 0, -1, token});
    }
    std::optional<EngineTrack> nextTrack() override {
        if (m_tracks.empty()) {
            return std::nullopt;
        }
        EngineTrack track = std::move(m_tracks.front());
        m_tracks.pop_front();
        return track;
    }

private:
    std::deque<EngineTrack> m_tracks;
};

bool waitFor(const std::function<bool()>& condition, int timeoutMs = 10000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!condition() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return condition();
}

/// 引擎已回報轉換器錯誤之後，讓裝置再送一段時間（補的都是靜音）。
void keepRendering(int milliseconds = 300) {
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
}

} // namespace

TEST_CASE("AC-20-6：開始播放時轉換器準備失敗，回報錯誤、之後補的靜音不算欠載") {
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 176400);
    converter->failPrepare = true;
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    auto status =
        engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 44100, 61)), capture);
    REQUIRE(status.hasValue());
    // 以原取樣率開了裝置，但不送資料：等上層關掉轉換器、從目前位置重開
    CHECK(status.value().outputFormat == cd());
    CHECK(engine.rateConverterError().has_value());
    keepRendering();
    CHECK(engine.underruns() == 0);
    engine.stop();
}

TEST_CASE("AC-20-6：轉換器出錯後跳轉，補的靜音仍不算欠載") {
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 176400);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    REQUIRE(
        engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 44100 * 4, 62)), capture)
            .hasValue());
    converter->failAfter = converter->processCalls.load() + 2;
    REQUIRE(waitFor([&] { return engine.rateConverterError().has_value(); }));
    REQUIRE(engine.seek(44100));
    keepRendering();
    CHECK(engine.underruns() == 0);
    engine.stop();
}

TEST_CASE("AC-20-7：轉換器不吃也不吐、框數超出範圍時當成錯誤，停止送出、不算欠載") {
    const Failure failure = GENERATE(Failure::Error, Failure::Stall, Failure::TooManyProduced,
                                     Failure::TooManyConsumed);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 176400);
    converter->failure = failure;
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    REQUIRE(
        engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 44100 * 4, 63)), capture)
            .hasValue());
    converter->failAfter = converter->processCalls.load() + 2;
    REQUIRE(waitFor([&] { return engine.rateConverterError().has_value(); }));
    const int calls = converter->processCalls.load();
    keepRendering();
    // 出錯之後不再呼叫轉換器（不會一直重試），補的靜音不算欠載
    CHECK(converter->processCalls.load() == calls);
    CHECK(engine.underruns() == 0);
    CHECK_FALSE(engine.isFinished());
    engine.stop();
}

TEST_CASE("AC-20-7：曲尾 drain 出錯，回報錯誤後照常結束，不算欠載") {
    const QByteArray a = makeNoise(cd(), 8820, 64);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(16, 176400);
    converter->failDrain = true;
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), a), capture).hasValue());
    REQUIRE(waitFor([&] { return engine.isFinished(); }));
    CHECK(engine.rateConverterError().has_value());
    CHECK(engine.underruns() == 0);
    engine.stop();
    CHECK(capture.sessions().size() == 1);
}

TEST_CASE("AC-20-7：換格式前 drain 出錯，不重開裝置、停止送出，不算欠載") {
    const QByteArray a = makeNoise(cd(), 8820, 65);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(16, 192000);
    converter->failDrain = true;
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(pcmFormat(48000, 16), makeNoise(pcmFormat(48000, 16), 9600, 66), 2);
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    EngineTrack first{std::make_unique<MemorySource>(cd(), a), 0, -1, 1};
    REQUIRE(engine.play(std::move(first), capture).hasValue());
    REQUIRE(waitFor([&] { return engine.rateConverterError().has_value(); }));
    keepRendering();
    CHECK(engine.underruns() == 0);
    engine.stop();
    CHECK(capture.sessions().size() == 1);
}

TEST_CASE("AC-20-7：同輸出取樣率接續時轉換器準備失敗，前一首完整送出、之後停止送出") {
    const QByteArray a = makeNoise(cd(), 8820, 67);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 176400);
    converter->failPrepareFrom = 2;
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    // 88.2 × 2 和 44.1 × 4 都到 176.4 kHz：同一個裝置上換轉換
    provider.add(pcmFormat(88200, 16), makeNoise(pcmFormat(88200, 16), 17640, 68), 2);
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    EngineTrack first{std::make_unique<MemorySource>(cd(), a), 0, -1, 1};
    REQUIRE(engine.play(std::move(first), capture).hasValue());
    REQUIRE(waitFor([&] { return engine.rateConverterError().has_value(); }));
    keepRendering();
    CHECK(engine.underruns() == 0);
    engine.stop();
    CHECK(converter->prepareCalls == 2);
    const auto sessions = capture.sessions();
    REQUIRE(sessions.size() == 1);
    const qint64 frames = 8820 * 4;
    REQUIRE(sessions[0].data.size() >= frames * 8);
    CHECK(worstRepeatError(a, 2, 4, 0, sessions[0].data, frames) <= 1);
    for (qsizetype i = frames * 8; i < sessions[0].data.size(); ++i) {
        REQUIRE(sessions[0].data[i] == 0);
    }
}
