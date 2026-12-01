// 取樣率轉換的接續（US-20 AC-20-4，M-08 審查修正）：換格式等著重開裝置的空窗裡，緩衝裡的這首
// 仍是轉換過的資料（重做、跳轉都照轉換的路徑）；同輸出取樣率、不同來源取樣率的接續，
// 同一個裝置上「轉換 ↔ 不轉換」的接續，升頻中改音量。
#include "engine_helpers.h"
#include "fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <deque>
#include <functional>

using auralis::AudioFormat;
using auralis::DeviceCaps;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::NextTrackProvider;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::capsTo192;
using auralis::test::cd;
using auralis::test::FakeRateConverter;
using auralis::test::fastCapture;
using auralis::test::halfScale;
using auralis::test::makeNoise;
using auralis::test::makeProbe;
using auralis::test::MemorySource;
using auralis::test::pcmFormat;
using auralis::test::sampleAt;
using auralis::test::worstRepeatError;

namespace {

/// 依序交出事先準備好的曲目；交出前先呼叫 onAsk（例：在預開下一首的當下要求跳轉）。
class ListProvider final : public NextTrackProvider {
public:
    void add(AudioFormat format, QByteArray data, quint64 token) {
        m_tracks.push_back(
            EngineTrack{std::make_unique<MemorySource>(format, std::move(data)), 0, -1, token});
    }
    std::optional<EngineTrack> nextTrack() override {
        if (onAsk) {
            onAsk();
            onAsk = nullptr;
        }
        if (m_tracks.empty()) {
            return std::nullopt;
        }
        EngineTrack track = std::move(m_tracks.front());
        m_tracks.pop_front();
        return track;
    }
    std::function<void()> onAsk;

private:
    std::deque<EngineTrack> m_tracks;
};

/// 第一次 prepare 時（play() 開裝置的當下）要求一次重做：解碼執行緒的第一輪就會處理它，
/// 那時第一首已經在預填時解完、等著換格式重開裝置（重做落在換格式的空窗裡）。
class RedoOnPrepareFactory final : public auralis::IProcessorFactory {
public:
    explicit RedoOnPrepareFactory(ProcessorChainImpl& chain) : m_chain(chain) {}
    QString name() const override { return QStringLiteral("要求重做"); }
    std::unique_ptr<auralis::IProcessor> create() override {
        return std::make_unique<Processor>(*this);
    }

private:
    class Processor final : public auralis::IProcessor {
    public:
        explicit Processor(RedoOnPrepareFactory& owner) : m_owner(owner) {}
        void prepare(const AudioFormat& format) override {
            (void)format;
            if (m_owner.m_armed.exchange(false)) {
                m_owner.m_chain.requestRedo();
            }
        }
        bool isActive() const noexcept override { return true; }
        QString reason() const override { return QStringLiteral("要求重做"); }
        void process(double* samples, qint64 frames, int channels) noexcept override {
            (void)samples;
            (void)frames;
            (void)channels;
        }

    private:
        RedoOnPrepareFactory& m_owner;
    };

    ProcessorChainImpl& m_chain;
    std::atomic<bool> m_armed{true};
};

bool waitUntilFinished(PlaybackEngine& engine, int timeoutMs = 30000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!engine.isFinished() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return engine.isFinished();
}

bool silentFrom(const QByteArray& data, qsizetype fromByte) {
    for (qsizetype i = fromByte; i < data.size(); ++i) {
        if (data[i] != 0) {
            return false;
        }
    }
    return true;
}

/// 192 kHz 以內加上 352.8 kHz（44.1 × 8、88.2 × 4 都到這裡）。
DeviceCaps capsTo352() {
    DeviceCaps caps = capsTo192();
    caps.rates.append(352800);
    return caps;
}

} // namespace

TEST_CASE("AC-20-4：換格式等著重開裝置時要求重做，不把已升頻的資料當原始資料收回") {
    const QByteArray a = makeNoise(cd(), 8820, 51);
    const QByteArray b = makeNoise(pcmFormat(48000, 16), 9600, 52);
    ProcessorChainImpl chain;
    chain.add(std::make_shared<RedoOnPrepareFactory>(chain), 200);
    auto converter = std::make_shared<FakeRateConverter>(0, 192000);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(pcmFormat(48000, 16), b, 2);
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    EngineTrack first{std::make_unique<MemorySource>(cd(), a), 0, -1, 1};
    REQUIRE(engine.play(std::move(first), capture).hasValue());
    // 緩衝裡的這首經過轉換器：處理器的重做要由上層從目前位置重開
    CHECK(engine.redoNeedsRestart());
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    const auto sessions = capture.sessions();
    REQUIRE(sessions.size() == 2);
    // 第一段：44.1 → 176.4 kHz 的 4 倍重複完整送出、之後是靜音（沒有被收回再以原始格式重寫）
    const qint64 framesA = 8820 * 4;
    REQUIRE(sessions[0].format.rate == 176400);
    REQUIRE(sessions[0].data.size() >= framesA * 8);
    CHECK(worstRepeatError(a, 2, 4, 0, sessions[0].data, framesA) <= 1);
    CHECK(silentFrom(sessions[0].data, framesA * 8));
    // 第二段：48 → 192 kHz，先 50 毫秒靜音再接第二首
    const qint64 silence = 192000 / 20;
    REQUIRE(sessions[1].format.rate == 192000);
    REQUIRE(sessions[1].data.size() >= (silence + 9600 * 4) * 8);
    CHECK(worstRepeatError(b, 2, 4, 0, sessions[1].data.mid(silence * 8), 9600 * 4) <= 1);
}

TEST_CASE("AC-20-4：換格式等著重開裝置時跳轉，重設轉換器、照轉換的路徑接著送") {
    const QByteArray a = makeNoise(cd(), 8820, 53);
    const QByteArray b = makeNoise(pcmFormat(48000, 16), 9600, 54);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 192000);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(pcmFormat(48000, 16), b, 2);
    // 預開下一首的當下（play() 預填中）要求跳轉：解碼執行緒的第一輪處理它，
    // 那時第一首已經解完、等著換格式重開裝置
    constexpr qint64 kTarget = 4410;
    bool sought = false;
    provider.onAsk = [&] {
        sought = engine.seek(kTarget);
    };
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    EngineTrack first{std::make_unique<MemorySource>(cd(), a), 0, -1, 1};
    REQUIRE(engine.play(std::move(first), capture).hasValue());
    REQUIRE(sought);
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    CHECK(converter->resetCalls == 1);
    const auto sessions = capture.sessions();
    REQUIRE(sessions.size() == 2);
    // 第一段裡找跳轉目標的 4 倍重複：從那裡起一直到這首結尾都對，之後是靜音
    const QByteArray& out = sessions[0].data;
    const QByteArray rest = a.mid(kTarget * 4);
    const qint64 restFrames = (8820 - kTarget) * 4;
    qint64 found = -1;
    for (qint64 p = 0; p * 8 + restFrames * 8 <= out.size() && found < 0; ++p) {
        if (worstRepeatError(rest, 2, 4, 0, out.mid(p * 8, 64 * 8), 64) <= 1) {
            found = p;
        }
    }
    REQUIRE(found >= 0);
    CHECK(worstRepeatError(rest, 2, 4, 0, out.mid(found * 8), restFrames) <= 1);
    CHECK(silentFrom(out, (found + restFrames) * 8));
    CHECK(sessions[1].format.rate == 192000);
}

TEST_CASE("AC-20-4：來源取樣率不同、升頻到同一個取樣率的接續，不重開裝置、交界不插入靜音") {
    const QByteArray a = makeNoise(cd(), 8820, 55);
    const QByteArray b = makeNoise(pcmFormat(88200, 16), 8820, 56);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 384000);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(pcmFormat(88200, 16), b, 2);
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo352());
    EngineTrack first{std::make_unique<MemorySource>(cd(), a), 0, -1, 1};
    auto status = engine.play(std::move(first), capture);
    REQUIRE(status.hasValue());
    CHECK(status.value().outputFormat == pcmFormat(352800, 24));
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    CHECK(capture.sessions().size() == 1);
    // 換轉換（44.1 × 8 → 88.2 × 4）：先 drain 再 prepare，同一次開啟裡緊接著
    CHECK(converter->prepareCalls == 2);
    CHECK(converter->lastInput == pcmFormat(88200, 16));
    CHECK(engine.underruns() == 0);
    const QByteArray out = capture.captured();
    const qint64 framesA = 8820 * 8;
    const qint64 framesB = 8820 * 4;
    REQUIRE(out.size() >= (framesA + framesB) * 8);
    CHECK(worstRepeatError(a, 2, 8, 0, out, framesA) <= 1);
    CHECK(worstRepeatError(b, 2, 4, 0, out.mid(framesA * 8), framesB) <= 1);
    CHECK(silentFrom(out, (framesA + framesB) * 8));
}

TEST_CASE("AC-20-4：同一個裝置上轉換與不轉換的曲目相接，不重開裝置、交界不插入靜音") {
    const bool convertFirst = GENERATE(true, false);
    const AudioFormat hires = pcmFormat(176400, 24);
    const QByteArray low = makeNoise(cd(), 8820, 57);
    const QByteArray high = makeNoise(hires, 8820 * 4, 58);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 176400);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    if (convertFirst) {
        provider.add(hires, high, 2);
    } else {
        provider.add(cd(), low, 2);
    }
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    EngineTrack first{convertFirst ? std::make_unique<MemorySource>(cd(), low)
                                   : std::make_unique<MemorySource>(hires, high),
                      0, -1, 1};
    REQUIRE(engine.play(std::move(first), capture).hasValue());
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    CHECK(capture.sessions().size() == 1);
    CHECK(converter->prepareCalls == 1);
    CHECK(engine.underruns() == 0);
    const QByteArray out = capture.captured();
    const qint64 frames = 8820 * 4;
    REQUIRE(out.size() >= frames * 2 * 8);
    // 轉換的那一首是 4 倍重複，不轉換的那一首逐位元相同
    const QByteArray firstPart = out.left(frames * 8);
    const QByteArray secondPart = out.mid(frames * 8, frames * 8);
    if (convertFirst) {
        CHECK(worstRepeatError(low, 2, 4, 0, firstPart, frames) <= 1);
        CHECK(secondPart == high);
    } else {
        CHECK(firstPart == high);
        CHECK(worstRepeatError(low, 2, 4, 0, secondPart, frames) <= 1);
    }
    CHECK(silentFrom(out, frames * 2 * 8));
}

TEST_CASE("AC-02-7：升頻中改音量，不重開裝置、不重做緩衝，約緩衝長度後換成新音量") {
    const QByteArray probe = makeProbe(cd(), 44100 * 2, 59);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 176400);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    capture.setDeviceCaps(capsTo192());
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), probe), capture).hasValue());
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    engine.setVolume(50);
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    CHECK(capture.sessions().size() == 1);
    CHECK(converter->prepareCalls == 1);
    CHECK(converter->resetCalls == 0);
    CHECK(engine.underruns() == 0);
    // 左聲道是固定的半刻度：開頭是原本的增益，曲尾是 50%（0.125）
    const AudioFormat out24 = pcmFormat(176400, 24);
    const QByteArray out = capture.captured();
    const qint64 frames = 44100 * 2 * 4;
    REQUIRE(out.size() >= frames * 8);
    const double full = static_cast<double>(halfScale(cd()) << 16);
    CHECK(std::abs(static_cast<double>(sampleAt(out, out24, 0)) / full - 1.0) < 0.001);
    const double tail = static_cast<double>(sampleAt(out, out24, (frames - 100) * 2)) / full;
    CHECK(std::abs(tail - 0.125) < 0.001);
}
