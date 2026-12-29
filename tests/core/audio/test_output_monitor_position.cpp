// 輸出監看（US-23 AC-23-2，T-161）的位置：讀到的最後一框和播放位置對齊（同一個來源），長延遲的
// 轉換器下也一樣；跳轉、換曲、換格式換世代，不會讀到之前的資料；改音量的重做不會把收回前的樣本
// 交給畫面。斜坡訊號的樣本值就是框序號，讀到的值直接說明是哪一框。
#include "engine_helpers.h"
#include "fake_delay_converter.h"
#include "monitor_helpers.h"
#include "signal_writer.h"
#include "volume_probe.h"

#include <catch2/catch_test_macros.hpp>

using auralis::AudioFormat;
using auralis::OutputMonitorBlock;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::capsTo768;
using auralis::test::FakeDelayConverter;
using auralis::test::fastCapture;
using auralis::test::latencyFrames;
using auralis::test::makeNoise;
using auralis::test::matchingReads;
using auralis::test::MemorySource;
using auralis::test::MonitorReader;
using auralis::test::pcmFormat;
using auralis::test::rampIndex;
using auralis::test::rampPcm;
using auralis::test::realtimeCapture;
using auralis::test::sleepMs;
using auralis::test::waitFinished;

using State = OutputMonitorBlock::State;

namespace {

/// 讀一段（最多等 5 秒）：世代不是 notGeneration、而且狀態是 Ok。
OutputMonitorBlock readOk(auralis::OutputMonitor& monitor, std::vector<float>& samples,
                          quint64 notGeneration = ~quint64{0}) {
    OutputMonitorBlock block;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        block = monitor.read(1024, samples);
        if (block.state == State::Ok && block.generation != notGeneration) {
            return block;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    return block;
}

/// 斜坡訊號讀到的一段：最後一個樣本的序號。
qint64 lastIndex(const std::vector<float>& samples) {
    return rampIndex(samples.back());
}

} // namespace

TEST_CASE("AC-23-2：讀到的最後一框就是播放位置那一框；跳轉後換世代、只讀到新位置的資料") {
    const AudioFormat format = pcmFormat(44100, 24);
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    auto& monitor = engine.monitor();
    monitor.addReader();
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, rampPcm(44100 * 4)), capture)
                .hasValue());
    sleepMs(200);
    std::vector<float> samples;
    const OutputMonitorBlock first = readOk(monitor, samples);
    REQUIRE(first.state == State::Ok);
    const qint64 position = engine.position().frames;
    // 從頭播的單一曲目：讀到的框序號＝樣本值；位置是「已經送出幾框」，在讀完到這裡之間只多送了一點
    CHECK(lastIndex(samples) == first.frame + first.frames - 1);
    CHECK(position - (lastIndex(samples) + 1) >= 0);
    CHECK(position - (lastIndex(samples) + 1) <= 44100 / 20);

    REQUIRE(engine.seek(44100 * 3));
    const OutputMonitorBlock after = readOk(monitor, samples, first.generation);
    REQUIRE(after.state == State::Ok);
    CHECK(after.generation != first.generation);
    // 跳轉後的段沒有跳轉前的樣本，最後一框和播放位置對齊
    CHECK(rampIndex(samples.front()) >= 44100 * 3);
    const qint64 afterPosition = engine.position().frames;
    CHECK(afterPosition - (lastIndex(samples) + 1) >= 0);
    CHECK(afterPosition - (lastIndex(samples) + 1) <= 44100 / 20);
    engine.stop();
    CHECK(monitor.read(1024, samples).state == State::Stopped);
    monitor.removeReader();
}

TEST_CASE("AC-23-2：換曲（重新 play）與換格式重開裝置都換世代，框位置從新的裝置重新算起") {
    const AudioFormat format = pcmFormat(44100, 24);
    ProcessorChainImpl chain;
    auralis::test::ListProvider provider; // 要活得比引擎久
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    auto& monitor = engine.monitor();
    monitor.addReader();
    std::vector<float> samples;
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, rampPcm(44100 * 2)), capture)
                .hasValue());
    const OutputMonitorBlock a = readOk(monitor, samples);
    REQUIRE(a.state == State::Ok);
    // 換曲：第二首的序號從 1,000,000 起
    auto second = std::make_unique<MemorySource>(format, rampPcm(44100 * 2, 1000000));
    REQUIRE(engine.play(std::move(second), capture).hasValue());
    const OutputMonitorBlock b = readOk(monitor, samples, a.generation);
    REQUIRE(b.state == State::Ok);
    CHECK(rampIndex(samples.front()) >= 1000000);
    CHECK(rampIndex(samples.front()) - 1000000 == b.frame);

    // 換格式：下一首 48 kHz，裝置重開，序號從 2,000,000 起
    auto next = std::make_unique<MemorySource>(pcmFormat(48000, 24), rampPcm(48000 * 2, 2000000));
    provider.tracks.push_back(EngineTrack{std::move(next), 0, -1, 2});
    engine.setNextTrackProvider(&provider);
    auto shortTrack = std::make_unique<MemorySource>(format, rampPcm(44100 / 2));
    REQUIRE(engine.play(EngineTrack{std::move(shortTrack), 0, -1, 1}, capture).hasValue());
    const OutputMonitorBlock c = readOk(monitor, samples, b.generation);
    REQUIRE(c.state == State::Ok);
    OutputMonitorBlock d = c;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while ((d.state != State::Ok || d.sampleRate != 48000) &&
           std::chrono::steady_clock::now() < deadline) {
        d = monitor.read(1024, samples);
        sleepMs(1);
    }
    REQUIRE(d.sampleRate == 48000);
    CHECK(d.generation != c.generation);
    // 新的裝置先送 50 毫秒靜音（2400 框）才接第二首
    for (std::size_t i = 0; i < samples.size(); i += 2) {
        const qint64 frame = d.frame + static_cast<qint64>(i / 2);
        CHECK(rampIndex(samples[i]) == (frame < 2400 ? 0 : 2000000 + frame - 2400));
    }
    engine.stop();
    monitor.removeReader();
}

TEST_CASE("AC-23-2：長延遲的轉換器下，讀到的最後一框照 latencyFrames 修正後和播放位置對齊") {
    constexpr int kFactor = 16;
    constexpr quint32 kOutRate = 44100 * kFactor;
    const qint64 latency = latencyFrames(0.7, kOutRate);
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeDelayConverter>(latency, kFactor));
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo768());
    auto& monitor = engine.monitor();
    monitor.addReader();
    auto source = std::make_unique<MemorySource>(pcmFormat(44100, 24), rampPcm(44100 * 3));
    REQUIRE(engine.play(std::move(source), capture).hasValue());
    std::vector<float> samples;
    // 延遲期間送出的是延遲線的靜音，位置停在 0
    OutputMonitorBlock block = readOk(monitor, samples);
    REQUIRE(block.state == State::Ok);
    REQUIRE(block.sampleRate == kOutRate);
    // 訊號出來之後再讀：第 f 框（f ≥ latency）是來源第 (f − latency) / 16 框（抖動誤差 1）
    // 讀之前先記播放位置：Capture 一次醒來可能補送好幾個週期（計時器解析度 15.6 毫秒的機器
    // 上一次約 60 毫秒），讀完才取位置會把讀之後補送的也算進差距
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    qint64 before = engine.position().frames;
    while ((block.state != State::Ok || block.frame < latency + kOutRate / 10) &&
           std::chrono::steady_clock::now() < deadline) {
        before = engine.position().frames;
        block = monitor.read(1024, samples);
        sleepMs(1);
    }
    REQUIRE(block.frame >= latency);
    const qint64 position = engine.position().frames;
    for (std::size_t i = 0; i < samples.size(); i += 2) {
        const qint64 frame = block.frame + static_cast<qint64>(i / 2);
        CHECK(std::abs(rampIndex(samples[i]) - (frame - latency) / kFactor) <= 1);
    }
    // 播放位置（送出的框 − 延遲）和讀到的最後一框代表同一個時間點
    const qint64 heard = block.frame + block.frames - latency;
    CHECK(position - heard >= 0);
    CHECK(before - heard <= kOutRate / 20);
    engine.stop();
    monitor.removeReader();
}

TEST_CASE("AC-23-2：播放中改音量重做緩衝時，讀到的仍是送進裝置的資料（不給收回前的樣本）") {
    const AudioFormat format = pcmFormat(48000, 24);
    const QByteArray input = makeNoise(format, 48000 * 2, 2304);
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    CaptureBackend capture(realtimeCapture());
    MonitorReader reader(engine.monitor(), 2048);
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, input), capture).hasValue());
    for (const int volume : {50, 80, 30, 100}) {
        sleepMs(300);
        engine.setVolume(volume);
    }
    REQUIRE(waitFinished(engine));
    reader.stop();
    CHECK(engine.underruns() == 0);
    const auto& reads = reader.reads();
    REQUIRE(reads.size() >= 20);
    CHECK(matchingReads(reads, capture.captured(), format) == reads.size());
}
