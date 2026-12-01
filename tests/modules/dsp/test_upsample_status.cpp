// 升頻外掛的狀態訊息（T-160，AC-29-3）：外掛表的 statusMessage → 通知列。
// 舊外掛沒有這個欄位、新欄位是 NULL 都當沒有訊息；有訊息時通知一次，同一句不重發；
// 建立轉換器後、換曲與停止時（rateConversionChanged）與播放中約每秒一次（positionChanged）讀。
#include "fake_playback_service.h"
#include "preset_test_helpers.h"
#include "upsample_controller.h"
#include "upsample_test_helpers.h"

#include <catch2/catch_test_macros.hpp>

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
            &notifier, &navigator);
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
