// 等化器處理器（AC-21-2、AC-21-6、AC-21-7）與模組的停用：經播放引擎的逐位元比對、
// 「平坦」也算作用中、換組不跳變、處理順序、modules/DSP/enabled=false。
#include "dsp_test_helpers.h"
#include "engine_helpers.h"

#include "audio/processor_chain_impl.h"
#include "modules/module_manager.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QSettings>
#include <QTemporaryDir>

#include <cmath>
#include <cstring>
#include <random>

using auralis::AudioFormat;
using auralis::core::CaptureBackend;
using auralis::core::CoreServices;
using auralis::core::ModuleManager;
using auralis::core::ModuleStatus;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using namespace auralis::test;
using namespace auralis::test::dsp;

namespace {

const AudioFormat kPcm24{44100, 24, 32, 2, false, 0};

/// 隨機的 24-in-32 樣本（左對齊，低 8 位元是 0）。
QByteArray randomPcm24(qint64 frames, unsigned seed) {
    std::mt19937 random(seed);
    std::uniform_int_distribution<qint32> dist(-(1 << 23), (1 << 23) - 1);
    QByteArray data(frames * kPcm24.bytesPerFrame(), '\0');
    for (qsizetype i = 0; i < data.size(); i += 4) {
        const qint32 sample = dist(random) * 256;
        std::memcpy(data.data() + i, &sample, 4);
    }
    return data;
}

/// 相鄰樣本差的最大值（第 channel 聲道）。
double maxStep(const std::vector<double>& samples, int channels, int channel = 0) {
    double worst = 0.0;
    for (std::size_t i = channels + channel; i < samples.size(); i += channels) {
        worst = std::max(worst, std::abs(samples[i] - samples[i - channels]));
    }
    return worst;
}

/// 二階差分 |x[n] − 2x[n−1] + x[n−2]| 的最大值（第 channel 聲道、[from, to) 樣本框）：
/// 平滑的低頻正弦很小，訊號裡的階梯或折角會讓它跳高。
double maxBend(const std::vector<double>& samples, int channels, int channel, qint64 from,
               qint64 to) {
    double worst = 0.0;
    for (qint64 i = std::max<qint64>(from, 2); i < to; ++i) {
        const double a = samples[static_cast<std::size_t>(i * channels + channel)];
        const double b = samples[static_cast<std::size_t>((i - 1) * channels + channel)];
        const double c = samples[static_cast<std::size_t>((i - 2) * channels + channel)];
        worst = std::max(worst, std::abs(a - 2.0 * b + c));
    }
    return worst;
}

/// 權重 100 的假處理器（代替 ReplayGain）。
class MarkerProcessor final : public auralis::IProcessor {
public:
    void prepare(const AudioFormat&) override {}
    bool isActive() const noexcept override { return false; }
    QString reason() const override { return QStringLiteral("假的 ReplayGain"); }
    void process(double*, qint64, int) noexcept override {}
};

class MarkerFactory final : public auralis::IProcessorFactory {
public:
    QString name() const override { return QStringLiteral("假的 ReplayGain"); }
    std::unique_ptr<auralis::IProcessor> create() override {
        return std::make_unique<MarkerProcessor>();
    }
};

ModuleStatus::State dspState(const ModuleManager& manager) {
    for (const ModuleStatus& status : manager.statuses()) {
        if (status.code == QLatin1String("DSP")) {
            return status.state;
        }
    }
    return ModuleStatus::State::Failed;
}

} // namespace

TEST_CASE("AC-21-2：等化器關閉時經播放引擎送到裝置的樣本和來源逐位元相同") {
    auto shared = std::make_shared<EqShared>();
    shared->publish(oneBand(EqFilterType::Peak, 1000.0, 12.0)); // 值不是平坦，但開關關著
    shared->setEnabled(false);
    ProcessorChainImpl chain;
    chain.add(std::make_shared<EqProcessorFactory>(shared), kEqualizerOrder);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    const QByteArray data = randomPcm24(22050, 7);
    const auto started = engine.play(std::make_unique<MemorySource>(kPcm24, data), capture);
    REQUIRE(started.hasValue());
    CHECK(started.value().bitPerfect);
    REQUIRE(waitFinished(engine, 30000));
    const auto sessions = capture.sessions();
    REQUIRE(sessions.size() == 1);
    CHECK(startsWithThenSilence(sessions[0].data, data));
}

TEST_CASE("AC-21-2：開啟「平坦」時處理器作用中、原因是「等化器」，輸出狀態非位元完美") {
    auto shared = std::make_shared<EqShared>(); // 建立時就是「平坦」
    shared->setEnabled(true);
    EqProcessor processor(shared);
    processor.prepare(floatFormat(44100));
    CHECK(processor.isActive());
    CHECK(processor.reason() == QStringLiteral("等化器"));

    ProcessorChainImpl chain;
    chain.add(std::make_shared<EqProcessorFactory>(shared), kEqualizerOrder);
    PlaybackEngine engine(chain);
    CaptureBackend capture(fastCapture());
    const auto started =
        engine.play(std::make_unique<MemorySource>(kPcm24, randomPcm24(4410, 3)), capture);
    REQUIRE(started.hasValue());
    CHECK_FALSE(started.value().bitPerfect);
    CHECK(started.value().reasons.contains(QStringLiteral("等化器")));
    engine.stop();
}

TEST_CASE("AC-21-6：播放中換參數，下一個區塊就開始過渡，輸出沒有跳變，淡化完是新參數的增益") {
    const quint32 rate = 48000;
    const double amplitude = 0.2;
    EqRig rig(oneBand(EqFilterType::Peak, 100.0, 0.0, 1.0), true, rate);
    auto samples = sine(100.0, rate, rate, 2, amplitude); // 1 秒
    const qint64 block = 480;
    const qint64 changeAt = rate / 2; // 0.5 秒時換成 +12 dB
    for (qint64 start = 0; start < rate; start += block) {
        if (start == changeAt) {
            rig.shared->publish(oneBand(EqFilterType::Peak, 100.0, 12.0, 1.0));
        }
        REQUIRE(rig.processor->isActive());
        rig.processor->process(samples.data() + start * 2, block, 2);
    }
    // 換組前的增益是 0 dB、淡化 20 毫秒後是 +12 dB
    const auto window = [&](qint64 from, qint64 to) {
        std::vector<double> part(samples.begin() + from * 2, samples.begin() + to * 2);
        return toDb(rms(part, 2, 0) / (amplitude / std::sqrt(2.0)));
    };
    CHECK(rig.processor->fadeFrames() == 960);
    CHECK(window(changeAt - 4800, changeAt) == Catch::Approx(0.0).margin(0.05));
    CHECK(window(changeAt + 9600, rate) == Catch::Approx(12.0).margin(0.1));
    // 100 Hz、最大 +12 dB 的正弦，相鄰樣本差最大約 2π·100/48000·0.2·4 ≈ 0.0105；門檻取它的 1.5 倍
    const double limit = 1.5 * 2.0 * std::numbers::pi * 100.0 / rate * amplitude * 4.0;
    CHECK(maxStep(samples, 2, 0) < limit);
    CHECK(maxStep(samples, 2, 1) < limit);
}

TEST_CASE("AC-21-6：高 Q 的段換到別的頻率時不爆音（換組處的折角不比換組前大）") {
    // 200 Hz 正弦經過 200 Hz、+15 dB、Q 8 的峰值，換成 3 kHz、0 dB：直接換係數時濾波器的
    // 內部能量一下子對不上，換組處二階差分約是換組前的 12 倍（實測 0.0094 對 0.00077）；
    // 交叉淡化時和換組前差不多（實測 0.00089），門檻取換組前的 2 倍
    const quint32 rate = 48000;
    const qint64 block = 480;
    const qint64 changeAt = rate / 2;
    EqRig rig(oneBand(EqFilterType::Peak, 200.0, 15.0, 8.0), true, rate);
    auto samples = sine(200.0, rate, rate, 2, 0.2);
    for (qint64 start = 0; start < rate; start += block) {
        if (start == changeAt) {
            rig.shared->publish(oneBand(EqFilterType::Peak, 3000.0, 0.0, 8.0));
        }
        rig.processor->process(samples.data() + start * 2, block, 2);
    }
    const double before = maxBend(samples, 2, 0, changeAt - 4000, changeAt - 10);
    for (int ch = 0; ch < 2; ++ch) {
        CHECK(maxBend(samples, 2, ch, changeAt - 10, changeAt + 2000) < 2.0 * before);
    }
}

TEST_CASE("AC-21-2、AC-21-6：播放中關閉等化器，淡出後不再作用，再開啟時淡入、不跳變") {
    const quint32 rate = 48000;
    const double amplitude = 0.2;
    const qint64 block = 480;
    EqRig rig(oneBand(EqFilterType::Peak, 100.0, 9.0, 1.0), true, rate);
    // 一段連續的訊號；開關切換的位置都不在零交越（100 Hz 一個週期 480 框，切在 1/4 週期處）
    auto samples = sine(100.0, rate, 24000, 2, amplitude);
    const auto runRange = [&](qint64 from, qint64 to) {
        for (qint64 start = from; start < to; start += block) {
            if (rig.processor->isActive()) {
                rig.processor->process(samples.data() + start * 2, std::min(block, to - start), 2);
            }
        }
    };
    runRange(0, 4920);
    rig.shared->setEnabled(false);
    REQUIRE(rig.processor->isActive()); // 還在淡出
    runRange(4920, 9840);
    CHECK_FALSE(rig.processor->isActive());
    // 關閉後引擎不再呼叫 process()（這段原樣通過）；再開啟時從直通淡入
    runRange(9840, 14760);
    rig.shared->setEnabled(true);
    CHECK(rig.processor->isActive());
    runRange(14760, 24000);
    // +9 dB 的 100 Hz 正弦，相鄰樣本差最大約 2π·100/48000·0.2·2.82；直接切換會在切換處跳
    // 約 0.2·1.8 ≈ 0.36，門檻取最大斜率的 1.5 倍
    const double limit = 1.5 * 2.0 * std::numbers::pi * 100.0 / rate * amplitude * 2.82;
    CHECK(maxStep(samples, 2, 0) < limit);
    CHECK(maxStep(samples, 2, 1) < limit);
}

TEST_CASE("錯誤邊界：取樣率是 0 的格式（DSD 位元流不會進來，但格式不合理時）不作用、不改訊號") {
    auto shared = std::make_shared<EqShared>();
    shared->publish(oneBand(EqFilterType::Peak, 1000.0, 12.0));
    shared->setEnabled(true);
    EqProcessor processor(shared);
    processor.prepare(AudioFormat{0, 1, 32, 2, false, 2822400});
    CHECK_FALSE(processor.isActive());
    std::vector<double> samples{0.5, -0.5, 0.25, -0.25};
    processor.process(samples.data(), 2, 2);
    CHECK(samples == std::vector<double>{0.5, -0.5, 0.25, -0.25});
}

TEST_CASE("AC-21-6：準備時共用設定正在寫入，先直通；寫完後同一個實例不用重新準備就淡入新參數") {
    const quint32 rate = 48000;
    const double amplitude = 0.2;
    const qint64 block = 480;
    auto shared = std::make_shared<EqShared>();
    shared->setEnabled(true);
    EqProcessor processor(shared);
    auto samples = sine(100.0, rate, rate / 2, 2, amplitude);
    // 寫到一半時準備（重試全部碰到寫入中），並送一個區塊：這時還讀不到設定，原樣通過
    shared->setMidWriteHookForTest([&] {
        processor.prepare(floatFormat(rate));
        std::vector<double> part(samples.begin(), samples.begin() + block * 2);
        const std::vector<double> original = part;
        if (processor.isActive()) {
            processor.process(part.data(), block, 2);
        }
        CHECK(part == original);
    });
    shared->publish(oneBand(EqFilterType::Peak, 100.0, 12.0, 1.0));
    shared->setMidWriteHookForTest({});
    REQUIRE(processor.isActive());
    for (qint64 start = 0; start < rate / 2; start += block) {
        if (processor.isActive()) {
            processor.process(samples.data() + start * 2, block, 2);
        }
    }
    std::vector<double> tail(samples.end() - 9600 * 2, samples.end());
    CHECK(toDb(rms(tail, 2, 0) / (amplitude / std::sqrt(2.0))) == Catch::Approx(12.0).margin(0.1));
    // 從直通交叉淡化進來，不跳變（門檻同換參數的測試）
    const double limit = 1.5 * 2.0 * std::numbers::pi * 100.0 / rate * amplitude * 4.0;
    CHECK(maxStep(samples, 2, 0) < limit);
}

TEST_CASE("AC-21-7：等化器模組註冊在權重 200，排在權重 100 的處理器之後（不論誰先註冊）") {
    QTemporaryDir dir(QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/dsp-order-XXXXXX"));
    REQUIRE(dir.isValid());
    CoreServices services;
    ModuleManager manager(services, dir.filePath(QStringLiteral("settings.ini")));
    manager.startAll(); // 等化器先註冊
    REQUIRE(dspState(manager) == ModuleStatus::State::Started);
    services.processors.add(std::make_shared<MarkerFactory>(), 100); // 之後才註冊 ReplayGain
    const auto processors = services.processors.createAll();
    REQUIRE(processors.size() == 2);
    CHECK(dynamic_cast<MarkerProcessor*>(processors[0].get()) != nullptr);
    CHECK(dynamic_cast<EqProcessor*>(processors[1].get()) != nullptr);
    manager.stopAll();
}

TEST_CASE("停用：modules/DSP/enabled=false 時模組不啟動、不註冊處理器，播放照常位元完美") {
    QTemporaryDir dir(QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/dsp-off-XXXXXX"));
    REQUIRE(dir.isValid());
    const QString ini = dir.filePath(QStringLiteral("settings.ini"));
    {
        QSettings settings(ini, QSettings::IniFormat);
        settings.setValue(QStringLiteral("modules/DSP/enabled"), false);
        settings.setValue(QStringLiteral("DSP/eqEnabled"), true); // 開關開著也不作用
    }
    CoreServices services;
    ModuleManager manager(services, ini);
    REQUIRE_NOTHROW(manager.startAll());
    CHECK(dspState(manager) == ModuleStatus::State::Disabled);
    CHECK(services.processors.createAll().empty());
    PlaybackEngine engine(services.processors);
    CaptureBackend capture(fastCapture());
    const auto started =
        engine.play(std::make_unique<MemorySource>(kPcm24, randomPcm24(4410, 5)), capture);
    REQUIRE(started.hasValue());
    CHECK(started.value().bitPerfect);
    engine.stop();
}
