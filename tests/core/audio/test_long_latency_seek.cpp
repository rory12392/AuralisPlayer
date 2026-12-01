// 長延遲的轉換器（US-27 AC-27-4，T-149）的跳轉：延遲 0.1、0.7、2 秒、705.6 kHz 輸出。
// 跳轉清掉舊的延遲線（reset）：跳轉後只有靜音、接著第一個非靜音框就是目標位置，
// 中間不出現舊位置留在延遲線裡的殘音；跳轉後的位置照 latencyFrames 修正。
#include "engine_helpers.h"
#include "fake_delay_converter.h"
#include "fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using auralis::core::CaptureBackend;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::capsTo768;
using auralis::test::cd;
using auralis::test::FakeDelayConverter;
using auralis::test::fastCapture;
using auralis::test::latencyFrames;
using auralis::test::lsb;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::pcmFormat;
using auralis::test::sampleAt;
using auralis::test::worstRepeatError;

namespace {

constexpr int kFactor = 16;
constexpr quint32 kOutRate = 44100 * kFactor; // 705.6 kHz
constexpr qsizetype kFrameBytes = 8;

bool waitUntil(const std::function<bool()>& done, int timeoutMs = 30000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!done() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return done();
}

/// 輸出（24-in-32）第 frame 框是不是靜音：補的靜音是 0，
/// 延遲線的 0 經 TPDF 抖動最多差 1 個最低位元。
bool quietFrame(const QByteArray& out, qint64 frame) {
    const auto format = pcmFormat(kOutRate, 24);
    for (int ch = 0; ch < 2; ++ch) {
        if (std::abs(sampleAt(out, format, frame * 2 + ch)) > lsb(format)) {
            return false;
        }
    }
    return true;
}

/// 輸出第 frame 框和「曲目從頭播、延遲 latency 框」的那一框相同（差最多 1 個最低位元）。
bool matchesSource(const QByteArray& pcm16, qint64 latency, const QByteArray& out, qint64 frame) {
    const auto in16 = cd();
    const auto out24 = pcmFormat(kOutRate, 24);
    const qint64 src = (frame - latency) / kFactor;
    for (int ch = 0; ch < 2; ++ch) {
        const qint64 expected = frame < latency ? 0 : sampleAt(pcm16, in16, src * 2 + ch) << 16;
        if (std::abs(sampleAt(out, out24, frame * 2 + ch) - expected) > lsb(out24)) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("AC-27-4：跳轉清掉舊的延遲線，之後第一個非靜音框來自目標位置、沒有舊位置的殘音") {
    const double seconds = GENERATE(0.1, 0.7, 2.0);
    INFO("延遲 " << seconds << " 秒");
    const qint64 latency = latencyFrames(seconds, kOutRate);
    const QByteArray pcm = makeNoise(cd(), 44100 * 4, 1497);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeDelayConverter>(latency, kFactor);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo768());
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), pcm), capture).hasValue());
    // 曲目已經出聲 0.1 秒時跳轉：延遲線裡還有 latency 框的舊位置
    REQUIRE(waitUntil([&] { return engine.renderedFrames() >= latency + kOutRate / 10; }));
    const qint64 target = 44100 * 3;
    REQUIRE(engine.seek(target));
    REQUIRE(waitUntil([&] { return converter->resetCalls >= 1; }));
    CHECK(converter->resetCalls == 1);
    // 目標位置出聲 0.1 秒後停
    REQUIRE(waitUntil([&] {
        const auto p = engine.position();
        return p.frames >= target * kFactor + kOutRate / 10;
    }));
    engine.stop();
    const auto position = engine.position();
    const QByteArray out = capture.captured();
    const qint64 sent = out.size() / kFrameBytes;
    CHECK(engine.underruns() == 0);

    // 1. 跳轉前：和原本的曲目（延遲 latency）一致的一段
    qint64 before = 0;
    while (before < sent && matchesSource(pcm, latency, out, before)) {
        ++before;
    }
    REQUIRE(before > latency); // 跳轉前確實出過聲
    // 2. 之後只有靜音（丟掉的緩衝、reset 後延遲線吐的 0），中間沒有舊位置的殘音
    qint64 first = before;
    while (first < sent && quietFrame(out, first)) {
        ++first;
    }
    REQUIRE(first < sent);
    CHECK(first - before >= latency);
    // 3. 第一個非靜音框起就是目標位置（16 倍重複），一直到停止
    const QByteArray tail = out.mid(first * kFrameBytes);
    CHECK(worstRepeatError(pcm.mid(target * 4), 2, kFactor, 0, tail, sent - first) <= 1);
    // 位置：目標 ＋ 目標出聲後送出的框，誤差在一個裝置區塊（10 毫秒）內
    CHECK(std::abs(position.frames - (target * kFactor + (sent - first))) <= kOutRate / 100);
}
