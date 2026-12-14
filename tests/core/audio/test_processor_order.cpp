// 處理器鏈的排序權重（AC-21-7：ReplayGain → 等化器 → 取樣率轉換 → 音量）：
// 依權重由小到大串接、同權重照註冊順序，不受註冊（模組啟動）順序影響。
// 非位元完美原因的順序（T-194，P-115）：在處理器之前發生的 DSD 轉 PCM、處理器、升頻、音量，
// 最後才是輸出端的原因（浮點轉整數、共享模式）。播放列與輸出面板共用。
#include "engine_helpers.h"
#include "fake_dsd_converter.h"
#include "fake_rate_converter.h"

#include "audio/processor_chain_impl.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>

using auralis::AudioFormat;
using auralis::DeviceCaps;
using auralis::IProcessor;
using auralis::IProcessorFactory;
using auralis::ProcessorChain;
using auralis::core::CaptureBackend;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::cd;
using auralis::test::dsdOutputFormat;
using auralis::test::FakeRateConverter;
using auralis::test::fastCapture;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::RecordingProcessorFactory;
using auralis::test::ToPcmDsdSink;
using auralis::test::waitFinished;

namespace {

const AudioFormat kFormat{48000, 24, 32, 2, false, 0};
constexpr qint64 kFrames = 12000;

/// 帶標記的處理器：先加 offset 再乘 gain（兩個處理器的先後會讓結果不同）。
class TaggedProcessor final : public IProcessor {
public:
    TaggedProcessor(QString tag, double offset, double gain)
        : m_tag(std::move(tag)), m_offset(offset), m_gain(gain) {}
    void prepare(const AudioFormat&) override {}
    bool isActive() const noexcept override { return true; }
    QString reason() const override { return m_tag; }
    void process(double* samples, qint64 frames, int channels) noexcept override {
        for (qint64 i = 0; i < frames * channels; ++i) {
            samples[i] = (samples[i] + m_offset) * m_gain;
        }
    }

private:
    QString m_tag;
    double m_offset;
    double m_gain;
};

class TaggedFactory final : public IProcessorFactory {
public:
    explicit TaggedFactory(QString tag, double offset = 0.0, double gain = 1.0)
        : m_tag(std::move(tag)), m_offset(offset), m_gain(gain) {}
    QString name() const override { return m_tag; }
    std::unique_ptr<IProcessor> create() override {
        return std::make_unique<TaggedProcessor>(m_tag, m_offset, m_gain);
    }

private:
    QString m_tag;
    double m_offset;
    double m_gain;
};

QStringList createdOrder(const ProcessorChainImpl& chain) {
    QStringList tags;
    for (const auto& processor : chain.createAll()) {
        tags << processor->reason();
    }
    return tags;
}

/// 每個樣本都是 value 的 24-in-32 訊號。
QByteArray constantSignal(double value) {
    QByteArray data(kFrames * kFormat.bytesPerFrame(), '\0');
    const auto sample = static_cast<qint32>(value * 2147483648.0);
    for (qsizetype i = 0; i < data.size(); i += 4) {
        std::memcpy(data.data() + i, &sample, 4);
    }
    return data;
}

double firstSample(const QByteArray& data, qint64 frame) {
    qint32 value = 0;
    std::memcpy(&value, data.constData() + frame * kFormat.bytesPerFrame(), 4);
    return value / 2147483648.0;
}

/// 輸出端會改變訊號的後端：可設成共享模式（signalChange）與不收浮點（回報整數格式）。
class PathBackend final : public auralis::IOutputBackend, public auralis::DeviceCapsSource {
public:
    PathBackend(QString change, bool integerOnly)
        : m_change(std::move(change)), m_integerOnly(integerOnly), m_capture(fastCapture()) {}

    QString name() const override { return QStringLiteral("輸出端測試"); }
    auralis::Result<AudioFormat> open(const AudioFormat& requested) override {
        auto opened = m_capture.open(requested);
        if (opened && m_integerOnly && requested.isFloat) {
            AudioFormat device = requested;
            device.isFloat = false;
            return device;
        }
        return opened;
    }
    auralis::Result<bool> start(auralis::IRenderSource& source) override {
        return m_capture.start(source);
    }
    void stop() noexcept override { m_capture.stop(); }
    void close() noexcept override { m_capture.close(); }
    auralis::OutputErrorKind lastErrorKind() const noexcept override {
        return auralis::OutputErrorKind::Other;
    }
    std::optional<auralis::OutputError> playbackError() const override { return std::nullopt; }
    QString signalChange() const override { return m_change; }
    DeviceCaps deviceCaps(quint16 channels) override {
        (void)channels;
        DeviceCaps caps;
        caps.rates = {44100, 88200, 176400, 352800, 705600};
        caps.maxBits = 32;
        return caps;
    }

private:
    QString m_change;
    bool m_integerOnly;
    CaptureBackend m_capture;
};

} // namespace

TEST_CASE("AC-21-7：處理器反向註冊仍依排序權重由小到大串接") {
    ProcessorChainImpl chain;
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("300")), 300);
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("200")), 200);
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("100")), 100);
    CHECK(createdOrder(chain) ==
          QStringList{QStringLiteral("100"), QStringLiteral("200"), QStringLiteral("300")});
}

TEST_CASE("AC-21-7：同權重的處理器照註冊順序；不帶權重的排在已定權重之後") {
    ProcessorChainImpl chain;
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("預設")));
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("200-甲")), 200);
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("100")), 100);
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("200-乙")), 200);
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("預設-後")),
              ProcessorChain::kDefaultOrder);
    chain.add(nullptr, 50); // 空的工廠照舊略過
    CHECK(createdOrder(chain) == QStringList{QStringLiteral("100"), QStringLiteral("200-甲"),
                                             QStringLiteral("200-乙"), QStringLiteral("預設"),
                                             QStringLiteral("預設-後")});
}

TEST_CASE("AC-21-7：經播放引擎時先處理權重小的（先加偏移、再乘增益）") {
    ProcessorChainImpl chain;
    // 先註冊權重大的：照註冊順序會先乘再加，結果是 0.375；照權重是 (0.25+0.25)×0.5＝0.25
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("乘"), 0.0, 0.5), 200);
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("加"), 0.25, 1.0), 100);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    auto status =
        engine.play(std::make_unique<MemorySource>(kFormat, constantSignal(0.25)), capture);
    REQUIRE(status.hasValue());
    CHECK(status.value().reasons == QStringList{QStringLiteral("加"), QStringLiteral("乘")});
    REQUIRE(waitFinished(engine));
    const QByteArray data = capture.captured();
    REQUIRE(data.size() >= kFrames * kFormat.bytesPerFrame());
    // 抖動只有最低位元
    CHECK(firstSample(data, 100) == Catch::Approx(0.25).margin(1e-4));
    CHECK(firstSample(data, kFrames - 100) == Catch::Approx(0.25).margin(1e-4));
}

TEST_CASE("AC-21-7：播放中新加的處理器從下一首起作用，排在權重對應的位置") {
    ProcessorChainImpl chain;
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("乘"), 0.0, 0.5), 200);
    PlaybackEngine engine(chain);
    CaptureBackend first(fastCapture());
    auto status = engine.play(std::make_unique<MemorySource>(kFormat, constantSignal(0.25)), first);
    REQUIRE(status.hasValue());
    // 這一首已經建好處理器：新加的不影響它
    chain.add(std::make_shared<TaggedFactory>(QStringLiteral("加"), 0.25, 1.0), 100);
    REQUIRE(waitFinished(engine));
    CHECK(firstSample(first.captured(), 100) == Catch::Approx(0.125).margin(1e-4));

    CaptureBackend second(fastCapture());
    status = engine.play(std::make_unique<MemorySource>(kFormat, constantSignal(0.25)), second);
    REQUIRE(status.hasValue());
    CHECK(status.value().reasons == QStringList{QStringLiteral("加"), QStringLiteral("乘")});
    REQUIRE(waitFinished(engine));
    CHECK(firstSample(second.captured(), 100) == Catch::Approx(0.25).margin(1e-4));
}

TEST_CASE("AC-02-3（T-194）：等化器＋升頻＋音量＋浮點轉整數＋共享模式，輸出端的原因排最後") {
    const QByteArray pcm = makeNoise(cd(), 4410, 11);
    ProcessorChainImpl chain;
    chain.add(std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 1.0), 200);
    auto converter = std::make_shared<FakeRateConverter>(0, 705600);
    converter->floatOutput = true;
    chain.setRateConverter(converter);
    PlaybackEngine engine(chain);
    engine.setVolume(85);
    PathBackend backend(QStringLiteral("共享模式"), true);
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), backend);
    REQUIRE(status.hasValue());
    const auto& s = status.value();
    CHECK_FALSE(s.bitPerfect);
    CHECK(s.reasons ==
          QStringList{QStringLiteral("等化器"), QStringLiteral("升頻 44.1 → 705.6 kHz"),
                      QStringLiteral("音量 85%"), QStringLiteral("浮點轉成 32 bit 整數"),
                      QStringLiteral("共享模式")});
    // 服務層暫停中改音量時照這個位置換掉或插入
    CHECK(s.volumeAt == 2);
    REQUIRE(waitFinished(engine));
}

TEST_CASE("AC-02-3（T-194）：音量 100% 時沒有音量那一項，插入位置仍在輸出端原因之前") {
    const QByteArray pcm = makeNoise(cd(), 4410, 12);
    ProcessorChainImpl chain;
    chain.add(std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 1.0), 200);
    PlaybackEngine engine(chain);
    PathBackend backend(QStringLiteral("共享模式"), false);
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), backend);
    REQUIRE(status.hasValue());
    CHECK(status.value().reasons ==
          QStringList{QStringLiteral("等化器"), QStringLiteral("共享模式")});
    CHECK(status.value().volumeAt == 1);
    engine.setVolume(70);
    const auto changed = engine.status();
    CHECK(changed.reasons == QStringList{QStringLiteral("等化器"), QStringLiteral("音量 70%"),
                                         QStringLiteral("共享模式")});
    CHECK(changed.volumeAt == 1);
    REQUIRE(waitFinished(engine));
}

TEST_CASE("AC-02-3（T-194）：DSD 轉 PCM 在處理器之前發生，排第一個；共享模式仍在最後") {
    const AudioFormat dsd = dsdOutputFormat(2822400);
    const QByteArray data(4410 * dsd.bytesPerFrame(), '\x55');
    ProcessorChainImpl chain;
    chain.add(std::make_shared<RecordingProcessorFactory>(QStringLiteral("等化器"), 1.0), 200);
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<ToPcmDsdSink>());
    engine.setVolume(50);
    PathBackend backend(QStringLiteral("共享模式"), false);
    auto status = engine.play(std::make_unique<MemorySource>(dsd, data), backend);
    REQUIRE(status.hasValue());
    CHECK(status.value().reasons ==
          QStringList{QStringLiteral("DSD 轉 PCM"), QStringLiteral("等化器"),
                      QStringLiteral("音量 50%"), QStringLiteral("共享模式")});
    CHECK(status.value().volumeAt == 2);
    REQUIRE(waitFinished(engine));
}
