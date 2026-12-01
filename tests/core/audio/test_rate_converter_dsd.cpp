// DSD 與取樣率轉換、處理器（US-20 AC-20-5、AC-21-7，T-129）：DoP、原生 DSD、DSD 轉 PCM 都不經
// 轉換器（依 convertsToPcm() 判斷，不看格式外觀）；DSD 轉 PCM 的輸出經處理器（ReplayGain 除外）
// 再接音量，DoP 與原生 DSD 不經任何處理器。
#include "engine_helpers.h"
#include "fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <cstring>

using auralis::AudioFormat;
using auralis::DsdFormat;
using auralis::RateConversionStatus;
using auralis::core::CaptureBackend;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::capsTo192;
using auralis::test::FakeRateConverter;
using auralis::test::fastCapture;
using auralis::test::lsb;
using auralis::test::MemorySource;
using auralis::test::RecordingProcessorFactory;
using auralis::test::sampleAt;
using auralis::test::waitFinished;

namespace {

enum class Route { Dop, Native, ToPcm };

AudioFormat dsd64() {
    AudioFormat format;
    format.dsdRate = 2822400;
    format.bits = 1;
    format.container = 32;
    format.channels = 2;
    return format;
}

/// 假的包裝器：ToPcm 與 Dop 都把每個 DSD 樣本框當成一個 24-in-32 的 PCM 框（最低位元組清成 0，
/// 格式外觀一樣，只有 reason 不同）；Native 原封不動交出 DSD 格式。
class RouteSink final : public auralis::DsdSink {
public:
    explicit RouteSink(Route route) : m_route(route) {}
    QString name() const override { return QStringLiteral("測試包裝器"); }
    auralis::Result<AudioFormat> open(const DsdFormat& format) override {
        m_frameBytes = format.bytesPerFrame();
        if (m_route == Route::Native) {
            return dsd64();
        }
        AudioFormat out;
        out.rate = format.dsdRate / 32;
        out.bits = 24;
        out.container = 32;
        out.channels = format.channels;
        return out;
    }
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override { return dsdFrames; }
    qint64 convert(const std::byte* dsd, qint64 dsdFrames, std::byte* out) noexcept override {
        const auto bytes = static_cast<std::size_t>(dsdFrames * m_frameBytes);
        std::memcpy(out, dsd, bytes);
        for (std::size_t i = 0; m_route != Route::Native && i < bytes; i += 4) {
            out[i] = std::byte{0};
        }
        return dsdFrames;
    }
    QString reason() const override {
        return m_route == Route::ToPcm ? QStringLiteral("DSD 轉 PCM") : QString();
    }

private:
    Route m_route;
    int m_frameBytes = 0;
};

QByteArray randomDsd(qsizetype frames) {
    QByteArray dsd(frames * dsd64().bytesPerFrame(), Qt::Uninitialized);
    quint32 state = 777;
    for (char& byte : dsd) {
        state = state * 1664525u + 1013904223u;
        byte = static_cast<char>(state >> 24);
    }
    return dsd;
}

QByteArray sinkOutput(QByteArray dsd, Route route) {
    for (qsizetype i = 0; route != Route::Native && i < dsd.size(); i += 4) {
        dsd[i] = 0;
    }
    return dsd;
}

} // namespace

TEST_CASE("AC-20-5：DoP、原生 DSD 不經轉換器也不經處理器，位元流原封不動") {
    const Route route = GENERATE(Route::Dop, Route::Native);
    const QByteArray dsd = randomDsd(8820);
    ProcessorChainImpl chain;
    auto rg = std::make_shared<RecordingProcessorFactory>(QStringLiteral("ReplayGain 已套用"), 0.5);
    auto eq = std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 0.5);
    chain.add(rg, 100);
    chain.add(eq, 200);
    auto converter = std::make_shared<FakeRateConverter>();
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<RouteSink>(route));
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    auto status = engine.play(std::make_unique<MemorySource>(dsd64(), dsd), capture);
    REQUIRE(status.hasValue());
    CHECK(status.value().bitPerfect);
    CHECK(status.value().rate.state == RateConversionStatus::State::Dsd);
    REQUIRE(waitFinished(engine));
    CHECK(capture.captured().left(dsd.size()) == sinkOutput(dsd, route));
    CHECK(rg->created == 0);
    CHECK(eq->created == 0);
    CHECK(converter->outputFormatCalls == 0);
    CHECK(converter->processCalls == 0);
}

TEST_CASE("AC-21-7：DSD 轉 PCM 的輸出經權重 200 的處理器、不套用 ReplayGain、不經轉換器") {
    const QByteArray dsd = randomDsd(8820);
    const QByteArray pcm = sinkOutput(dsd, Route::ToPcm);
    ProcessorChainImpl chain;
    auto rg = std::make_shared<RecordingProcessorFactory>(QStringLiteral("ReplayGain 已套用"), 0.5);
    auto eq = std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 0.5);
    chain.add(rg, 100);
    chain.add(eq, 200);
    auto converter = std::make_shared<FakeRateConverter>();
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<RouteSink>(Route::ToPcm));
    engine.setVolume(50);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    auto status = engine.play(std::make_unique<MemorySource>(dsd64(), dsd), capture);
    REQUIRE(status.hasValue());
    const auto& s = status.value();
    CHECK(s.rate.state == RateConversionStatus::State::Dsd);
    CHECK(s.reasons == QStringList{QStringLiteral("DSD 轉 PCM"), QStringLiteral("等化器"),
                                   QStringLiteral("音量 50%")});
    REQUIRE(waitFinished(engine));
    CHECK(rg->created == 0);
    CHECK(eq->created == 1);
    // 處理器拿到的是包裝器轉出的 PCM 格式
    CHECK(eq->preparedRate == 2822400 / 32);
    CHECK(eq->processedFrames >= 8820);
    CHECK(converter->outputFormatCalls == 0);
    CHECK(converter->processCalls == 0);
    // 等化器 × 0.5、音量 50%（0.125）：處理器在音量之前，兩個都作用
    const AudioFormat format = s.outputFormat;
    const QByteArray out = capture.captured();
    REQUIRE(out.size() >= pcm.size());
    qint64 worst = 0;
    for (qsizetype i = 0; i < pcm.size() / 4; ++i) {
        const double expected = static_cast<double>(sampleAt(pcm, format, i)) * 0.5 * 0.125;
        worst = std::max(worst, static_cast<qint64>(std::ceil(std::abs(
                                    static_cast<double>(sampleAt(out, format, i)) - expected))));
    }
    CHECK(worst <= 2 * lsb(format));
}

TEST_CASE("AC-21-6：DSD 轉 PCM 開著處理器時跳轉，從新位置接著送處理過的資料") {
    const qsizetype total = 88200 * 2;
    const QByteArray dsd = randomDsd(total);
    const QByteArray pcm = sinkOutput(dsd, Route::ToPcm);
    ProcessorChainImpl chain;
    auto eq = std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 0.5);
    chain.add(eq, 200);
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<RouteSink>(Route::ToPcm));
    CaptureBackend capture(fastCapture());
    auto status = engine.play(std::make_unique<MemorySource>(dsd64(), dsd), capture);
    REQUIRE(status.hasValue());
    const AudioFormat format = status.value().outputFormat;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    constexpr qsizetype kTarget = 88200;
    REQUIRE(engine.seek(kTarget));
    REQUIRE(waitFinished(engine));
    // 新位置起是包裝器的輸出 × 0.5（不把 DSD 位元流當 PCM 空跑處理器）
    const QByteArray out = capture.captured();
    const auto close = [&](qsizetype outFrame, qsizetype pcmFrame) {
        for (int ch = 0; ch < 2; ++ch) {
            const double expected =
                static_cast<double>(sampleAt(pcm, format, pcmFrame * 2 + ch)) * 0.5;
            if (std::abs(static_cast<double>(sampleAt(out, format, outFrame * 2 + ch)) - expected) >
                2.0 * static_cast<double>(lsb(format))) {
                return false;
            }
        }
        return true;
    };
    qsizetype found = -1;
    for (qsizetype p = 0; (p + 16) * 8 <= out.size() && found < 0; ++p) {
        bool all = true;
        for (qsizetype i = 0; i < 16 && all; ++i) {
            all = close(p + i, kTarget + i);
        }
        found = all ? p : -1;
    }
    REQUIRE(found >= 0);
    qsizetype worstFrame = -1;
    for (qsizetype i = 0; i < total - kTarget && worstFrame < 0; ++i) {
        worstFrame = close(found + i, kTarget + i) ? -1 : i;
    }
    CHECK(worstFrame == -1);
}
