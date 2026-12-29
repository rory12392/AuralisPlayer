// 升頻接手（T-134，US-20、AC-22-1、AC-21-6）：外掛包裝（上限由主程式濾、轉呼叫、建立失敗的原因）、
// 開關、上限、擇一、上次選的沒載入、外掛不可用、出錯時取消勾選與通知列、狀態行、等化器的重做請求。
#include "equalizer_controller.h"
#include "fake_playback_service.h"
#include "plugin_rate_converter.h"
#include "preset_test_helpers.h"
#include "upsample_controller.h"
#include "upsample_test_helpers.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

using auralis::AudioFormat;
using auralis::DeviceCaps;
using auralis::RateConversionStatus;
using auralis::test::FakePlaybackService;
using namespace auralis::test::dsp;
using namespace auralis::mod::dsp;

namespace {

const QList<quint32> kAllRates{44100,  48000,  88200,  96000,  176400,
                               192000, 352800, 384000, 705600, 768000};

AudioFormat pcm(quint32 rate) {
    return AudioFormat{rate, 24, 32, 2, false, 0};
}

/// 一次「程式啟動」：設定、播放、處理器鏈與升頻的單例。
struct UpsampleSession {
    std::unique_ptr<auralis::core::ModuleSettingsImpl> settings;
    FakePlaybackService playback;
    FakeProcessorChain chain;
    FakeNotifier notifier;
    FakeNavigator navigator;
    std::unique_ptr<UpsampleController> up;

    UpsampleSession(const PresetEnv& env, QList<UpsamplePlugin> plugins)
        : settings(env.settings()) {
        up = std::make_unique<UpsampleController>(*settings, playback, chain, std::move(plugins),
                                                  nullptr, &notifier, &navigator);
    }

    std::shared_ptr<PluginRateConverter> converter() const {
        return std::dynamic_pointer_cast<PluginRateConverter>(chain.current);
    }
};

RateConversionStatus conversion(RateConversionStatus::State state, quint32 source, quint32 output,
                                QList<quint32> rates = {}) {
    RateConversionStatus status;
    status.state = state;
    status.sourceRate = source;
    status.outputRate = output;
    status.deviceRates = std::move(rates);
    return status;
}

} // namespace

TEST_CASE("AC-20-1：包裝器呼叫外掛前把高於上限的裝置取樣率濾掉（預設上限 384 kHz）") {
    fakeUpsampler().reset();
    PluginRateConverter wrapper(fakeUpsamplerApi(), QStringLiteral("假"), 384000);
    const auto out = wrapper.outputFormat(pcm(44100), DeviceCaps{kAllRates, 32});
    REQUIRE(out.has_value());
    CHECK(out->rate == 352800);
    CHECK(out->channels == 2);
    CHECK(std::all_of(fakeUpsampler().lastRates.begin(), fakeUpsampler().lastRates.end(),
                      [](uint32_t r) { return r <= 384000; }));
    CHECK(fakeUpsampler().lastRates.size() == 8);
    // 48 kHz 族到 384 kHz；上限 768 kHz 時到 705.6 kHz
    CHECK(wrapper.outputFormat(pcm(48000), DeviceCaps{kAllRates, 32})->rate == 384000);
    PluginRateConverter high(fakeUpsamplerApi(), QStringLiteral("假"), 768000);
    CHECK(high.outputFormat(pcm(44100), DeviceCaps{kAllRates, 32})->rate == 705600);
    PluginRateConverter low(fakeUpsamplerApi(), QStringLiteral("假"), 192000);
    CHECK(low.outputFormat(pcm(44100), DeviceCaps{kAllRates, 32})->rate == 176400);
}

TEST_CASE("AC-20-1：上限高於裝置能力時用裝置的最高同族取樣率；不高於來源時不轉換") {
    fakeUpsampler().reset();
    PluginRateConverter wrapper(fakeUpsamplerApi(), QStringLiteral("假"), 768000);
    const QList<quint32> upTo384{44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000};
    CHECK(wrapper.outputFormat(pcm(44100), DeviceCaps{upTo384, 32})->rate == 352800);
    PluginRateConverter capped(fakeUpsamplerApi(), QStringLiteral("假"), 384000);
    CHECK_FALSE(capped.outputFormat(pcm(384000), DeviceCaps{kAllRates, 32}).has_value());
    CHECK_FALSE(capped.outputFormat(pcm(44100), DeviceCaps{}).has_value());
}

TEST_CASE("AC-28-4：包裝器把裝置的 DSD 速率交給外掛；上限取樣率只濾 PCM 速率") {
    fakeUpsampler().reset();
    const QList<quint32> dsd{2822400, 5644800, 11289600};
    PluginRateConverter low(fakeUpsamplerApi(), QStringLiteral("假"), 192000);
    low.outputFormat(pcm(44100), DeviceCaps{kAllRates, 32, dsd});
    // 新版的結構（有 dsdRates）：外掛用 AURALIS_HAS_FIELD 讀得到
    CHECK(fakeUpsampler().lastCapsSize == sizeof(AuralisDeviceCaps));
    CHECK(fakeUpsampler().lastRates.size() == 6);
    CHECK(fakeUpsampler().lastDsdRates == std::vector<uint32_t>{2822400, 5644800, 11289600});
    // 不知道或「轉 PCM」時是空的
    low.outputFormat(pcm(44100), DeviceCaps{kAllRates, 32, {}});
    CHECK(fakeUpsampler().lastDsdRates.empty());
}

TEST_CASE("AC-28-4：DSD 速率到 DSD256；DSD512 只有裝置回報有時才交，再高的不交") {
    fakeUpsampler().reset();
    PluginRateConverter wrapper(fakeUpsamplerApi(), QStringLiteral("假"), 384000);
    wrapper.outputFormat(pcm(44100), DeviceCaps{kAllRates, 32, {2822400, 5644800, 11289600}});
    REQUIRE_FALSE(fakeUpsampler().lastDsdRates.empty());
    CHECK(fakeUpsampler().lastDsdRates.back() == 11289600);
    wrapper.outputFormat(pcm(44100),
                         DeviceCaps{kAllRates, 32, {2822400, 11289600, 22579200, 45158400}});
    CHECK(fakeUpsampler().lastDsdRates == std::vector<uint32_t>{2822400, 11289600, 22579200});
}

TEST_CASE("AC-28-4：外掛回 DSD 格式時包裝器原樣交給核心") {
    fakeUpsampler().reset();
    fakeUpsampler().outputDsd = true;
    PluginRateConverter wrapper(fakeUpsamplerApi(), QStringLiteral("假"), 384000);
    const auto out = wrapper.outputFormat(pcm(44100), DeviceCaps{kAllRates, 32, {5644800}});
    REQUIRE(out.has_value());
    CHECK(out->rate == 0);
    CHECK(out->dsdRate == 5644800);
    CHECK(out->bits == 1);
    CHECK(out->container == 32);
    CHECK(out->channels == 2);
}

TEST_CASE("AC-20-0：包裝器把 prepare、process、drain、reset 轉給外掛；建立失敗時帶外掛的原因") {
    fakeUpsampler().reset();
    {
        PluginRateConverter wrapper(fakeUpsamplerApi(), QStringLiteral("假"), 384000);
        // 還沒 prepare 時 process 回錯、延遲 0
        std::vector<double> in(4096 * 2, 0.0);
        std::vector<double> out(4096 * 2 * 8, 1.0);
        CHECK(wrapper.process(in.data(), 4096, out.data(), 4096 * 8).error != 0);
        CHECK(wrapper.latencyFrames() == 0);

        REQUIRE(wrapper.prepare(pcm(44100), pcm(352800)).hasValue());
        CHECK(fakeUpsampler().creates == 1);
        const auto result = wrapper.process(in.data(), 4096, out.data(), 4096 * 8);
        CHECK(result.error == 0);
        CHECK(result.consumed == 4096);
        CHECK(result.produced == 4096 * 8);
        CHECK(wrapper.latencyFrames() == 64);
        CHECK(wrapper.drain(out.data(), 4096 * 8).produced == 0);
        wrapper.reset();
        CHECK(fakeUpsampler().resets == 1);
        // 換格式：釋放舊的、建立新的
        REQUIRE(wrapper.prepare(pcm(48000), pcm(384000)).hasValue());
        CHECK(fakeUpsampler().creates == 2);
        CHECK(fakeUpsampler().destroys == 1);

        fakeUpsampler().failProcess = true;
        CHECK(wrapper.process(in.data(), 4096, out.data(), 4096 * 8).error == AURALIS_ERR_FAILED);
        CHECK(wrapper.lastError() == QStringLiteral("假外掛：處理失敗"));
    }
    CHECK(fakeUpsampler().destroys == 2);

    fakeUpsampler().reset();
    fakeUpsampler().failCreate = true;
    PluginRateConverter wrapper(fakeUpsamplerApi(), QStringLiteral("假"), 384000);
    const auto prepared = wrapper.prepare(pcm(44100), pcm(352800));
    REQUIRE_FALSE(prepared.hasValue());
    CHECK(prepared.error().message == QStringLiteral("假外掛：建立失敗"));
    CHECK(wrapper.lastError() == QStringLiteral("假外掛：建立失敗"));
}

TEST_CASE("AC-20-0：升頻預設關閉、不交轉換器；勾選後交作用中外掛的包裝，取消勾選交 nullptr") {
    fakeUpsampler().reset();
    PresetEnv env;
    {
        UpsampleSession s(env, {officialPlugin()});
        CHECK(s.up->available());
        CHECK_FALSE(s.up->enabled());
        CHECK(s.chain.converterCalls == 0);
        CHECK(s.up->maxRate() == 384000);
        CHECK(s.up->maxRateIndex() == 1);
        CHECK(s.up->pluginOptions().size() == 1);

        s.up->setEnabled(true);
        CHECK(s.up->enabled());
        REQUIRE(s.converter() != nullptr);
        CHECK(s.converter()->maxRate() == 384000);
        CHECK(s.converter()->name() == QStringLiteral("升頻（libsoxr）"));

        // 播放中改上限：換一個新的包裝（核心從目前位置重開）
        s.up->selectMaxRate(2);
        CHECK(s.chain.converterCalls == 2);
        CHECK(s.converter()->maxRate() == 768000);
        s.up->selectMaxRate(2);
        CHECK(s.chain.converterCalls == 2);

        s.up->setEnabled(false);
        CHECK(s.chain.converterCalls == 3);
        CHECK(s.chain.current == nullptr);
        s.up->setEnabled(true);
    }
    // 重新啟動：開關、上限與外掛都記住，一開始就交轉換器
    UpsampleSession again(env, {officialPlugin()});
    CHECK(again.up->enabled());
    CHECK(again.chain.converterCalls == 1);
    REQUIRE(again.converter() != nullptr);
    CHECK(again.converter()->maxRate() == 768000);
}

TEST_CASE("AC-20-0：沒有可用的升頻外掛時開關停用、不交轉換器，原因查上次選的（預設官方的）") {
    PresetEnv env;
    env.settings()->setValue(QStringLiteral("upsample/enabled"), true);
    UpsampleSession s(env, {});
    CHECK_FALSE(s.up->available());
    CHECK_FALSE(s.up->enabled());
    CHECK(s.up->reasonPluginId() == QStringLiteral("AuralisUpsampler"));
    CHECK(s.up->missingPluginId().isEmpty());
    s.up->setEnabled(true);
    CHECK_FALSE(s.up->enabled());
    CHECK(s.chain.converterCalls == 0);
    // 設定值不改：外掛重新啟用後照舊開著
    CHECK(env.settings()->value(QStringLiteral("upsample/enabled")).toBool());
}

TEST_CASE("AC-22-1：兩個升頻外掛時擇一，切換立即生效並記住") {
    PresetEnv env;
    {
        UpsampleSession s(env, {officialPlugin(), researchPlugin()});
        CHECK(s.up->pluginOptions().size() == 2);
        CHECK(s.up->pluginIndex() == 0);
        s.up->setEnabled(true);
        REQUIRE(s.converter() != nullptr);
        CHECK(s.converter()->name() == QStringLiteral("升頻（libsoxr）"));
        s.up->selectPlugin(1);
        CHECK(s.chain.converterCalls == 2);
        CHECK(s.converter()->name() == QStringLiteral("研究用升頻"));
        CHECK(s.up->pluginIndex() == 1);
    }
    UpsampleSession again(env, {officialPlugin(), researchPlugin()});
    CHECK(again.up->pluginIndex() == 1);
    CHECK(again.converter()->name() == QStringLiteral("研究用升頻"));
}

TEST_CASE("升頻外掛：上次選的升頻外掛這次沒載入時關閉升頻、不自動換；重新勾選才改用載入的") {
    PresetEnv env;
    env.settings()->setValue(QStringLiteral("upsample/enabled"), true);
    env.settings()->setValue(QStringLiteral("upsample/plugin"),
                             QStringLiteral("ResearchUpsampler"));
    UpsampleSession s(env, {officialPlugin()});
    CHECK(s.up->available());
    CHECK_FALSE(s.up->enabled());
    CHECK(s.chain.converterCalls == 0);
    CHECK(s.up->missingPluginId() == QStringLiteral("ResearchUpsampler"));
    CHECK(s.up->pluginIndex() == -1);
    CHECK(s.up->statusText().isEmpty());

    s.up->setEnabled(true);
    CHECK(s.up->enabled());
    CHECK(s.up->missingPluginId().isEmpty());
    REQUIRE(s.converter() != nullptr);
    CHECK(s.converter()->name() == QStringLiteral("升頻（libsoxr）"));
    CHECK(env.settings()->value(QStringLiteral("upsample/plugin")).toString() ==
          QStringLiteral("AuralisUpsampler"));
}

TEST_CASE("AC-20-7：外掛出錯時取消勾選、記進設定，通知列照規格寫並帶「音訊處理設定」") {
    PresetEnv env;
    UpsampleSession s(env, {officialPlugin()});
    s.up->setEnabled(true);
    REQUIRE(s.chain.converterCalls == 1);
    int changes = 0;
    QObject::connect(s.up.get(), &UpsampleController::changed, [&] { ++changes; });

    emit s.playback.rateConverterFailed(QStringLiteral("soxr 錯誤"));
    CHECK_FALSE(s.up->enabled());
    CHECK(changes >= 1);
    CHECK_FALSE(env.settings()->value(QStringLiteral("upsample/enabled")).toBool());
    // 核心已經拿掉轉換器：不再多交一次 nullptr（會多重開一次）
    CHECK(s.chain.converterCalls == 1);
    REQUIRE(s.notifier.count == 1);
    CHECK(s.notifier.lastKind == auralis::Notifier::Kind::Error);
    CHECK(s.notifier.lastText ==
          QStringLiteral("升頻發生錯誤，已關閉升頻，用原取樣率繼續播放；等化器照常。"
                         "要再試時重新勾選「開啟升頻」。"));
    CHECK(s.notifier.lastAction == QStringLiteral("音訊處理設定"));
    REQUIRE(s.notifier.lastCallback);
    s.notifier.lastCallback();
    CHECK(s.navigator.lastPage == QStringLiteral("settings"));
    CHECK(s.navigator.lastParams.value(QStringLiteral("section")).toString() ==
          QStringLiteral("dsp"));

    // 再勾選時照常交新的轉換器
    s.up->setEnabled(true);
    CHECK(s.chain.converterCalls == 2);
    CHECK(s.converter() != nullptr);
}

TEST_CASE("AC-20-3：狀態行依目前這首寫升頻、不升頻的原因；關閉、停止時不顯示") {
    using State = RateConversionStatus::State;
    PresetEnv env;
    UpsampleSession s(env, {officialPlugin()});
    emit s.playback.rateConversionChanged(conversion(State::Converting, 44100, 352800, kAllRates));
    CHECK(s.up->statusText().isEmpty()); // 升頻關著
    s.up->setEnabled(true);
    CHECK(s.up->statusText() == QStringLiteral("目前這首 44.1 → 352.8 kHz"));
    CHECK(s.up->panelStatusText() == QStringLiteral("44.1 → 352.8 kHz"));

    emit s.playback.rateConversionChanged(conversion(State::NotHigher, 384000, 384000, kAllRates));
    CHECK(s.up->statusText() ==
          QStringLiteral("目前這首不升頻：裝置與上限允許的最高取樣率（384 kHz）不高於來源"));
    CHECK(s.up->panelStatusText() == s.up->statusText());
    emit s.playback.rateConversionChanged(conversion(State::Dsd, 2822400, 176400));
    CHECK(s.up->statusText() == QStringLiteral("目前這首不升頻：DSD 曲目不升頻"));
    emit s.playback.rateConversionChanged(conversion(State::Off, 0, 0));
    CHECK(s.up->statusText().isEmpty());
    CHECK(s.up->panelStatusText().isEmpty());
}

TEST_CASE(
    "AC-20-3：外掛不處理這個格式時寫外掛不處理；被上限或裝置擋住時照舊寫不高於來源（T-197）") {
    using State = RateConversionStatus::State;
    PresetEnv env;
    UpsampleSession s(env, {officialPlugin()});
    s.up->setEnabled(true);
    // 裝置與上限（預設 384 kHz）允許 352.8 kHz，外掛卻不轉換
    emit s.playback.rateConversionChanged(conversion(State::Unsupported, 44100, 44100, kAllRates));
    CHECK(s.up->statusText() == QStringLiteral("目前這首不升頻：升頻外掛不處理這個格式"));
    CHECK(s.up->panelStatusText() == QStringLiteral("不升頻：外掛不處理這個格式"));
    // 上限擋住（外掛拿到的清單已濾過，沒有更高的）：還是「不高於來源」
    emit s.playback.rateConversionChanged(
        conversion(State::Unsupported, 384000, 384000, kAllRates));
    CHECK(s.up->statusText() ==
          QStringLiteral("目前這首不升頻：裝置與上限允許的最高取樣率（384 kHz）不高於來源"));
    CHECK(s.up->panelStatusText() == s.up->statusText());
    // 裝置能力不明（deviceRates 是空的）：核心回 Unsupported 就是外掛給了不採用的格式（T-205）
    emit s.playback.rateConversionChanged(conversion(State::Unsupported, 44100, 44100));
    CHECK(s.up->statusText() == QStringLiteral("目前這首不升頻：升頻外掛不處理這個格式"));
    CHECK(s.up->panelStatusText() == QStringLiteral("不升頻：外掛不處理這個格式"));
}

TEST_CASE("AC-28-5：PCM 轉 DSD 時狀態行寫「→ DSD128（調變）」，面板不寫「目前這首」與「調變」") {
    using State = RateConversionStatus::State;
    PresetEnv env;
    UpsampleSession s(env, {officialPlugin()});
    s.up->setEnabled(true);
    emit s.playback.rateConversionChanged(conversion(State::ToDsd, 44100, 5644800));
    CHECK(s.up->statusText() == QStringLiteral("目前這首 44.1 kHz → DSD128（調變）"));
    CHECK(s.up->panelStatusText() == QStringLiteral("44.1 kHz → DSD128"));
    emit s.playback.rateConversionChanged(conversion(State::ToDsd, 48000, 2822400));
    CHECK(s.up->panelStatusText() == QStringLiteral("48 kHz → DSD64"));
    emit s.playback.rateConversionChanged(conversion(State::ToDsd, 96000, 11289600));
    CHECK(s.up->panelStatusText() == QStringLiteral("96 kHz → DSD256"));
    emit s.playback.rateConversionChanged(conversion(State::ToDsd, 44100, 22579200));
    CHECK(s.up->statusText() == QStringLiteral("目前這首 44.1 kHz → DSD512（調變）"));
    // 關閉時照 AC-20-3：核心回到 Off
    emit s.playback.rateConversionChanged(conversion(State::Off, 0, 0));
    CHECK(s.up->statusText().isEmpty());
}

TEST_CASE("AC-20-1：「不高於來源」的目標是裝置與上限允許的最高同族取樣率") {
    CHECK(notHigherTarget(384000, kAllRates, 384000) == 384000);
    CHECK(notHigherTarget(352800, kAllRates, 384000) == 352800);
    CHECK(notHigherTarget(96000, {44100, 48000, 96000}, 384000) == 96000);
    CHECK(notHigherTarget(44100, {44100, 48000}, 384000) == 44100);
    // 裝置能力不明（共享模式）、上限低於來源：寫來源本身
    CHECK(notHigherTarget(44100, {}, 384000) == 44100);
    CHECK(notHigherTarget(768000, kAllRates, 384000) == 768000);
    CHECK(formatKHz(44100) == QStringLiteral("44.1"));
    CHECK(formatKHz(352800) == QStringLiteral("352.8"));
    CHECK(formatKHz(384000) == QStringLiteral("384"));
    CHECK(formatKHz(11025) == QStringLiteral("11.025"));
}

TEST_CASE("AC-21-6：等化器把設定交給處理器後請引擎重做緩衝（開關、切換、修改都會）") {
    PresetEnv env;
    auto db = env.database();
    auto settings = env.settings();
    FakePlaybackService playback;
    FakeProcessorChain chain;
    EqPresetStore store(*db);
    auto shared = std::make_shared<EqShared>();
    EqualizerController eq(*settings, playback, store, shared, &chain);
    const int start = chain.redoRequests;
    eq.setEnabled(true);
    CHECK(chain.redoRequests == start + 1);
    CHECK(shared->enabled()); // 先發佈設定再請求
    REQUIRE(eq.addPreset());
    const int afterAdd = chain.redoRequests;
    CHECK(afterAdd > start + 1);
    REQUIRE(eq.setBandGain(0, 6.0));
    CHECK(chain.redoRequests == afterAdd + 1);
    eq.selectPreset(0);
    CHECK(chain.redoRequests == afterAdd + 2);
}
