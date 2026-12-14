// 輸出監看（US-23，T-161）：讀者開著時輸出逐位元不變、讀到的就是送進裝置的資料、沒有讀者時不複製；
// DSD 直通與轉換器調變成 DSD 回報沒有資料，DSD 轉 PCM 照常給。
// 位置、跳轉、換曲、重做、長延遲在 test_output_monitor_position.cpp。
#include "dop_test_sink.h"
#include "engine_helpers.h"
#include "fake_dsd_converter.h"
#include "fake_rate_converter.h"
#include "monitor_helpers.h"
#include "signal_writer.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using auralis::AudioFormat;
using auralis::OutputMonitorBlock;
using auralis::core::CaptureBackend;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::capsTo192;
using auralis::test::cd;
using auralis::test::fastCapture;
using auralis::test::makeNoise;
using auralis::test::matchingReads;
using auralis::test::MemorySource;
using auralis::test::MonitorReader;
using auralis::test::startsWithThenSilence;
using auralis::test::waitFinished;

using State = OutputMonitorBlock::State;

namespace {

AudioFormat dsd64() {
    AudioFormat format;
    format.dsdRate = 2822400;
    format.bits = 1;
    format.container = 32;
    format.channels = 2;
    return format;
}

QByteArray randomBytes(qsizetype size) {
    QByteArray data(size, Qt::Uninitialized);
    quint32 state = 4242;
    for (char& byte : data) {
        state = state * 1664525u + 1013904223u;
        byte = static_cast<char>(state >> 24);
    }
    return data;
}

/// 播放中等到監看回報的狀態不再是 Unavailable（最多 5 秒），回傳最後一次讀到的狀態。
OutputMonitorBlock waitState(auralis::OutputMonitor& monitor) {
    std::vector<float> samples;
    OutputMonitorBlock block;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        block = monitor.read(2048, samples);
        if (block.state != State::Unavailable) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    } while (std::chrono::steady_clock::now() < deadline);
    return block;
}

} // namespace

TEST_CASE("AC-23-3：視覺化讀著輸出監看時 Capture 位元比對不變，讀到的就是送進裝置的那一段") {
    const QByteArray pcm = makeNoise(cd(), 44100 * 2, 2301);
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    MonitorReader reader(engine.monitor(), 4096);
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), pcm), capture).hasValue());
    REQUIRE(waitFinished(engine));
    reader.stop();
    CHECK(engine.underruns() == 0);
    // 位元完美維持（AC-02-1 同一個比對）
    CHECK(startsWithThenSilence(capture.captured(), pcm));
    // 讀到的每一段都和送進裝置的同一段逐樣本相同（送出的框數就是位置）
    const auto& reads = reader.reads();
    REQUIRE(reads.size() >= 5);
    CHECK(matchingReads(reads, capture.captured(), cd()) == reads.size());
    for (const auto& read : reads) {
        CHECK(read.block.sampleRate == 44100);
        CHECK(read.block.channels == 2);
        CHECK(read.block.frames <= 4096);
    }
}

TEST_CASE("AC-23-3：沒有讀者時寫入端不複製；登記後下一段起才有資料，取消後又停止複製") {
    const QByteArray pcm = makeNoise(cd(), 44100 * 3, 2302);
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    auto& monitor = engine.monitor();
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), pcm), capture).hasValue());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(monitor.copiedFrames() == 0);
    std::vector<float> samples;
    // 沒登記就讀：讀不到（不是錯誤，也不會開始複製）
    CHECK(monitor.read(1024, samples).state == State::Unavailable);
    CHECK(monitor.copiedFrames() == 0);
    {
        // 登記後從下一個寫入的區塊起複製，要等它送進裝置（超前約一個環形緩衝 0.5 秒，4 倍速約
        // 125 毫秒）才讀得到
        MonitorReader reader(monitor, 1024);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        reader.stop();
        CHECK(monitor.copiedFrames() > 0);
        CHECK_FALSE(reader.reads().empty());
    }
    // 讀者都取消了：等寫入端看到之後，複製的框數不再增加
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const qint64 copied = monitor.copiedFrames();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(monitor.copiedFrames() == copied);
    CHECK(monitor.read(1024, samples).state == State::Unavailable);
    REQUIRE(waitFinished(engine));
    CHECK(startsWithThenSilence(capture.captured(), pcm));
    // 停止之後回報 Stopped
    CHECK(monitor.read(1024, samples).state == State::Stopped);
    CHECK(samples.empty());
}

TEST_CASE("AC-23-4：DoP、原生 DSD 直通回報沒有資料，DSD 轉 PCM 照常給資料") {
    const int route = GENERATE(0, 1, 2); // 0 DoP、1 原生、2 轉 PCM
    INFO("路徑 " << route);
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    if (route == 0) {
        engine.setDsdSink(std::make_shared<auralis::test::StatelessDopSink>());
    } else if (route == 1) {
        engine.setDsdSink(std::make_shared<auralis::test::PassthroughDsdSink>());
    } else {
        engine.setDsdSink(std::make_shared<auralis::test::ToPcmDsdSink>());
    }
    CaptureBackend capture(fastCapture());
    MonitorReader reader(engine.monitor(), 1024);
    const QByteArray dsd = randomBytes(2822400 / 32 * dsd64().bytesPerFrame());
    REQUIRE(engine.play(std::make_unique<MemorySource>(dsd64(), dsd), capture).hasValue());
    const OutputMonitorBlock block = waitState(engine.monitor());
    if (route == 2) {
        CHECK(block.state == State::Ok);
        CHECK(block.sampleRate == 176400);
    } else {
        CHECK(block.state == State::DsdPassthrough);
        CHECK(engine.monitor().copiedFrames() == 0);
    }
    engine.stop();
    reader.stop();
}

TEST_CASE("AC-23-4：取樣率轉換器調變成 DSD 時和 DSD 直通一樣回報沒有資料，原因分開（D-233）") {
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<auralis::test::FakeDsdConverter>());
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<auralis::test::StatelessDopSink>());
    CaptureBackend capture(fastCapture());
    auto caps = capsTo192();
    caps.dsdRates = {2822400};
    capture.setDeviceCaps(caps);
    MonitorReader reader(engine.monitor(), 1024);
    const QByteArray pcm = makeNoise(cd(), 44100, 2303);
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), capture);
    REQUIRE(status.hasValue());
    REQUIRE(status.value().rate.state == auralis::RateConversionStatus::State::ToDsd);
    const OutputMonitorBlock block = waitState(engine.monitor());
    CHECK(block.state == State::ConverterDsd);
    CHECK(engine.monitor().copiedFrames() == 0);
    engine.stop();
    reader.stop();
    CHECK(reader.reads().empty());
}
