// 播放中改處理器設定的緩衝重做（AC-21-6，T-142）：requestRedo() 之後引擎收回緩衝尾端、
// 從那裡用新設定重做，0.2 秒內送進裝置；接續處交叉淡化、不掉樣本、不重開裝置。
// 和音量的重做共用一套。
// 處理器都不作用時仍逐位元相同（AC-02-1）；DSD 直通時不做事；經轉換器、DSD 轉 PCM 時引擎不收回
// （由 PlaybackService 從目前位置重開，服務層的測試在 tests/core/playback）。
// 用實際時間的 Capture 節奏的測試在 tests/CMakeLists.txt 設成 RUN_SERIAL。
#include "engine_helpers.h"
#include "fake_rate_converter.h"
#include "volume_probe.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <atomic>
#include <cstring>

using auralis::AudioFormat;
using auralis::IProcessor;
using auralis::IProcessorFactory;
using auralis::core::CaptureBackend;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::core::volumeGain;
using auralis::test::Analysis;
using auralis::test::analyze;
using auralis::test::FakeRateConverter;
using auralis::test::fastCapture;
using auralis::test::halfScale;
using auralis::test::hasPlateau;
using auralis::test::lsb;
using auralis::test::makeProbe;
using auralis::test::MemorySource;
using auralis::test::pcmFormat;
using auralis::test::realtimeCapture;
using auralis::test::sleepMs;
using auralis::test::startsWithThenSilence;
using auralis::test::stepLimit;
using auralis::test::waitFinished;

namespace {

/// 播放中可以改的設定（模組的共用設定：UI 執行緒寫、解碼執行緒讀）。
struct Setting {
    std::atomic<double> gain{1.0};
    std::atomic<bool> active{true};
    std::atomic<qint64> processedFrames{0};
};

/// 乘上目前設定的增益；設定一變立刻用新值（不自己淡化，接續處連續要靠引擎）。
class SettingProcessor final : public IProcessor {
public:
    explicit SettingProcessor(Setting& setting) : m_setting(setting) {}
    void prepare(const AudioFormat&) override {}
    bool isActive() const noexcept override { return m_setting.active.load(); }
    QString reason() const override { return QStringLiteral("測試處理器"); }
    void process(double* samples, qint64 frames, int channels) noexcept override {
        const double gain = m_setting.gain.load();
        for (qint64 i = 0; i < frames * channels; ++i) {
            samples[i] *= gain;
        }
        m_setting.processedFrames.fetch_add(frames);
    }

private:
    Setting& m_setting;
};

class SettingFactory final : public IProcessorFactory {
public:
    explicit SettingFactory(Setting& setting) : m_setting(setting) {}
    QString name() const override { return QStringLiteral("setting"); }
    std::unique_ptr<IProcessor> create() override {
        return std::make_unique<SettingProcessor>(m_setting);
    }

private:
    Setting& m_setting;
};

/// 增益估計的容許差（抖動造成，同音量測試的 hasPlateau）。
double tolerance(const AudioFormat& format) {
    return 3.0 * static_cast<double>(lsb(format)) / static_cast<double>(halfScale(format));
}

/// 從 from 起第一個增益穩定在 gain 的樣本框（之後至少 run 框都在容許差內）；沒有時 -1。
qint64 settledAt(const Analysis& analysis, qint64 from, double gain, const AudioFormat& format,
                 qint64 run) {
    qint64 count = 0;
    for (qint64 i = from; i < static_cast<qint64>(analysis.gain.size()); ++i) {
        count = std::abs(analysis.gain[static_cast<std::size_t>(i)] - gain) <= tolerance(format)
                    ? count + 1
                    : 0;
        if (count >= run) {
            return i - run + 1;
        }
    }
    return -1;
}

/// 接續處交叉淡化（20 毫秒）一步的增益差上限：最陡的是從 1.0 淡到 0（加上抖動的估計誤差）。
/// 和音量斜坡的上限（30 毫秒走完 0 ↔ 1）取大的。
double fadeStepLimit(const AudioFormat& format) {
    const double fadeFrames = format.rate * 20 / 1000.0;
    return std::max(stepLimit(format),
                    1.0 / fadeFrames + 4.0 * static_cast<double>(lsb(format)) /
                                           static_cast<double>(halfScale(format)));
}

} // namespace

TEST_CASE("AC-21-6：播放中改處理器設定，0.2 秒內送進裝置，接續處連續、不掉樣本、不重開裝置") {
    const AudioFormat format = GENERATE(pcmFormat(44100, 16), pcmFormat(192000, 24));
    CAPTURE(format.rate, format.bits);
    const int frames = static_cast<int>(format.rate) * 3;
    const QByteArray input = makeProbe(format, frames, 61);
    Setting setting;
    setting.gain = 0.8;
    ProcessorChainImpl chain;
    chain.add(std::make_shared<SettingFactory>(setting), 200);
    PlaybackEngine engine(chain);
    CaptureBackend capture(realtimeCapture());
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, input), capture).hasValue());

    sleepMs(600);
    // 模組的做法：先讓處理器看得到新設定，再請引擎重做
    const qint64 sentBefore = engine.renderedFrames();
    setting.gain = 0.4;
    chain.requestRedo();
    sleepMs(600);
    // 拖曳：連續的小變化，每次都要求重做（引擎合併、兩次至少隔 50 毫秒）
    const qint64 dragBefore = engine.renderedFrames();
    for (int step = 1; step <= 20; ++step) {
        setting.gain = 0.4 + 0.02 * step;
        chain.requestRedo();
        sleepMs(5);
    }
    const qint64 dragLast = engine.renderedFrames();
    REQUIRE(waitFinished(engine));

    CHECK(engine.underruns() == 0);
    CHECK(capture.sessions().size() == 1);
    CHECK(capture.sourceFrames() == frames);
    const QByteArray output = capture.captured();
    REQUIRE(output.size() >= input.size());
    const Analysis analysis = analyze(input, output, format);
    // 樣本沒有錯位；一次改變的接續處沒有跳變（交叉淡化一步的量以內）。拖曳那段不檢查跳變：
    // 這個假處理器設定一變就直接用（不自己淡化），兩次重做之間處理的區塊本來就會跳，
    // 那是處理器自己的事（等化器自己交叉淡化）；引擎負責的只有收回的接續處
    CHECK(analysis.worstAlignment <= 3.0);
    double maxStep = 0.0;
    for (qint64 i = 1; i < dragBefore; ++i) {
        maxStep = std::max(maxStep, std::abs(analysis.gain[static_cast<std::size_t>(i)] -
                                             analysis.gain[static_cast<std::size_t>(i - 1)]));
    }
    CHECK(maxStep <= fadeStepLimit(format));
    // 改之前是舊設定、改之後到過新設定
    CHECK(hasPlateau(analysis, 0.8, format, format.rate / 10));
    const qint64 settled = settledAt(analysis, sentBefore, 0.4, format, format.rate / 20);
    REQUIRE(settled >= 0);
    const double latencyMs = static_cast<double>(settled - sentBefore) * 1000.0 / format.rate;
    WARN("處理器設定改變到送進裝置（穩定在新值）：" << latencyMs << " ms（" << format.rate
                                                    << " Hz）");
    CHECK(latencyMs > 0.0);
    CHECK(latencyMs < 200.0);
    // 拖曳的最後一個值也在 0.2 秒內送進裝置（從最後一次調整算：拖曳本身的長度看計時器解析度，
    // CI runner 上 20 次 sleep 5 毫秒就超過 300 毫秒）
    const qint64 dragged = settledAt(analysis, dragBefore, 0.8, format, format.rate / 20);
    REQUIRE(dragged >= 0);
    CAPTURE(static_cast<double>(dragLast - dragBefore) * 1000.0 / format.rate);
    CHECK(static_cast<double>(dragged - dragLast) * 1000.0 / format.rate < 200.0);
}

TEST_CASE("AC-21-6：處理器作用中改音量，照舊收回緩衝重做，增益連續") {
    const AudioFormat format = pcmFormat(48000, 24);
    const int frames = 48000 * 2;
    const QByteArray input = makeProbe(format, frames, 62);
    Setting setting;
    setting.gain = 0.8;
    ProcessorChainImpl chain;
    chain.add(std::make_shared<SettingFactory>(setting), 200);
    PlaybackEngine engine(chain);
    CaptureBackend capture(realtimeCapture());
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, input), capture).hasValue());

    sleepMs(500);
    const qint64 sentBefore = engine.renderedFrames();
    engine.setVolume(50);
    REQUIRE(waitFinished(engine));

    CHECK(engine.underruns() == 0);
    CHECK(capture.sessions().size() == 1);
    CHECK(capture.sourceFrames() == frames);
    const Analysis analysis = analyze(input, capture.captured(), format);
    CHECK(analysis.worstAlignment <= 3.0);
    CHECK(analysis.maxStep <= fadeStepLimit(format));
    const qint64 settled =
        settledAt(analysis, sentBefore, 0.8 * volumeGain(50), format, format.rate / 20);
    REQUIRE(settled >= 0);
    CHECK(static_cast<double>(settled - sentBefore) * 1000.0 / format.rate < 200.0);
}

TEST_CASE("AC-02-1：處理器都不作用時，播放中的重做要求不改變輸出（逐位元相同）") {
    const AudioFormat format = pcmFormat(48000, 24);
    const int frames = 48000 * 2;
    const QByteArray input = makeProbe(format, frames, 63);
    Setting setting;
    setting.active = false;
    ProcessorChainImpl chain;
    chain.add(std::make_shared<SettingFactory>(setting), 200);
    PlaybackEngine engine(chain);
    CaptureBackend capture(realtimeCapture());
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, input), capture).hasValue());

    for (int i = 0; i < 6; ++i) {
        sleepMs(150);
        chain.requestRedo();
    }
    REQUIRE(waitFinished(engine));

    CHECK(engine.underruns() == 0);
    CHECK(engine.status().bitPerfect);
    CHECK(setting.processedFrames.load() == 0);
    CHECK(startsWithThenSilence(capture.captured(), input));
}

TEST_CASE("AC-21-6：處理器關掉的那一刻要求重做，從處理過的資料連續淡回直通，之後逐位元相同") {
    const AudioFormat format = pcmFormat(48000, 24);
    const int frames = 48000 * 2;
    const QByteArray input = makeProbe(format, frames, 64);
    Setting setting;
    setting.gain = 0.5;
    ProcessorChainImpl chain;
    chain.add(std::make_shared<SettingFactory>(setting), 200);
    PlaybackEngine engine(chain);
    CaptureBackend capture(realtimeCapture());
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, input), capture).hasValue());

    sleepMs(500);
    const qint64 sentBefore = engine.renderedFrames();
    setting.active = false;
    chain.requestRedo();
    REQUIRE(waitFinished(engine));

    CHECK(engine.underruns() == 0);
    CHECK(capture.sourceFrames() == frames);
    const Analysis analysis = analyze(input, capture.captured(), format);
    CHECK(analysis.worstAlignment <= 3.0);
    CHECK(analysis.maxStep <= fadeStepLimit(format));
    // 0.2 秒內回到整數直通：最後一個和輸入不同的樣本框（淡化的結尾）在那之前
    CHECK(analysis.lastChanged > sentBefore);
    CHECK(static_cast<double>(analysis.lastChanged - sentBefore) * 1000.0 / format.rate < 200.0);
}

TEST_CASE("AC-21-6：DSD 直通時重做要求不做事，位元流不變") {
    // DoP 包裝器（reason 空字串）：每個 DSD 樣本框照搬成一個 PCM 格式的樣本框
    class PassSink final : public auralis::DsdSink {
    public:
        QString name() const override { return QStringLiteral("DoP"); }
        auralis::Result<AudioFormat> open(const auralis::DsdFormat& format) override {
            m_frameBytes = format.bytesPerFrame();
            AudioFormat out = pcmFormat(format.dsdRate / 32, 24);
            out.channels = format.channels;
            return out;
        }
        qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override { return dsdFrames; }
        qint64 convert(const std::byte* dsd, qint64 dsdFrames, std::byte* out) noexcept override {
            std::memcpy(out, dsd, static_cast<std::size_t>(dsdFrames * m_frameBytes));
            return dsdFrames;
        }
        QString reason() const override { return {}; }

    private:
        int m_frameBytes = 0;
    };
    AudioFormat dsd;
    dsd.dsdRate = 2822400;
    dsd.bits = 1;
    dsd.container = 32;
    dsd.channels = 2;
    QByteArray bits(88200 * dsd.bytesPerFrame(), Qt::Uninitialized);
    quint32 state = 77;
    for (char& byte : bits) {
        state = state * 1664525u + 1013904223u;
        byte = static_cast<char>(state >> 24);
    }
    Setting setting;
    ProcessorChainImpl chain;
    chain.add(std::make_shared<SettingFactory>(setting), 200);
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<PassSink>());
    CaptureBackend capture(fastCapture());
    REQUIRE(engine.play(std::make_unique<MemorySource>(dsd, bits), capture).hasValue());
    CHECK_FALSE(engine.redoNeedsRestart());
    for (int i = 0; i < 4; ++i) {
        sleepMs(60);
        chain.requestRedo();
    }
    REQUIRE(waitFinished(engine));
    CHECK(setting.processedFrames.load() == 0);
    CHECK(capture.captured().left(bits.size()) == bits);
}

TEST_CASE("AC-21-6：經轉換器的曲目收不回緩衝，交給上層從目前位置重開；PCM 不用") {
    const AudioFormat format = pcmFormat(44100, 16);
    const QByteArray input = makeProbe(format, 44100, 65);
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, input), capture).hasValue());
    CHECK_FALSE(engine.redoNeedsRestart());
    engine.stop();

    chain.setRateConverter(std::make_shared<FakeRateConverter>());
    CaptureBackend converted(fastCapture());
    converted.setDeviceCaps({{44100, 88200, 176400}, 32});
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, input), converted).hasValue());
    REQUIRE(engine.status().rate.state == auralis::RateConversionStatus::State::Converting);
    CHECK(engine.redoNeedsRestart());
    // 引擎自己不收回：要求之後照樣送完、樣本數不變（4 倍）
    chain.requestRedo();
    REQUIRE(waitFinished(engine));
    CHECK(converted.sourceFrames() == 44100 * 4);
}
