// 升頻外掛的狀態訊息（T-160，AC-29-3）：外掛表的 statusMessage → 通知列。
// 舊外掛沒有這個欄位、新欄位是 NULL 都當沒有訊息；有訊息時通知一次，同一句不重發；
// 建立轉換器後、換曲與停止時（rateConversionChanged）與播放中約每秒一次（positionChanged）讀。
// 外掛的狀態（T-183）：不可用的原因依核心的 PluginRegistry::status，擇一清單標示第三方。
#include "fake_playback_service.h"
#include "preset_test_helpers.h"
#include "upsample_controller.h"
#include "upsample_test_helpers.h"

#include <catch2/catch_test_macros.hpp>

#include <QVariantMap>

#include <utility>
#include <vector>

using auralis::RateConversionStatus;
using auralis::test::FakePlaybackService;
using namespace auralis::test::dsp;
using namespace auralis::mod::dsp;

namespace {

/// 一次「程式啟動」：只有一個升頻外掛，勾選了升頻。
struct StatusSession {
    std::unique_ptr<auralis::core::ModuleSettingsImpl> settings;
    FakePlaybackService playback;
    FakeProcessorChain chain;
    FakeNotifier notifier;
    FakeNavigator navigator;
    std::unique_ptr<UpsampleController> up;

    StatusSession(const PresetEnv& env, const AuralisRateConverterApi* api)
        : settings(env.settings()) {
        fakeUpsampler().reset();
        up = std::make_unique<UpsampleController>(
            *settings, playback, chain,
            QList<UpsamplePlugin>{
                {QStringLiteral("ResearchUpsampler"), QStringLiteral("研究用升頻"), api}},
            nullptr, &notifier, &navigator);
        up->setEnabled(true);
    }

    /// 核心建立了轉換器、開始播這首（44.1 → 352.8 kHz）。
    void converting() {
        RateConversionStatus status;
        status.state = RateConversionStatus::State::Converting;
        status.sourceRate = 44100;
        status.outputRate = 352800;
        emit playback.rateConversionChanged(status);
    }
};

} // namespace

TEST_CASE("AC-29-3：外掛有狀態訊息時通知列發一則一般通知「升頻外掛：<訊息>」") {
    PresetEnv env;
    StatusSession s(env, fakeUpsamplerApi());
    fakeUpsampler().status = "GPU 不能用，改用 CPU";
    s.converting();
    REQUIRE(s.notifier.count == 1);
    CHECK(s.notifier.lastKind == auralis::Notifier::Kind::Info);
    CHECK(s.notifier.lastText == QStringLiteral("升頻外掛：GPU 不能用，改用 CPU"));
    CHECK(s.notifier.lastAction.isEmpty());
    // 只是說明：升頻照常開著
    CHECK(s.up->enabled());
}

TEST_CASE("AC-29-3：同一句不重發；訊息清掉後再出現才再發") {
    PresetEnv env;
    StatusSession s(env, fakeUpsamplerApi());
    fakeUpsampler().status = "GPU 不能用，改用 CPU";
    s.converting();
    s.converting();
    emit s.playback.positionChanged(1000);
    emit s.playback.positionChanged(2000);
    CHECK(s.notifier.count == 1);

    fakeUpsampler().status = nullptr;
    emit s.playback.positionChanged(3000);
    CHECK(s.notifier.count == 1);
    fakeUpsampler().status = "";
    emit s.playback.positionChanged(4000);
    CHECK(s.notifier.count == 1);
    fakeUpsampler().status = "GPU 不能用，改用 CPU";
    emit s.playback.positionChanged(5000);
    CHECK(s.notifier.count == 2);
    fakeUpsampler().status = "GPU 驅動初始化失敗，改用 CPU";
    emit s.playback.positionChanged(6000);
    CHECK(s.notifier.count == 3);
    CHECK(s.notifier.lastText == QStringLiteral("升頻外掛：GPU 驅動初始化失敗，改用 CPU"));
}

TEST_CASE("AC-29-3：播放中執行中才改回 CPU 時，約一秒內讀到（位置每跨一秒讀一次）") {
    PresetEnv env;
    StatusSession s(env, fakeUpsamplerApi());
    s.converting();
    CHECK(s.notifier.count == 0);
    const int reads = fakeUpsampler().statusReads;
    // 位置每 50 毫秒一次：同一秒內不重讀
    for (qint64 ms = 0; ms < 1000; ms += 50) {
        emit s.playback.positionChanged(ms);
    }
    CHECK(fakeUpsampler().statusReads <= reads + 1);
    fakeUpsampler().status = "GPU 執行中失敗，改用 CPU";
    emit s.playback.positionChanged(1050);
    REQUIRE(s.notifier.count == 1);
    CHECK(s.notifier.lastText == QStringLiteral("升頻外掛：GPU 執行中失敗，改用 CPU"));
}

TEST_CASE("AC-20-7：舊外掛的表沒有 statusMessage、新欄位是 NULL 時不讀、不出錯") {
    PresetEnv env;
    {
        StatusSession s(env, oldUpsamplerApi());
        fakeUpsampler().status = "不該被讀到";
        s.converting();
        emit s.playback.positionChanged(1000);
        CHECK(fakeUpsampler().statusReads == 0);
        CHECK(s.notifier.count == 0);
        CHECK(s.up->enabled());
    }
    {
        StatusSession s(env, noStatusUpsamplerApi());
        s.converting();
        emit s.playback.positionChanged(1000);
        CHECK(s.notifier.count == 0);
        CHECK(s.up->enabled());
    }
}

// T-183：沒有升頻外掛可用時，原因依核心的外掛狀態（PluginRegistry::status），不再比對畫面文字
TEST_CASE("AC-20-0：升頻外掛不可用的原因依核心的外掛狀態") {
    using auralis::PluginState;
    PresetEnv env;
    auto settings = env.settings();
    FakePlaybackService playback;
    FakeProcessorChain chain;
    FakePluginRegistry registry;
    UpsampleController up(*settings, playback, chain, {}, &registry, nullptr, nullptr);
    const QString official = QStringLiteral("AuralisUpsampler");
    const std::vector<std::pair<PluginState, QString>> cases{
        {PluginState::UserDisabled, QStringLiteral("disabled")},
        {PluginState::VersionMismatch, QStringLiteral("version")},
        {PluginState::InitFailed, QStringLiteral("initFailed")},
        {PluginState::SuspectedCrash, QStringLiteral("suspectedCrash")},
        {PluginState::FileChanged, QStringLiteral("fileChanged")},
        {PluginState::Broken, QStringLiteral("damaged")},
        {PluginState::Unsupported, QStringLiteral("damaged")},
        {PluginState::NotInstalled, QStringLiteral("damaged")},
        // 已啟用卻不在升頻外掛裡（例：只有固定框數處理表）：主程式包應該要有升頻表，當成損毀
        {PluginState::Enabled, QStringLiteral("damaged")},
    };
    for (const auto& [state, kind] : cases) {
        registry.states[official] = state;
        up.restart({});
        CHECK(up.reasonKind() == kind);
    }
    // 不在清單裡的 id（沒選過時查官方的）
    registry.states.clear();
    up.restart({});
    CHECK(up.reasonKind() == QStringLiteral("damaged"));
    // 查的是上次選的那一個
    settings->setValue(QStringLiteral("upsample/plugin"), QStringLiteral("ThirdUpsampler"));
    registry.states[QStringLiteral("ThirdUpsampler")] = PluginState::SuspectedCrash;
    up.restart({});
    CHECK(up.reasonKind() == QStringLiteral("suspectedCrash"));
    // 有外掛可以用時沒有原因
    up.restart({officialPlugin()});
    CHECK(up.reasonKind().isEmpty());
}

TEST_CASE("AC-20-0：沒有外掛登錄（測試或核心沒給）時不可用的原因是損毀") {
    PresetEnv env;
    auto settings = env.settings();
    FakePlaybackService playback;
    FakeProcessorChain chain;
    UpsampleController up(*settings, playback, chain, {}, nullptr, nullptr, nullptr);
    CHECK(up.reasonKind() == QStringLiteral("damaged"));
}

TEST_CASE("AC-22-1：升頻外掛擇一清單裡第三方的名稱後接「（第三方）」") {
    PresetEnv env;
    auto settings = env.settings();
    FakePlaybackService playback;
    FakeProcessorChain chain;
    UpsampleController up(*settings, playback, chain,
                          {officialPlugin(), researchPlugin(), thirdPartyPlugin()}, nullptr,
                          nullptr, nullptr);
    const QVariantList options = up.pluginOptions();
    REQUIRE(options.size() == 3);
    CHECK(options[0].toMap()[QStringLiteral("text")] == QStringLiteral("升頻（libsoxr）"));
    // 研究用外掛和主程式同一次建置（內建），不算第三方
    CHECK(options[1].toMap()[QStringLiteral("text")] == QStringLiteral("研究用升頻"));
    CHECK(options[2].toMap()[QStringLiteral("text")] == QStringLiteral("第三方升頻（第三方）"));
}

TEST_CASE("AC-29-3：升頻關著時不讀外掛的狀態") {
    PresetEnv env;
    StatusSession s(env, fakeUpsamplerApi());
    s.up->setEnabled(false);
    fakeUpsampler().status = "GPU 不能用，改用 CPU";
    const int reads = fakeUpsampler().statusReads;
    s.converting();
    emit s.playback.positionChanged(1000);
    CHECK(fakeUpsampler().statusReads == reads);
    CHECK(s.notifier.count == 0);
}
