// 長延遲的轉換器（US-27 AC-27-4，T-149）：延遲 0.1、0.7、2 秒（後兩個超過引擎 0.5 秒的預填緩衝），
// 705.6 kHz 輸出。驗證開始播放（只有延遲的靜音時也啟動、不算欠載、短曲目不卡住）、
// 播放位置照 latencyFrames 修正、同族相鄰曲目無縫、換格式前把尾巴送完。
// 跳轉在 test_long_latency_seek.cpp。
#include "engine_helpers.h"
#include "fake_delay_converter.h"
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
using auralis::test::capsTo768;
using auralis::test::cd;
using auralis::test::FakeDelayConverter;
using auralis::test::fastCapture;
using auralis::test::latencyFrames;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::pcmFormat;
using auralis::test::worstRepeatError;

namespace {

constexpr int kFactor = 16;
constexpr quint32 kOutRate = 44100 * kFactor; // 705.6 kHz
/// 24-in-32、雙聲道一框的位元組數。
constexpr qsizetype kFrameBytes = 8;

/// 依序交出事先準備好的曲目。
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

bool waitUntil(const std::function<bool()>& done, int timeoutMs = 30000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!done() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

/// data 裡從 fromByte 起全是 0（曲目結束後補的靜音）。
bool silentFrom(const QByteArray& data, qsizetype fromByte) {
    for (qsizetype i = fromByte; i < data.size(); ++i) {
        if (data[i] != 0) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("AC-27-4：延遲超過預填緩衝時照常開始播放、不算欠載，位置照 latencyFrames 修正") {
    const double seconds = GENERATE(0.1, 0.7, 2.0);
    INFO("延遲 " << seconds << " 秒");
    const qint64 latency = latencyFrames(seconds, kOutRate);
    const QByteArray pcm = makeNoise(cd(), 44100 * 2, 1491);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeDelayConverter>(latency, kFactor);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo768());
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), capture);
    REQUIRE(status.hasValue());
    REQUIRE(status.value().outputFormat == pcmFormat(kOutRate, 24));
    // 延遲的靜音送完之前位置停在 0；訊號出來後再播 0.3 秒就停
    CHECK(engine.position().frames == 0);
    REQUIRE(waitUntil([&] { return engine.renderedFrames() >= latency + kOutRate * 3 / 10; }));
    engine.stop();
    const auto position = engine.position();
    const QByteArray out = capture.captured();
    const qint64 sent = out.size() / kFrameBytes;
    // 送出的框：前 latency 框是延遲線的 0，之後是曲目（16 倍重複）；位置＝送出的框 − latency，
    // 誤差在一個裝置區塊（10 毫秒）內
    CHECK(position.token == 0);
    CHECK(std::abs(position.frames - (sent - latency)) <= kOutRate / 100);
    CHECK(worstRepeatError(pcm, 2, kFactor, latency, out, sent) <= 1);
    CHECK(engine.underruns() == 0);
}

TEST_CASE("AC-27-4：比延遲還短的曲目也不卡住，延遲的尾巴整段送完") {
    const double seconds = GENERATE(0.1, 0.7, 2.0);
    INFO("延遲 " << seconds << " 秒");
    const qint64 latency = latencyFrames(seconds, kOutRate);
    const QByteArray pcm = makeNoise(cd(), 44100 / 5, 1492); // 0.2 秒：預填時就解到曲尾
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeDelayConverter>(latency, kFactor);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo768());
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), pcm), capture).hasValue());
    REQUIRE(waitUntil([&] { return engine.isFinished(); }));
    CHECK(engine.underruns() == 0);
    engine.stop();
    const qint64 frames = latency + 44100 / 5 * kFactor;
    const QByteArray out = capture.captured();
    REQUIRE(out.size() >= frames * kFrameBytes);
    CHECK(worstRepeatError(pcm, 2, kFactor, latency, out, frames) <= 1);
    CHECK(silentFrom(out, frames * kFrameBytes));
}

TEST_CASE("AC-27-4：同族相鄰曲目在長延遲下仍無縫（逐框比對），位置換曲照延遲修正") {
    const double seconds = GENERATE(0.1, 0.7, 2.0);
    INFO("延遲 " << seconds << " 秒");
    const qint64 latency = latencyFrames(seconds, kOutRate);
    const QByteArray a = makeNoise(cd(), 44100, 1493);
    const QByteArray b = makeNoise(cd(), 44100, 1494);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeDelayConverter>(latency, kFactor);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(cd(), b, 2);
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo768());
    REQUIRE(engine.play(EngineTrack{std::make_unique<MemorySource>(cd(), a), 0, -1, 1}, capture)
                .hasValue());
    REQUIRE(waitUntil([&] { return engine.isFinished(); }));
    CHECK(engine.underruns() == 0);
    // 送完時正在聽的是第二首，位置是它整首的框數（第二首從 a × 16 ＋ latency 起算）
    const auto position = engine.position();
    CHECK(position.token == 2);
    CHECK(position.frames == 44100 * kFactor);
    engine.stop();
    CHECK(capture.sessions().size() == 1);
    // 同一條濾波狀態接續：只準備一次、沒有中途 drain 或 reset
    CHECK(converter->prepareCalls == 1);
    CHECK(converter->resetCalls == 0);
    // 交界不插入靜音、不丟框：延遲 ＋ 兩首接在一起的 16 倍重複，最後的尾巴也送完
    const qint64 frames = latency + (44100 + 44100) * kFactor;
    const QByteArray out = capture.captured();
    REQUIRE(out.size() >= frames * kFrameBytes);
    CHECK(worstRepeatError(a + b, 2, kFactor, latency, out, frames) <= 1);
    CHECK(silentFrom(out, frames * kFrameBytes));
}

TEST_CASE("AC-27-4：換格式時先把長延遲的尾巴送完才重開裝置") {
    const double seconds = GENERATE(0.1, 0.7, 2.0);
    // 第二首 0.2 秒時，重開裝置後的預填就解到曲尾（drain 交給解碼執行緒，不卡住）
    const qint64 bFrames = GENERATE(48000, 48000 / 5);
    INFO("延遲 " << seconds << " 秒、第二首 " << bFrames << " 框");
    const qint64 latencyA = latencyFrames(seconds, kOutRate);
    const QByteArray a = makeNoise(cd(), 44100, 1495);
    const QByteArray b = makeNoise(pcmFormat(48000, 16), static_cast<int>(bFrames), 1496);
    ProcessorChainImpl chain;
    // 同一次 play() 只用一個轉換器，延遲以輸出框計：第二首（768 kHz）也是 latencyA 框
    auto converter = std::make_shared<FakeDelayConverter>(latencyA, kFactor);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(pcmFormat(48000, 16), b, 2);
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo768());
    REQUIRE(engine.play(EngineTrack{std::make_unique<MemorySource>(cd(), a), 0, -1, 1}, capture)
                .hasValue());
    REQUIRE(waitUntil([&] { return engine.isFinished(); }));
    const auto position = engine.position();
    CHECK(position.token == 2);
    CHECK(position.frames == bFrames * kFactor);
    engine.stop();
    const auto sessions = capture.sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(sessions[0].format.rate == kOutRate);
    CHECK(sessions[1].format.rate == 48000 * kFactor);
    // 第一段：延遲 ＋ 第一首 ＋ drain 吐出的整段尾巴，之後才是排空的靜音
    const qint64 framesA = latencyA + 44100 * kFactor;
    REQUIRE(sessions[0].data.size() >= framesA * kFrameBytes);
    CHECK(worstRepeatError(a, 2, kFactor, latencyA, sessions[0].data, framesA) <= 1);
    CHECK(silentFrom(sessions[0].data, framesA * kFrameBytes));
    // 第二段：50 毫秒靜音、reset 後的延遲線，再接第二首整首與它的尾巴
    const qint64 silence = 48000 * kFactor / 20;
    const qint64 framesB = latencyA + bFrames * kFactor;
    const QByteArray second = sessions[1].data.mid(silence * kFrameBytes);
    REQUIRE(silentFrom(sessions[1].data.left(silence * kFrameBytes), 0));
    REQUIRE(second.size() >= framesB * kFrameBytes);
    CHECK(worstRepeatError(b, 2, kFactor, latencyA, second, framesB) <= 1);
    CHECK(silentFrom(second, framesB * kFrameBytes));
}
