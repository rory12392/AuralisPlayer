// 取樣率轉換接進播放引擎（US-20，T-129）：用假轉換器與 Capture 後端驗證輸出格式、框數、
// 處理順序（處理器 → 轉換器 → 音量）、無縫接續、換族重開、跳轉後 reset、關閉時逐位元相同。
#include "engine_helpers.h"
#include "fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <deque>

using auralis::AudioFormat;
using auralis::RateConversionStatus;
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
using auralis::test::RecordingProcessorFactory;
using auralis::test::startsWithThenSilence;
using auralis::test::waitFinished;
using auralis::test::worstRepeatError;
using State = RateConversionStatus::State;

namespace {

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

bool waitUntilFinished(PlaybackEngine& engine, int timeoutMs = 30000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!engine.isFinished() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return engine.isFinished();
}

/// data 裡從 from 起（框）全是 0。
bool silentFrom(const QByteArray& data, qsizetype fromByte) {
    for (qsizetype i = fromByte; i < data.size(); ++i) {
        if (data[i] != 0) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE("AC-20-3：沒有轉換器時輸出和來源逐位元相同（位元完美，同 AC-02-1）") {
    const QByteArray pcm = makeNoise(cd(), 22050, 3);
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), capture);
    REQUIRE(status.hasValue());
    CHECK(status.value().bitPerfect);
    CHECK(status.value().rate.state == State::Off);
    REQUIRE(waitFinished(engine));
    CHECK(startsWithThenSilence(capture.captured(), pcm));
}

TEST_CASE("AC-20-1：有轉換器但目標不高於來源或裝置能力不明時不轉換，仍逐位元相同") {
    const QByteArray pcm = makeNoise(cd(), 22050, 4);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>();
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    const bool knownCaps = GENERATE(true, false);
    if (knownCaps) {
        auralis::DeviceCaps caps;
        caps.rates = {44100, 48000}; // 最高同族就是來源本身
        caps.maxBits = 24;
        capture.setDeviceCaps(caps);
    }
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), capture);
    REQUIRE(status.hasValue());
    CHECK(status.value().bitPerfect);
    CHECK(status.value().rate.state == State::NotHigher);
    CHECK(status.value().rate.deviceRates.size() == (knownCaps ? 2 : 0));
    REQUIRE(waitFinished(engine));
    CHECK(startsWithThenSilence(capture.captured(), pcm));
    CHECK(converter->prepareCalls == 0);
    CHECK(converter->processCalls == 0);
}

TEST_CASE(
    "AC-20-3：外掛不轉換這個格式（回空）而裝置有更高的同族取樣率時狀態是 Unsupported（T-197）") {
    const QByteArray pcm = makeNoise(cd(), 22050, 6);
    ProcessorChainImpl chain;
    // 上限等於來源：假轉換器回空，裝置卻收得下 88.2／176.4 kHz
    auto converter = std::make_shared<FakeRateConverter>(0, 44100);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), capture);
    REQUIRE(status.hasValue());
    CHECK(status.value().bitPerfect);
    CHECK(status.value().rate.state == State::Unsupported);
    CHECK(status.value().rate.deviceRates == capsTo192().rates);
    REQUIRE(waitFinished(engine));
    CHECK(startsWithThenSilence(capture.captured(), pcm));
    CHECK(converter->prepareCalls == 0);
}

TEST_CASE("AC-20-1：外掛給的格式不高於來源時狀態是 NotHigher，照原取樣率播（T-197）") {
    const QByteArray pcm = makeNoise(cd(), 22050, 7);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>();
    converter->sameRateOutput = true;
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), capture);
    REQUIRE(status.hasValue());
    CHECK(status.value().bitPerfect);
    CHECK(status.value().rate.state == State::NotHigher);
    CHECK(status.value().rate.deviceRates == capsTo192().rates);
    REQUIRE(waitFinished(engine));
    CHECK(startsWithThenSilence(capture.captured(), pcm));
    CHECK(converter->prepareCalls == 0);
}

TEST_CASE("AC-21-7：轉換器開著時以它給的格式開裝置，處理順序是處理器 → 轉換器 → 音量") {
    const QByteArray pcm = makeNoise(cd(), 11025, 5);
    ProcessorChainImpl chain;
    auto eq = std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 1.0);
    chain.add(eq, 200);
    auto converter = std::make_shared<FakeRateConverter>(0, 176400);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    engine.setVolume(70);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), capture);
    REQUIRE(status.hasValue());
    const auto& s = status.value();
    CHECK(s.outputFormat == pcmFormat(176400, 24));
    CHECK(s.deviceFormat.rate == 176400);
    CHECK_FALSE(s.bitPerfect);
    CHECK(s.rate.state == State::Converting);
    CHECK(s.rate.sourceRate == 44100);
    CHECK(s.rate.outputRate == 176400);
    CHECK(s.reasons == QStringList{QStringLiteral("等化器"),
                                   QStringLiteral("升頻 44.1 → 176.4 kHz"),
                                   QStringLiteral("音量 70%")});
    // 處理器看到的是來源取樣率（在轉換器前面），轉換器收到的輸入是來源格式
    CHECK(eq->preparedRate == 44100);
    CHECK(converter->lastInput == cd());
    REQUIRE(waitFinished(engine));
    CHECK(engine.underruns() == 0);
    CHECK(converter->inputFrames == 11025);
    CHECK(eq->processedFrames == 11025);
    // 曲尾推出群延遲（latency 0 的假轉換器只回 0 框）
    CHECK(converter->drainCalls >= 1);
}

TEST_CASE("AC-20-1：轉換後的框數與內容是輸入的整數倍重複（音量 100%）") {
    const QByteArray pcm = makeNoise(cd(), 11025, 6);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(37, 176400);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), capture);
    REQUIRE(status.hasValue());
    REQUIRE(waitFinished(engine));
    const QByteArray out = capture.captured();
    const qint64 expectedFrames = 37 + 11025 * 4; // 延遲 + 4 倍，drain 推出最後 37 框
    REQUIRE(out.size() >= expectedFrames * 8);
    CHECK(worstRepeatError(pcm, 2, 4, 37, out, expectedFrames) <= 1);
    CHECK(silentFrom(out, expectedFrames * 8));
}

TEST_CASE("AC-20-4：同輸出取樣率的相鄰曲目保留濾波狀態接續，交界不插入靜音") {
    const QByteArray a = makeNoise(cd(), 8820, 7);
    const QByteArray b = makeNoise(cd(), 8820, 8);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(29, 176400);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(cd(), b, 2);
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    EngineTrack first{std::make_unique<MemorySource>(cd(), a), 0, -1, 1};
    REQUIRE(engine.play(std::move(first), capture).hasValue());
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    CHECK(capture.sessions().size() == 1);
    // 只準備一次、中間沒有 drain／reset：兩首在同一條濾波狀態裡
    CHECK(converter->prepareCalls == 1);
    CHECK(converter->resetCalls == 0);
    const qint64 frames = 29 + (8820 + 8820) * 4;
    const QByteArray out = capture.captured();
    REQUIRE(out.size() >= frames * 8);
    CHECK(worstRepeatError(a + b, 2, 4, 29, out, frames) <= 1);
}

TEST_CASE("AC-20-4：輸出取樣率不同時先 drain 推出群延遲，再照換格式的流程重開裝置") {
    const QByteArray a = makeNoise(cd(), 8820, 9);
    const QByteArray b = makeNoise(pcmFormat(48000, 16), 9600, 10);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(31, 192000);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(pcmFormat(48000, 16), b, 2);
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    EngineTrack first{std::make_unique<MemorySource>(cd(), a), 0, -1, 1};
    REQUIRE(engine.play(std::move(first), capture).hasValue());
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    const auto sessions = capture.sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(sessions[0].format.rate == 176400);
    CHECK(sessions[1].format.rate == 192000);
    CHECK(converter->prepareCalls == 2);
    // 第一段：延遲 + 4 倍 + drain 推出的尾巴都在，之後是靜音（排空、換裝置前不爆音）
    const qint64 framesA = 31 + 8820 * 4;
    REQUIRE(sessions[0].data.size() >= framesA * 8);
    CHECK(worstRepeatError(a, 2, 4, 31, sessions[0].data, framesA) <= 1);
    CHECK(silentFrom(sessions[0].data, framesA * 8));
    // 第二段：新裝置先送 50 毫秒靜音
    const qsizetype silence = 192000 / 20 * 8;
    CHECK(silentFrom(sessions[1].data.left(silence), 0));
}

TEST_CASE("AC-20-4：跳轉時 reset 轉換器，之後沒有舊位置的殘響") {
    const QByteArray pcm = makeNoise(cd(), 44100 * 4, 11);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(64, 176400);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), pcm), capture).hasValue());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    REQUIRE(engine.seek(44100 * 3));
    // 跳轉在解碼執行緒處理（位置在處理前就回報目標）：等它 reset 轉換器
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (converter->resetCalls == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(converter->resetCalls == 1);
    // 新位置的第一個樣本晚轉換器的延遲（64 框）才出現，位置照這個對齊
    CHECK(engine.position().frames >= 176400 * 3 - 64);
    REQUIRE(waitFinished(engine));
    // 新位置的第一段（3 秒處重複 4 倍）前面緊接的是 reset 後延遲線吐出的 64 框 0，
    // 不是跳轉前留在濾波器裡的舊樣本
    const QByteArray out = capture.captured();
    const QByteArray target = pcm.mid(44100 * 3 * 4);
    const qint64 frames = out.size() / 8;
    qint64 found = -1;
    for (qint64 p = 64; p + 64 <= frames && found < 0; ++p) {
        if (worstRepeatError(target, 2, 4, 0, out.mid(p * 8, 64 * 8), 64) <= 1) {
            found = p;
        }
    }
    REQUIRE(found >= 64);
    // 0 經 TPDF 抖動轉回 24 位元，最多差 1 個最低位元
    CHECK(worstRepeatError(QByteArray(), 2, 4, 64, out.mid((found - 64) * 8, 64 * 8), 64) <= 1);
}
