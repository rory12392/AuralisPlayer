// 開了裝置才知道能力的後端（ASIO，T-143）：引擎開裝置前問不到能力時，開了之後再問一次，
// 目標格式不同就在開始播放前以新格式重開一次；之後同一個裝置接著播的曲目不再重開。
#include "dop_test_sink.h"
#include "engine_helpers.h"
#include "fake_dsd_converter.h"
#include "fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <deque>

using auralis::AudioFormat;
using auralis::DeviceCaps;
using auralis::RateConversionStatus;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::NextTrackProvider;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::capsTo192;
using auralis::test::cd;
using auralis::test::dsdPatternBytes;
using auralis::test::FakeDsdConverter;
using auralis::test::FakeRateConverter;
using auralis::test::fastCapture;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::PassthroughDsdSink;
using auralis::test::pcmFormat;
using auralis::test::startsWithThenSilence;
using auralis::test::StatelessDopSink;
using State = RateConversionStatus::State;

namespace {

/// 像 ASIO 外掛：只有開啟中的裝置回報能力，沒開啟時回空的（不知道）。記下每次問到的結果。
class OpenCapsBackend final : public auralis::IOutputBackend, public auralis::DeviceCapsSource {
public:
    explicit OpenCapsBackend(DeviceCaps caps) : m_caps(std::move(caps)), m_capture(fastCapture()) {}

    QString name() const override { return QStringLiteral("開了才知道"); }
    auralis::Result<AudioFormat> open(const AudioFormat& requested) override {
        auto opened = m_capture.open(requested);
        m_open = opened.hasValue();
        return opened;
    }
    auralis::Result<bool> start(auralis::IRenderSource& source) override {
        return m_capture.start(source);
    }
    void stop() noexcept override { m_capture.stop(); }
    void close() noexcept override {
        m_capture.close();
        m_open = false;
    }
    auralis::OutputErrorKind lastErrorKind() const noexcept override {
        return auralis::OutputErrorKind::Other;
    }
    std::optional<auralis::OutputError> playbackError() const override { return std::nullopt; }
    QString signalChange() const override { return {}; }
    DeviceCaps deviceCaps(quint16 channels) override {
        (void)channels;
        asked.push_back(m_open);
        return m_open ? m_caps : DeviceCaps{};
    }

    const CaptureBackend& capture() const { return m_capture; }
    /// 每次 deviceCaps() 被問時裝置是否開啟中。
    std::vector<bool> asked;

private:
    DeviceCaps m_caps;
    CaptureBackend m_capture;
    bool m_open = false;
};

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

/// 回報的能力含高取樣率，實際以那些取樣率開（這個位元深度）時回報格式不支援
/// （例：裝置在高取樣率只收較低的位元數）。
class RejectingBackend final : public auralis::IOutputBackend, public auralis::DeviceCapsSource {
public:
    RejectingBackend(DeviceCaps caps, quint32 maxOpenRate)
        : m_caps(std::move(caps)), m_maxOpenRate(maxOpenRate), m_capture(fastCapture()) {}

    QString name() const override { return QStringLiteral("高取樣率開不了"); }
    auralis::Result<AudioFormat> open(const AudioFormat& requested) override {
        opened.push_back(requested);
        if (requested.rate > m_maxOpenRate) {
            m_kind = auralis::OutputErrorKind::FormatNotSupported;
            return auralis::Error{QStringLiteral("格式不支援"), 0, QStringLiteral("open")};
        }
        m_kind = auralis::OutputErrorKind::Other;
        return m_capture.open(requested);
    }
    auralis::Result<bool> start(auralis::IRenderSource& source) override {
        return m_capture.start(source);
    }
    void stop() noexcept override { m_capture.stop(); }
    void close() noexcept override { m_capture.close(); }
    auralis::OutputErrorKind lastErrorKind() const noexcept override { return m_kind; }
    std::optional<auralis::OutputError> playbackError() const override { return std::nullopt; }
    QString signalChange() const override { return {}; }
    DeviceCaps deviceCaps(quint16 channels) override {
        (void)channels;
        return m_caps;
    }

    const CaptureBackend& capture() const { return m_capture; }
    std::vector<AudioFormat> opened;

private:
    DeviceCaps m_caps;
    quint32 m_maxOpenRate;
    CaptureBackend m_capture;
    auralis::OutputErrorKind m_kind = auralis::OutputErrorKind::Other;
};

/// 不回報能力、也不收任何 DSD 格式的裝置（以 DSD 開時回報格式不支援）。
class NoDsdBackend final : public auralis::IOutputBackend {
public:
    NoDsdBackend() : m_capture(fastCapture()) {}

    QString name() const override { return QStringLiteral("不收 DSD"); }
    auralis::Result<AudioFormat> open(const AudioFormat& requested) override {
        opened.push_back(requested);
        if (requested.dsdRate != 0) {
            m_kind = auralis::OutputErrorKind::FormatNotSupported;
            return auralis::Error{QStringLiteral("裝置不收這個 DSD 速率"), 0,
                                  QStringLiteral("open")};
        }
        m_kind = auralis::OutputErrorKind::Other;
        return m_capture.open(requested);
    }
    auralis::Result<bool> start(auralis::IRenderSource& source) override {
        return m_capture.start(source);
    }
    void stop() noexcept override { m_capture.stop(); }
    void close() noexcept override { m_capture.close(); }
    auralis::OutputErrorKind lastErrorKind() const noexcept override { return m_kind; }
    std::optional<auralis::OutputError> playbackError() const override { return std::nullopt; }
    QString signalChange() const override { return {}; }

    std::vector<AudioFormat> opened;

private:
    CaptureBackend m_capture;
    auralis::OutputErrorKind m_kind = auralis::OutputErrorKind::Other;
};

bool waitUntilFinished(PlaybackEngine& engine, int timeoutMs = 30000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!engine.isFinished() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return engine.isFinished();
}

} // namespace

TEST_CASE("AC-20-1：開了才知道能力的裝置，第一次開啟後以升頻的格式重開一次，下一首接續不重開") {
    const QByteArray a = makeNoise(cd(), 8820, 41);
    const QByteArray b = makeNoise(cd(), 8820, 42);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 176400);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(cd(), b, 2);
    engine.setNextTrackProvider(&provider);
    OpenCapsBackend backend(capsTo192());
    EngineTrack first{std::make_unique<MemorySource>(cd(), a), 0, -1, 1};
    auto status = engine.play(std::move(first), backend);
    REQUIRE(status.hasValue());
    CHECK(status.value().outputFormat == pcmFormat(176400, 24));
    CHECK(status.value().deviceFormat.rate == 176400);
    CHECK(status.value().rate.state == State::Converting);
    CHECK(status.value().rate.deviceRates == capsTo192().rates);
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    // 開裝置前問不到（沒開啟）→ 以來源格式開 → 開了再問到 → 以 176.4 kHz 重開；
    // 第二首照同一個輸出格式接在同一次開啟裡（不再開關裝置）
    CHECK(backend.asked == std::vector<bool>{false, true});
    const auto sessions = backend.capture().sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(sessions.at(0).format == cd());
    CHECK(sessions.at(0).data.isEmpty());
    CHECK(sessions.at(1).format == pcmFormat(176400, 24));
    CHECK(converter->prepareCalls == 1);
    const qint64 frames = (8820 + 8820) * 4;
    const QByteArray out = backend.capture().captured();
    REQUIRE(out.size() >= frames * 8);
    CHECK(auralis::test::worstRepeatError(a + b, 2, 4, 0, out, frames) <= 1);
}

TEST_CASE("AC-20-1：開了才知道的能力沒有更高的同族取樣率時不重開，狀態列出裝置取樣率") {
    const QByteArray pcm = makeNoise(cd(), 4410, 43);
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeRateConverter>());
    PlaybackEngine engine(chain);
    DeviceCaps caps;
    caps.rates = {44100, 48000};
    caps.maxBits = 24;
    OpenCapsBackend backend(caps);
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), backend);
    REQUIRE(status.hasValue());
    CHECK(status.value().bitPerfect);
    CHECK(status.value().rate.state == State::NotHigher);
    CHECK(status.value().rate.deviceRates == caps.rates);
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    CHECK(backend.capture().sessions().size() == 1);
}

TEST_CASE("AC-20-1：開了也不知道能力的裝置（共享模式）只開一次，照原取樣率播") {
    const QByteArray pcm = makeNoise(cd(), 4410, 44);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>();
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    OpenCapsBackend backend(DeviceCaps{});
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), backend);
    REQUIRE(status.hasValue());
    CHECK(status.value().rate.state == State::NotHigher);
    CHECK(status.value().rate.deviceRates.isEmpty());
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    CHECK(backend.capture().sessions().size() == 1);
    CHECK(converter->prepareCalls == 0);
}

TEST_CASE("AC-20-1：沒有轉換器時不問裝置能力，也不重開") {
    const QByteArray pcm = makeNoise(cd(), 4410, 45);
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    OpenCapsBackend backend(capsTo192());
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), backend);
    REQUIRE(status.hasValue());
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    CHECK(backend.asked.empty());
    CHECK(backend.capture().sessions().size() == 1);
}

TEST_CASE("AC-20-1：以轉換後的格式開不了時退回原取樣率播這首，不當成不能播；下一首照樣無縫接續") {
    const QByteArray a = makeNoise(cd(), 8820, 46);
    const QByteArray b = makeNoise(cd(), 8820, 47);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(0, 176400);
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    ListProvider provider;
    provider.add(cd(), b, 2);
    engine.setNextTrackProvider(&provider);
    RejectingBackend backend(capsTo192(), 96000);
    EngineTrack first{std::make_unique<MemorySource>(cd(), a), 0, -1, 1};
    auto status = engine.play(std::move(first), backend);
    REQUIRE(status.hasValue());
    CHECK(status.value().outputFormat == cd());
    CHECK(status.value().deviceFormat.rate == 44100);
    CHECK(status.value().rate.state == State::NotHigher);
    CHECK(status.value().bitPerfect);
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    // 先試 176.4 kHz（開不了）→ 原取樣率；下一首不再試開不了的格式，接在同一次開啟裡
    REQUIRE(backend.opened.size() == 2);
    CHECK(backend.opened[0].rate == 176400);
    CHECK(backend.opened[1] == cd());
    REQUIRE(backend.capture().sessions().size() == 1);
    CHECK(startsWithThenSilence(backend.capture().captured(), a + b));
}

TEST_CASE("AC-28-4：還沒開過、不知道能力的裝置，PCM 轉 DSD 不先擋，照 DSD 格式直接開（T-158）") {
    // 像 ASIO 第一次開：開裝置前問不到能力，轉換器照設定輸出 DSD64（不看能力）
    const bool native = GENERATE(true, false);
    std::shared_ptr<auralis::DsdSink> sink;
    if (native) {
        sink = std::make_shared<PassthroughDsdSink>();
    } else {
        sink = std::make_shared<StatelessDopSink>();
    }
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeDsdConverter>(2822400, true));
    PlaybackEngine engine(chain);
    engine.setDsdSink(sink);
    DeviceCaps caps = capsTo192();
    caps.dsdRates = {2822400};
    OpenCapsBackend backend(caps);
    const qsizetype frames = 4410;
    auto status =
        engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), frames, 48)), backend);
    REQUIRE(status.hasValue());
    CHECK_FALSE(engine.dsdPathRejected());
    CHECK(status.value().rate.state == State::ToDsd);
    CHECK(status.value().rate.outputRate == 2822400);
    CHECK(status.value().outputFormat.rate == (native ? 0u : 176400u));
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    // 開裝置前問一次（不知道），以 DSD 開了就不再為了能力重開
    CHECK(backend.asked == std::vector<bool>{false});
    REQUIRE(backend.capture().sessions().size() == 1);
    if (native) {
        const QByteArray dsd = dsdPatternBytes(frames * 2);
        CHECK(backend.capture().captured().left(dsd.size()) == dsd);
    }
}

TEST_CASE("AC-28-4：不知道能力時照 DSD 開，裝置真的不收該 DSD 速率才照 AC-02-2 回格式不支援") {
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeDsdConverter>(5644800, true));
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<PassthroughDsdSink>());
    NoDsdBackend backend;
    auto status =
        engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 4410, 49)), backend);
    CHECK_FALSE(status.hasValue());
    CHECK(backend.lastErrorKind() == auralis::OutputErrorKind::FormatNotSupported);
    REQUIRE(backend.opened.size() == 1);
    CHECK(backend.opened[0].dsdRate == 5644800);
}

TEST_CASE("AC-28-4：不知道能力時超過核心 DSD 速率上限的不開，照原取樣率播（T-196）") {
    // 外掛違約回 DSD1024：照「外掛回了不採用的格式」處理；DSD256 照舊以 DSD 開
    const quint32 rate = GENERATE(11289600u, 45158400u);
    const bool overCap = rate > 22579200;
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeDsdConverter>(rate, true));
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<PassthroughDsdSink>());
    OpenCapsBackend backend(capsTo192());
    const QByteArray data = makeNoise(cd(), 4410, 51);
    auto status = engine.play(std::make_unique<MemorySource>(cd(), data), backend);
    REQUIRE(status.hasValue());
    // 超過上限算外掛回了不採用的格式（T-197：Unsupported）
    CHECK(status.value().rate.state == (overCap ? State::Unsupported : State::ToDsd));
    REQUIRE(waitUntilFinished(engine));
    engine.stop();
    const auto sessions = backend.capture().sessions();
    REQUIRE(sessions.size() == 1);
    CHECK(sessions[0].format.dsdRate == (overCap ? 0u : rate));
    if (overCap) {
        CHECK(sessions[0].format == cd());
        CHECK(startsWithThenSilence(sessions[0].data, data));
    }
}

TEST_CASE("AC-28-4：知道裝置的 PCM 能力而 DSD 速率不在其中時仍不開裝置（T-158 不改這條）") {
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeDsdConverter>(5644800, true));
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<PassthroughDsdSink>());
    DeviceCaps caps = capsTo192();
    caps.dsdRates = {2822400};
    RejectingBackend backend(caps, 192000);
    auto status =
        engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 4410, 50)), backend);
    CHECK_FALSE(status.hasValue());
    CHECK(engine.dsdPathRejected());
    CHECK(backend.opened.empty());
}
