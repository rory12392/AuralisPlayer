// 解碼超前量（AC-32-2，T-221）：500／1000／2000 毫秒的環形緩衝容量、22.05 kHz 的下限、
// 下一次開裝置才生效，以及裝置緩衝不知道時用 render() 的框數推算。
#include "dop_test_sink.h"
#include "engine_helpers.h"
#include "signal_writer.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstring>
#include <utility>

using auralis::AudioFormat;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::cd;
using auralis::test::fastCapture;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::StatelessDopSink;
using auralis::test::waitFinished;
using Catch::Approx;

namespace {

constexpr qint64 kKiB = 1024;
constexpr qint64 kMiB = 1024 * kKiB;

AudioFormat pcm(quint32 rate, quint16 bits) {
    return AudioFormat{rate, bits, static_cast<quint16>(bits == 16 ? 16 : 32), 2, false, 0};
}

AudioFormat dsd(quint32 rate) {
    return AudioFormat{0, 1, 32, 2, false, rate};
}

/// 原生 DSD：位元流原樣交給後端。
class NativeSink final : public auralis::DsdSink {
public:
    QString name() const override { return QStringLiteral("原生 DSD（測試）"); }
    auralis::Result<AudioFormat> open(const auralis::DsdFormat& format) override {
        return dsd(format.dsdRate);
    }
    qint64 maxOutputFrames(qint64 frames) const noexcept override { return frames; }
    qint64 convert(const std::byte* in, qint64 frames, std::byte* out) noexcept override {
        std::memcpy(out, in, static_cast<std::size_t>(frames * 8));
        return frames;
    }
};

CaptureBackend::Options shortCapture() {
    CaptureBackend::Options options = fastCapture();
    options.maxCaptureSeconds = 1; // 高取樣率時不要配太大的記錄空間
    return options;
}

std::unique_ptr<MemorySource> shortSource(const AudioFormat& format) {
    return std::make_unique<MemorySource>(format, QByteArray(8192 * format.bytesPerFrame(), 'i'));
}

/// 開著的緩衝容量（位元組）：這些格式每次寫出的量就是要求的空間，「滿」就是整個容量。
qint64 capacityBytes(const PlaybackEngine& engine, const AudioFormat& output) {
    const double fps = output.rate > 0 ? output.rate : output.dsdRate / 32.0;
    return qRound64(engine.bufferLevel().fullMs * fps / 1000.0) * output.bytesPerFrame();
}

struct Row {
    AudioFormat source;
    bool dop;
    qint64 bytes[3]; // 500、1000、2000 毫秒
};

/// 一次交出一首準備好的下一首。
class OneMore final : public auralis::core::NextTrackProvider {
public:
    std::optional<EngineTrack> nextTrack() override { return std::exchange(track, std::nullopt); }
    std::optional<EngineTrack> track;
};

} // namespace

TEST_CASE("AC-32-2：三段解碼超前量的環形緩衝容量照規格的表，22.05 kHz 不低於四個區塊") {
    const Row row = GENERATE(Row{pcm(44100, 16), false, {128 * kKiB, 256 * kKiB, 512 * kKiB}},
                             Row{pcm(96000, 24), false, {512 * kKiB, 1 * kMiB, 2 * kMiB}},
                             Row{pcm(768000, 32), false, {4 * kMiB, 8 * kMiB, 16 * kMiB}},
                             Row{dsd(2822400), false, {512 * kKiB, 1 * kMiB, 2 * kMiB}},
                             Row{dsd(22579200), false, {4 * kMiB, 8 * kMiB, 16 * kMiB}},
                             Row{dsd(22579200), true, {8 * kMiB, 16 * kMiB, 32 * kMiB}},
                             // 500 毫秒只有 11,025 框，墊高到 16,384 框
                             Row{pcm(22050, 16), false, {64 * kKiB, 128 * kKiB, 256 * kKiB}});
    CAPTURE(row.source.rate, row.source.dsdRate, row.dop);
    const int values[] = {500, 1000, 2000};
    for (int i = 0; i < 3; ++i) {
        CAPTURE(values[i]);
        ProcessorChainImpl chain;
        PlaybackEngine engine(chain);
        if (row.dop) {
            engine.setDsdSink(std::make_shared<StatelessDopSink>());
        } else {
            engine.setDsdSink(std::make_shared<NativeSink>());
        }
        engine.setDecodeAheadMs(values[i]);
        CaptureBackend capture(shortCapture());
        const auto started = engine.play(shortSource(row.source), capture);
        REQUIRE(started.hasValue());
        CHECK(capacityBytes(engine, started.value().outputFormat) == row.bytes[i]);
        engine.stop();
    }
}

TEST_CASE("AC-32-2：沒有設定過時和 500 毫秒相同") {
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    CaptureBackend capture(shortCapture());
    REQUIRE(engine.play(shortSource(cd()), capture).hasValue());
    CHECK(capacityBytes(engine, cd()) == 128 * kKiB);
    engine.stop(); // 後端先解構，引擎要先停
}

TEST_CASE("AC-32-2：播放中改解碼超前量不動目前的緩衝，下一次開裝置才生效；內容逐位元相同") {
    const AudioFormat other = pcm(48000, 16);
    const QByteArray a = makeNoise(cd(), 44100, 1);
    const QByteArray b = makeNoise(other, 96000, 2);
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    OneMore provider;
    provider.track.emplace();
    provider.track->source = std::make_unique<MemorySource>(other, b);
    provider.track->token = 2;
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), a), capture).hasValue());
    engine.setDecodeAheadMs(2000);
    CHECK(capacityBytes(engine, cd()) == 128 * kKiB);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (engine.position().token != 2 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(engine.position().token == 2);
    CHECK(capacityBytes(engine, other) == 512 * kKiB);
    REQUIRE(waitFinished(engine));
    CHECK(engine.underruns() == 0);
    const auto sessions = capture.sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(sessions[0].data.startsWith(a));
    CHECK(sessions[1].data.contains(b));
}

TEST_CASE("AC-32-2：後端不知道裝置緩衝時用 render() 一次要的最大框數推算，還沒要過資料時是不知道") {
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    CaptureBackend::Options options = fastCapture();
    options.periodFrames = 2048;
    CaptureBackend capture(options);
    const auto started =
        engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 44100, 3)), capture);
    REQUIRE(started.hasValue());
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    // 等要驗的值本身：送出的框數比它早一點點更新
    while (engine.status().deviceBufferMs < 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(engine.status().deviceBufferMs == Approx(2048 * 1000.0 / 44100));
    CHECK_FALSE(engine.status().deviceBufferFellBack);
    engine.stop();

    // 不會呼叫 render() 的後端：不拿上一個裝置的數字
    class Idle final : public auralis::IOutputBackend {
    public:
        QString name() const override { return QStringLiteral("不要資料"); }
        auralis::Result<AudioFormat> open(const AudioFormat& requested) override {
            return requested;
        }
        auralis::Result<bool> start(auralis::IRenderSource&) override { return true; }
        void stop() noexcept override {}
        void close() noexcept override {}
    } idle;
    const auto quiet = engine.play(shortSource(cd()), idle);
    REQUIRE(quiet.hasValue());
    CHECK(quiet.value().deviceBufferMs == -1);
    engine.stop();
}
