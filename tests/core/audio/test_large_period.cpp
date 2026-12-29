// 裝置一次要很多資料時（AC-32-2，T-221）：播放中改音量或處理器設定、收回緩衝重做，不能欠載、
// 不能突跳；推算裝置緩衝用這次開啟以來的最大值；停止前的淡出不會等太久。
#include "engine_helpers.h"
#include "volume_probe.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <atomic>
#include <numbers>
#include <vector>

using auralis::AudioFormat;
using auralis::core::CaptureBackend;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::core::volumeGain;
using auralis::test::Analysis;
using auralis::test::analyze;
using auralis::test::cd;
using auralis::test::fastCapture;
using auralis::test::hasPlateau;
using auralis::test::makeNoise;
using auralis::test::makeProbe;
using auralis::test::MemorySource;
using auralis::test::realtimeCapture;
using auralis::test::sleepMs;
using auralis::test::stepLimit;
using auralis::test::waitFinished;
using Catch::Approx;

namespace {

/// 100 毫秒、對齊到 128 位元組之後的裝置緩衝：比重做平常留下的 4410 框多一點。
constexpr qint64 kLargePeriod = 4416;

/// 1 kHz、振幅 0.5 的正弦：相鄰樣本差最多約 0.071 滿刻度。
QByteArray makeSine(int frames) {
    QByteArray data(static_cast<qsizetype>(frames) * 4, Qt::Uninitialized);
    for (int i = 0; i < frames; ++i) {
        const double value = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * i / 44100.0);
        const auto sample = static_cast<qint16>(std::lround(value * 32767.0));
        qToLittleEndian<qint16>(sample, data.data() + static_cast<qsizetype>(i) * 4);
        qToLittleEndian<qint16>(sample, data.data() + static_cast<qsizetype>(i) * 4 + 2);
    }
    return data;
}

/// 乘上目前設定的增益；設定一變立刻用新值（接續處連續要靠引擎）。
class GainFactory final : public auralis::IProcessorFactory {
public:
    explicit GainFactory(std::atomic<double>& gain) : m_gain(gain) {}
    QString name() const override { return QStringLiteral("gain"); }
    std::unique_ptr<auralis::IProcessor> create() override {
        return std::make_unique<Processor>(m_gain);
    }

private:
    class Processor final : public auralis::IProcessor {
    public:
        explicit Processor(std::atomic<double>& gain) : m_gain(gain) {}
        void prepare(const AudioFormat&) override {}
        bool isActive() const noexcept override { return true; }
        QString reason() const override { return QStringLiteral("測試處理器"); }
        void process(double* samples, qint64 frames, int channels) noexcept override {
            const double gain = m_gain.load();
            for (qint64 i = 0; i < frames * channels; ++i) {
                samples[i] *= gain;
            }
        }

    private:
        std::atomic<double>& m_gain;
    };
    std::atomic<double>& m_gain;
};

/// 由測試自己呼叫 render() 的後端。
class ManualBackend final : public auralis::IOutputBackend {
public:
    QString name() const override { return QStringLiteral("手動"); }
    auralis::Result<AudioFormat> open(const AudioFormat& requested) override {
        m_frameBytes = requested.bytesPerFrame();
        return requested;
    }
    auralis::Result<bool> start(auralis::IRenderSource& source) override {
        m_source = &source;
        return true;
    }
    void stop() noexcept override { m_source = nullptr; }
    void close() noexcept override {}
    void render(qint64 frames) {
        std::vector<std::byte> data(static_cast<std::size_t>(frames * m_frameBytes));
        m_source->render(data.data(), frames);
    }

private:
    auralis::IRenderSource* m_source = nullptr;
    int m_frameBytes = 0;
};

/// 等裝置再送出 frames 框。
void waitRendered(const PlaybackEngine& engine, qint64 frames) {
    const qint64 target = engine.renderedFrames() + frames;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (engine.renderedFrames() < target && std::chrono::steady_clock::now() < deadline) {
        sleepMs(2);
    }
    REQUIRE(engine.renderedFrames() >= target);
}

qint64 elapsedMs(const std::function<void()>& work) {
    const auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() -
                                                                 start)
        .count();
}

} // namespace

TEST_CASE("AC-32-2：裝置緩衝 100 毫秒時，播放中改音量或處理器設定沒有欠載、沒有突跳") {
    const bool volume = GENERATE(true, false);
    CAPTURE(volume);
    const int frames = 44100 * 3;
    std::atomic<double> gain{1.0};
    ProcessorChainImpl chain;
    if (!volume) {
        chain.add(std::make_shared<GainFactory>(gain), 200);
    }
    PlaybackEngine engine(chain);
    CaptureBackend::Options options = realtimeCapture();
    options.periodFrames = kLargePeriod;
    options.continuityThreshold = 0.1;
    CaptureBackend capture(options);
    REQUIRE(
        engine.play(std::make_unique<MemorySource>(cd(), makeSine(frames)), capture).hasValue());
    for (const int percent : {40, 100, 60}) {
        waitRendered(engine, kLargePeriod * 4);
        if (volume) {
            engine.setVolume(percent);
        } else {
            gain = percent / 100.0;
            chain.requestRedo();
        }
    }
    REQUIRE(waitFinished(engine));
    CHECK(engine.underruns() == 0);
    CHECK(capture.continuity().pcmJumps() == 0);
    CHECK(capture.sourceFrames() == frames);
    CHECK(capture.sessions().size() == 1);
}

TEST_CASE("AC-32-2：裝置緩衝 100 毫秒時重做的內容正確：不錯位、增益連續，拖曳音量也一樣") {
    const AudioFormat format = cd();
    const bool volume = GENERATE(true, false);
    CAPTURE(volume);
    const int frames = 44100 * 4;
    const QByteArray input = makeProbe(format, frames, 71);
    std::atomic<double> gain{1.0};
    ProcessorChainImpl chain;
    if (!volume) {
        chain.add(std::make_shared<GainFactory>(gain), 200);
    }
    PlaybackEngine engine(chain);
    CaptureBackend::Options options = realtimeCapture();
    options.periodFrames = kLargePeriod;
    CaptureBackend capture(options);
    REQUIRE(engine.play(std::make_unique<MemorySource>(format, input), capture).hasValue());
    waitRendered(engine, kLargePeriod * 5);
    const qint64 changedAt = engine.renderedFrames();
    if (volume) {
        engine.setVolume(40);
    } else {
        gain = 0.5;
        chain.requestRedo();
    }
    waitRendered(engine, kLargePeriod * 8);
    if (volume) {
        // 拖曳：兩次重做之間增益還在過渡的部分不能收回
        for (int percent = 42; percent <= 90; percent += 2) {
            engine.setVolume(percent);
            sleepMs(8);
        }
    }
    REQUIRE(waitFinished(engine));
    CHECK(engine.underruns() == 0);
    CHECK(capture.sourceFrames() == frames);
    const QByteArray output = capture.captured();
    REQUIRE(output.size() >= input.size());
    const Analysis analysis = analyze(input, output, format);
    CHECK(analysis.worstAlignment <= 3.0);
    // 處理器的接續處交叉淡化 20 毫秒，比音量的 30 毫秒斜坡陡
    CHECK(analysis.maxStep <= stepLimit(format) * (volume ? 1.0 : 1.5));
    CHECK(hasPlateau(analysis, volume ? volumeGain(40) : 0.5, format, 4410));
    if (volume) {
        CHECK(hasPlateau(analysis, volumeGain(90), format, 4410));
        // 真的收回重做了：沒有等整個緩衝（32768 框）播完
        CHECK(analysis.firstChanged > changedAt);
        CHECK(analysis.firstChanged < changedAt + 5 * kLargePeriod);
    }
}

TEST_CASE("AC-32-2：一次要的框數不固定時，裝置緩衝以這次開啟以來最大的為準，重開後重算") {
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    ManualBackend backend;
    const auto play = [&] {
        REQUIRE(
            engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 44100, 3)), backend)
                .hasValue());
    };
    play();
    CHECK(engine.status().deviceBufferMs == -1);
    backend.render(512);
    CHECK(engine.status().deviceBufferMs == Approx(512 * 1000.0 / 44100));
    backend.render(4096);
    CHECK(engine.status().deviceBufferMs == Approx(4096 * 1000.0 / 44100));
    backend.render(512);
    CHECK(engine.status().deviceBufferMs == Approx(4096 * 1000.0 / 44100));
    play();
    backend.render(512);
    CHECK(engine.status().deviceBufferMs == Approx(512 * 1000.0 / 44100));
    engine.stop();
}

TEST_CASE("AC-32-2：停止前的淡出有固定的等待上限，一次要很多資料的後端不會讓呼叫端一直等") {
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    ManualBackend backend;
    REQUIRE(
        engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 44100 * 5, 3)), backend)
            .hasValue());
    backend.render(44100 * 2); // 照比例會等 8 秒以上
    CHECK(elapsedMs([&] { engine.fadeOut(); }) < 4000);
    engine.stop();
}

TEST_CASE("AC-32-2：停止前的淡出不會等到逾時：播完時緩衝已空，與裝置緩衝 100 毫秒播到一半") {
    const bool finished = GENERATE(true, false);
    CAPTURE(finished);
    // 逾時至少 300（播完，10 毫秒緩衝）與 700 毫秒；取幾次裡最短的，電腦偶爾忙也不影響
    qint64 shortest = 1000000;
    for (int i = 0; i < 4; ++i) {
        ProcessorChainImpl chain;
        PlaybackEngine engine(chain);
        CaptureBackend::Options options = finished ? fastCapture() : realtimeCapture();
        options.periodFrames = finished ? 0 : kLargePeriod;
        CaptureBackend capture(options);
        REQUIRE(engine
                    .play(std::make_unique<MemorySource>(
                              cd(), makeNoise(cd(), finished ? 8820 : 44100 * 3, 3)),
                          capture)
                    .hasValue());
        if (finished) {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while (!engine.isFinished() && std::chrono::steady_clock::now() < deadline) {
                sleepMs(1);
            }
            REQUIRE(engine.isFinished());
        } else {
            waitRendered(engine, kLargePeriod);
        }
        shortest = std::min(shortest, elapsedMs([&] { engine.fadeOut(); }));
        engine.stop();
    }
    CHECK(shortest < (finished ? 250 : 600));
}
