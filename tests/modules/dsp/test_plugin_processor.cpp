// 外掛處理器（T-180，US-25、AC-20-7、AC-25-4）：哪些外掛算、欄位不足拒用、依名稱排序註冊在等化器之後、
// 開關與位元完美、處理結果、回錯或建立失敗時只關自己＋通知列、重新勾選再試。
#include "eq_processor.h"
#include "fake_playback_service.h"
#include "plugin_processor.h"
#include "plugin_processor_controller.h"
#include "plugin_processor_test_helpers.h"
#include "preset_test_helpers.h"
#include "upsample_test_helpers.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using auralis::AudioFormat;
using auralis::Notifier;
using auralis::test::FakePlaybackService;
using namespace auralis::test::dsp;
using namespace auralis::mod::dsp;

namespace {

AudioFormat pcm(quint32 rate = 48000) {
    return AudioFormat{rate, 24, 32, 2, false, 0};
}

std::vector<double> ramp(int frames, int channels = 2) {
    std::vector<double> samples(static_cast<std::size_t>(frames * channels));
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = (static_cast<double>(i % 97) - 48.0) / 64.0 + 1e-9 * static_cast<double>(i);
    }
    return samples;
}

/// 一次「程式啟動」：設定、播放、處理器鏈、通知列與外掛處理器的單例。
struct ProcessorSession {
    std::unique_ptr<auralis::core::ModuleSettingsImpl> settings;
    FakePlaybackService playback;
    RecordingProcessorChain chain;
    FakeNotifier notifier;
    std::unique_ptr<PluginProcessorController> controller;

    ProcessorSession(const PresetEnv& env, QList<ProcessorPlugin> plugins)
        : settings(env.settings()) {
        controller = std::make_unique<PluginProcessorController>(*settings, playback, chain,
                                                                 std::move(plugins), &notifier);
    }

    /// 第 i 個註冊的工廠建立一個處理器、以 format 準備好（引擎每首曲目做的事）。
    std::unique_ptr<auralis::IProcessor> track(std::size_t i, const AudioFormat& format = pcm()) {
        auto processor = chain.added.at(i).factory->create();
        processor->prepare(format);
        return processor;
    }
};

} // namespace

TEST_CASE("AC-25-1：只接手有固定框數處理表的 dsp 外掛，依名稱排序；只有升頻的不算") {
    fakeProcessor().reset();
    FakeDspPlugins registry;
    registry.addDsp(QStringLiteral("AuralisUpsampler"), QStringLiteral("升頻（libsoxr）"), nullptr,
                    fakeUpsamplerApi(), false);
    registry.addDsp(QStringLiteral("ZGain"), QStringLiteral("B 增益"), fakeProcessorApi());
    registry.addDsp(QStringLiteral("AGain"), QStringLiteral("C 增益"), fakeProcessorApi());
    registry.addDsp(QStringLiteral("MGain"), QStringLiteral("A 增益"), fakeProcessorApi(), nullptr,
                    false);

    const auto plugins = processorPlugins(registry);
    REQUIRE(plugins.size() == 3);
    CHECK(plugins[0].id == QStringLiteral("MGain"));
    CHECK(plugins[1].id == QStringLiteral("ZGain"));
    CHECK(plugins[2].id == QStringLiteral("AGain"));
    // 官方的處理器也照同一套接（不排除），第三方旗標照 LoadedPlugin
    CHECK_FALSE(plugins[0].thirdParty);
    CHECK(plugins[1].thirdParty);
    CHECK(plugins[1].version == QStringLiteral("0.1.0"));
}

TEST_CASE("AC-25-4：處理表欄位不足或少了函式時整個不用") {
    FakeDspPlugins registry;
    registry.addDsp(QStringLiteral("Short"), QStringLiteral("太小的表"), shortProcessorApi());
    registry.addDsp(QStringLiteral("NoProcess"), QStringLiteral("少 process"), missingProcessApi());
    registry.addDsp(QStringLiteral("Good"), QStringLiteral("好的"), fakeProcessorApi());
    const auto plugins = processorPlugins(registry);
    REQUIRE(plugins.size() == 1);
    CHECK(plugins[0].id == QStringLiteral("Good"));
    CHECK_FALSE(usableProcessorApi(nullptr));
}

TEST_CASE("AC-25-1：外掛處理器依名稱順序以權重 300 註冊（等化器 200 之後）") {
    PresetEnv env;
    ProcessorSession s(env, {gainPlugin(QStringLiteral("A"), QStringLiteral("甲")),
                             gainPlugin(QStringLiteral("B"), QStringLiteral("乙"))});
    REQUIRE(s.chain.added.size() == 2);
    CHECK(s.chain.added[0].order == kPluginProcessorOrder);
    CHECK(s.chain.added[1].order == kPluginProcessorOrder);
    CHECK(kPluginProcessorOrder > kEqualizerOrder);
    CHECK(s.chain.added[0].factory->name() == QStringLiteral("甲"));
    CHECK(s.chain.added[1].factory->name() == QStringLiteral("乙"));
}

TEST_CASE("AC-25-1：預設關閉，處理器不作用、交來的樣本逐位元不變（位元完美）") {
    fakeProcessor().reset();
    PresetEnv env;
    ProcessorSession s(env, {gainPlugin()});
    CHECK_FALSE(s.controller->rows()[0].toMap()[QStringLiteral("enabled")].toBool());
    auto processor = s.track(0);
    CHECK(fakeProcessor().creates == 1);
    CHECK(fakeProcessor().lastRate == 48000);
    CHECK(fakeProcessor().lastChannels == 2);
    CHECK_FALSE(processor->isActive());
    auto samples = ramp(256);
    const auto before = samples;
    processor->process(samples.data(), 256, 2);
    CHECK(samples == before);
    CHECK(fakeProcessor().processes == 0);
}

TEST_CASE("AC-25-1：打開後立即作用、訊號路徑寫外掛名稱、寫進設定並請引擎重做") {
    fakeProcessor().reset();
    PresetEnv env;
    ProcessorSession s(env, {gainPlugin()});
    auto processor = s.track(0);
    s.controller->setEnabled(0, true);
    CHECK(s.chain.redoRequests == 1);
    CHECK(processor->isActive());
    CHECK(processor->reason() == QStringLiteral("範例增益"));
    auto samples = ramp(128);
    const auto before = samples;
    processor->process(samples.data(), 128, 2);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        CHECK(samples[i] == before[i] * 0.5);
    }
    // 剛打開時先清外掛的濾波狀態，之後連續的區塊不再清
    CHECK(fakeProcessor().resets == 1);
    processor->process(samples.data(), 128, 2);
    CHECK(fakeProcessor().resets == 1);
    CHECK(s.settings->value(pluginProcessorEnabledKey(QStringLiteral("ExampleGain"))).toBool());

    // 下一次啟動照設定打開；關掉時回到位元完美
    ProcessorSession next(env, {gainPlugin()});
    CHECK(next.controller->rows()[0].toMap()[QStringLiteral("enabled")].toBool());
    auto again = next.track(0);
    CHECK(again->isActive());
    next.controller->setEnabled(0, false);
    CHECK_FALSE(again->isActive());
    auto untouched = ramp(64);
    const auto copy = untouched;
    again->process(untouched.data(), 64, 2);
    CHECK(untouched == copy);
}

TEST_CASE("AC-20-7、AC-25-4：處理時回錯只關掉這一個，取消勾選、通知列，其他外掛照常") {
    fakeProcessor().reset();
    PresetEnv env;
    ProcessorSession s(env, {gainPlugin(QStringLiteral("A"), QStringLiteral("甲")),
                             gainPlugin(QStringLiteral("B"), QStringLiteral("乙"))});
    s.controller->setEnabled(0, true);
    s.controller->setEnabled(1, true);
    auto first = s.track(0);
    auto second = s.track(1);

    fakeProcessor().failProcess = true;
    auto samples = ramp(64);
    first->process(samples.data(), 64, 2);
    fakeProcessor().failProcess = false;
    // 解碼執行緒那邊：之後的樣本直通
    CHECK_FALSE(first->isActive());
    auto after = ramp(64);
    const auto copy = after;
    first->process(after.data(), 64, 2);
    CHECK(after == copy);
    CHECK(s.notifier.count == 0); // 通知由 UI 執行緒發

    // UI 執行緒在播放位置更新時看到旗標
    s.playback.seek(1000);
    CHECK(s.notifier.count == 1);
    CHECK(s.notifier.lastText ==
          QStringLiteral("外掛處理器「甲」發生錯誤，已關閉；其他處理照常。"));
    CHECK(s.notifier.lastKind == Notifier::Kind::Error);
    CHECK_FALSE(s.controller->rows()[0].toMap()[QStringLiteral("enabled")].toBool());
    CHECK_FALSE(s.settings->value(pluginProcessorEnabledKey(QStringLiteral("A"))).toBool());
    // 同一個錯誤不重發
    s.controller->checkFailures();
    CHECK(s.notifier.count == 1);

    // 另一個外掛照常
    CHECK(second->isActive());
    auto other = ramp(32);
    const auto otherBefore = other;
    second->process(other.data(), 32, 2);
    CHECK(other[1] == otherBefore[1] * 0.5);
    CHECK(s.controller->rows()[1].toMap()[QStringLiteral("enabled")].toBool());

    // 原因（lastError）在非即時的解構時讀、帶物件，不以 NULL 問
    first.reset();
    CHECK(fakeProcessor().lastErrorCalls == 1);
    CHECK(fakeProcessor().lastErrorNullCalls == 0);
}

TEST_CASE("AC-25-4：開著時建立失敗也只關掉自己；關著時建立失敗不算錯") {
    fakeProcessor().reset();
    PresetEnv env;
    ProcessorSession s(env, {gainPlugin()});
    fakeProcessor().failCreate = true;
    auto off = s.track(0);
    CHECK_FALSE(off->isActive());
    s.controller->checkFailures();
    CHECK(s.notifier.count == 0);

    s.controller->setEnabled(0, true);
    auto on = s.track(0);
    CHECK_FALSE(on->isActive());
    s.controller->checkFailures();
    CHECK(s.notifier.count == 1);
    CHECK(s.notifier.lastText ==
          QStringLiteral("外掛處理器「範例增益」發生錯誤，已關閉；其他處理照常。"));
    CHECK_FALSE(s.controller->rows()[0].toMap()[QStringLiteral("enabled")].toBool());
    CHECK(fakeProcessor().lastErrorNullCalls == 0);
}

TEST_CASE("AC-25-4：出錯後重新勾選就再試（錯誤清掉，下一首重新建立）") {
    fakeProcessor().reset();
    PresetEnv env;
    ProcessorSession s(env, {gainPlugin()});
    s.controller->setEnabled(0, true);
    auto processor = s.track(0);
    fakeProcessor().failProcess = true;
    auto samples = ramp(16);
    processor->process(samples.data(), 16, 2);
    fakeProcessor().failProcess = false;
    s.controller->checkFailures();
    REQUIRE_FALSE(s.controller->rows()[0].toMap()[QStringLiteral("enabled")].toBool());

    // 還沒重新勾選：下一首不建立外掛物件
    const int creates = fakeProcessor().creates;
    auto skipped = s.track(0);
    CHECK(fakeProcessor().creates == creates);
    CHECK_FALSE(skipped->isActive());

    s.controller->setEnabled(0, true);
    auto retried = s.track(0);
    CHECK(fakeProcessor().creates == creates + 1);
    CHECK(retried->isActive());
}

TEST_CASE("聲道數和準備時不同的區塊直通（不交給外掛）") {
    fakeProcessor().reset();
    PresetEnv env;
    ProcessorSession s(env, {gainPlugin()});
    s.controller->setEnabled(0, true);
    auto processor = s.track(0);
    auto mono = ramp(32, 1);
    const auto copy = mono;
    processor->process(mono.data(), 32, 1);
    CHECK(mono == copy);
    CHECK(fakeProcessor().processes == 0);
}
