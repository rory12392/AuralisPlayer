// 單例 Equalizer（AC-21-3、AC-21-5、AC-21-7）：新增、重名序號、重新命名、刪除目前組、切換、
// 重新啟動後保留、每次修改即寫入、寫入失敗、略過的段與 DSD 直通的狀態。
#include "dsp_test_helpers.h"
#include "equalizer_controller.h"
#include "fake_playback_service.h"
#include "preset_test_helpers.h"

#include <catch2/catch_test_macros.hpp>

#include <QVariantMap>

using auralis::OutputStatus;
using auralis::test::FakePlaybackService;
using namespace auralis::test::dsp;

namespace {

/// 一次「程式啟動」：資料庫、設定、播放服務與單例。
struct Session {
    std::unique_ptr<SwitchableDatabase> db;
    std::unique_ptr<auralis::core::ModuleSettingsImpl> settings;
    FakePlaybackService playback;
    std::unique_ptr<EqPresetStore> store;
    std::shared_ptr<EqShared> shared = std::make_shared<EqShared>();
    std::unique_ptr<EqualizerController> eq;

    explicit Session(const PresetEnv& env) : db(env.database()), settings(env.settings()) {
        store = std::make_unique<EqPresetStore>(*db);
        eq = std::make_unique<EqualizerController>(*settings, playback, *store, shared);
    }

    QStringList names() const {
        QStringList list;
        for (const QVariant& item : eq->presets()) {
            list.append(item.toMap().value(QStringLiteral("name")).toString());
        }
        return list;
    }
    EqValues sharedValues() const {
        EqValues values;
        std::uint32_t version = 0;
        REQUIRE(shared->read(values, version));
        return values;
    }
};

OutputStatus playing(quint32 rate, quint32 dsdRate = 0, const QStringList& reasons = {},
                     quint32 deviceRate = 0) {
    OutputStatus status;
    status.backend = QStringLiteral("WASAPI 獨占");
    status.sourceFormat = {
        dsdRate > 0 ? 0 : rate, dsdRate > 0 ? quint16(1) : quint16(24), 32, 2, false, dsdRate};
    status.deviceFormat = {deviceRate > 0 ? deviceRate : rate, 24, 32, 2, false, 0};
    status.reasons = reasons;
    status.bitPerfect = reasons.isEmpty();
    return status;
}

} // namespace

TEST_CASE("AC-21-3：沒有預設組時只有內建的「平坦」，等化器預設關閉，「平坦」不能修改") {
    PresetEnv env;
    Session s(env);
    CHECK(s.names() == QStringList{QStringLiteral("平坦")});
    CHECK(s.eq->currentIndex() == 0);
    CHECK(s.eq->currentBuiltIn());
    CHECK_FALSE(s.eq->enabled());
    CHECK_FALSE(s.shared->enabled());
    CHECK(s.eq->values() == flatValues());
    CHECK_FALSE(s.eq->setBandGain(0, 3.0));
    CHECK_FALSE(s.eq->setPreamp(-3.0));
    CHECK(s.eq->renamePreset(QStringLiteral("我的")) ==
          QStringLiteral("「平坦」不能修改。要調整時先按「新增預設組」。"));
    CHECK_FALSE(s.eq->removePreset());
}

TEST_CASE("AC-21-3：新增預設組複製目前的值、成為目前組，重名加「 2」；清單平坦在前、其餘依名稱") {
    PresetEnv env;
    Session s(env);
    REQUIRE(s.eq->addPreset());
    CHECK(s.eq->currentName() == QStringLiteral("新預設組"));
    CHECK_FALSE(s.eq->currentBuiltIn());
    REQUIRE(s.eq->setBandEnabled(0, true));
    REQUIRE(s.eq->setBandGain(0, 4.0));
    REQUIRE(s.eq->addPreset()); // 複製「新預設組」的值
    CHECK(s.eq->currentName() == QStringLiteral("新預設組 2"));
    CHECK(s.eq->values().bands[0].gainDb == 4.0);
    CHECK(s.eq->renamePreset(QStringLiteral("A 耳機")).isEmpty());
    CHECK(s.names() == QStringList({QStringLiteral("平坦"), QStringLiteral("A 耳機"),
                                    QStringLiteral("新預設組")}));
    CHECK(s.eq->currentIndex() == 1);
    // T-135 的匯入介面：指定名稱與值，重名一樣加序號，開關不變
    EqValues imported = oneBand(EqFilterType::Peak, 2000.0, -3.0);
    const auto id = s.eq->addPresetFrom(QStringLiteral("A 耳機"), imported);
    REQUIRE(id.hasValue());
    CHECK(s.eq->currentName() == QStringLiteral("A 耳機 2"));
    CHECK(s.eq->values() == imported);
    CHECK(s.sharedValues() == imported);
    CHECK_FALSE(s.eq->enabled());
}

TEST_CASE("AC-21-3：重新命名的空白與重名不存，回傳畫面要顯示的那一行") {
    PresetEnv env;
    Session s(env);
    REQUIRE(s.eq->addPreset());
    REQUIRE(s.eq->addPreset());
    CHECK(s.eq->renamePreset(QStringLiteral("  ")) == QStringLiteral("名稱不能空白。"));
    CHECK(s.eq->renamePreset(QStringLiteral("新預設組")) ==
          QStringLiteral("已經有叫「新預設組」的預設組。"));
    CHECK(s.eq->renamePreset(QStringLiteral("平坦")) ==
          QStringLiteral("已經有叫「平坦」的預設組。"));
    CHECK(s.eq->currentName() == QStringLiteral("新預設組 2"));
    CHECK(s.eq->renamePreset(QStringLiteral(" 喇叭 ")).isEmpty());
    CHECK(s.eq->currentName() == QStringLiteral("喇叭"));
}

TEST_CASE("AC-21-3：刪除目前預設組退回「平坦」並關閉等化器，其他預設組不動") {
    PresetEnv env;
    Session s(env);
    REQUIRE(s.eq->addPreset());
    REQUIRE(s.eq->addPreset());
    REQUIRE(s.eq->setBandEnabled(2, true));
    s.eq->setEnabled(true);
    REQUIRE(s.eq->removePreset());
    CHECK(s.eq->currentBuiltIn());
    CHECK_FALSE(s.eq->enabled());
    CHECK_FALSE(s.shared->enabled());
    CHECK(s.settings->value(QStringLiteral("eqEnabled")).toBool() == false);
    CHECK(s.sharedValues() == flatValues());
    CHECK(s.names() == QStringList({QStringLiteral("平坦"), QStringLiteral("新預設組")}));
}

TEST_CASE("AC-21-3：切換、開關與每個值的修改都保存，重新啟動後保留目前預設組") {
    PresetEnv env;
    {
        Session s(env);
        REQUIRE(s.eq->addPreset());
        REQUIRE(s.eq->renamePreset(QStringLiteral("HD600")).isEmpty());
        REQUIRE(s.eq->setPreamp(-6.0));
        REQUIRE(s.eq->setBandEnabled(1, true));
        REQUIRE(s.eq->setBandType(1, 1));
        REQUIRE(s.eq->setBandFrequency(1, 105.0));
        REQUIRE(s.eq->setBandGain(1, 5.5));
        REQUIRE(s.eq->setBandQ(1, 0.7));
        CHECK_FALSE(s.eq->setBandQ(1, 0.05)); // 超出範圍不改
        CHECK_FALSE(s.eq->setBandFrequency(10, 100.0));
        REQUIRE(s.eq->addPreset());
        s.eq->selectPreset(1); // 切回 HD600
        s.eq->setEnabled(true);
        CHECK(s.shared->enabled());
    }
    Session again(env);
    CHECK(again.eq->currentName() == QStringLiteral("HD600"));
    CHECK(again.eq->enabled());
    CHECK(again.shared->enabled());
    const EqValues& values = again.eq->values();
    CHECK(values.preampDb == -6.0);
    CHECK(values.bands[1] == EqBand{true, EqFilterType::LowShelf, 105.0, 5.5, 0.7});
    CHECK(again.sharedValues() == values);
    // 找不到的 id 退回「平坦」
    again.settings->setValue(QStringLiteral("currentPreset"), 9999);
    Session missing(env);
    CHECK(missing.eq->currentBuiltIn());
}

TEST_CASE("AC-21-3：寫入失敗時寫出原因、畫面上的值保留，下一次修改整組再寫") {
    PresetEnv env;
    {
        Session s(env);
        REQUIRE(s.eq->addPreset());
        s.db->fail = true;
        REQUIRE(s.eq->setBandGain(0, 3.0));
        CHECK(s.eq->saveError() == QStringLiteral("資料庫被其他程式鎖住"));
        CHECK(s.eq->values().bands[0].gainDb == 3.0);
        CHECK(s.sharedValues().bands[0].gainDb == 3.0); // 聽得到的也是新值
        CHECK_FALSE(s.eq->addPreset());                 // 新增失敗時不建立
        CHECK(s.names().size() == 2);
        s.db->fail = false;
        REQUIRE(s.eq->setBandQ(0, 2.0));
        CHECK(s.eq->saveError().isEmpty());
    }
    Session again(env);
    CHECK(again.eq->values().bands[0].gainDb == 3.0);
    CHECK(again.eq->values().bands[0].q == 2.0);
}

TEST_CASE("AC-21-5：可能削波的提示與「套用建議值」") {
    PresetEnv env;
    Session s(env);
    REQUIRE(s.eq->addPreset());
    REQUIRE(s.eq->setBandEnabled(0, true));
    REQUIRE(s.eq->setBandGain(0, 6.5));
    REQUIRE(s.eq->setPreamp(-3.0));
    CHECK(s.eq->mayClip());
    CHECK(s.eq->maxBoost() == 6.5);
    CHECK(s.eq->suggestedPreamp() == -6.5);
    REQUIRE(s.eq->applySuggestedPreamp());
    CHECK(s.eq->preamp() == -6.5);
    CHECK_FALSE(s.eq->mayClip());
}

TEST_CASE("Nyquist：略過的段依目前曲目進等化器的取樣率，暫停保留、停止清空；DSD 直通另外標示") {
    PresetEnv env;
    Session s(env);
    REQUIRE(s.eq->addPreset());
    REQUIRE(s.eq->setBandFrequency(9, 20000.0));
    REQUIRE(s.eq->setBandFrequency(8, 16000.0));
    CHECK(s.eq->skippedBands().isEmpty());

    s.playback.resetPaused(1, 0);
    s.playback.setOutputStatus(playing(32000));
    CHECK(s.eq->nyquist() == 16000.0);
    CHECK(s.eq->skippedBands() == QVariantList({9, 10}));
    CHECK(s.eq->bands().at(9).toMap().value(QStringLiteral("skipped")).toBool());
    // 暫停中裝置關了（輸出狀態沒有路徑）：保留
    s.playback.setOutputStatus(OutputStatus{});
    CHECK(s.eq->nyquist() == 16000.0);
    // DSD 轉 PCM：用轉出的取樣率
    s.playback.setOutputStatus(playing(0, 2822400, {QStringLiteral("DSD 轉 PCM")}, 176400));
    CHECK(s.eq->nyquist() == 88200.0);
    CHECK_FALSE(s.eq->dsdPassthrough());
    CHECK(s.eq->skippedBands().isEmpty());
    // DoP 直通
    s.playback.setOutputStatus(playing(0, 2822400, {}, 176400));
    CHECK(s.eq->dsdPassthrough());
    CHECK(s.eq->nyquist() == 0.0);
    // 停止：清空
    s.playback.setOutputStatus(playing(32000));
    s.playback.stop();
    CHECK(s.eq->nyquist() == 0.0);
    CHECK(s.eq->skippedBands().isEmpty());
    CHECK_FALSE(s.eq->dsdPassthrough());
}

TEST_CASE("AC-31-3：DSD 重新調變時等化器可以用，取樣率是中間的 PCM；切到直通照舊標示") {
    PresetEnv env;
    Session s(env);
    s.playback.resetPaused(1, 0);
    for (const char* route : {"remodulatedDop", "remodulatedNative"}) {
        CAPTURE(route);
        s.playback.setDsd(QLatin1String(route));
        CHECK_FALSE(s.eq->dsdPassthrough());
        CHECK(s.eq->nyquist() == 176400.0);
        s.playback.setDsd(QStringLiteral("dop"));
        CHECK(s.eq->dsdPassthrough());
        CHECK(s.eq->nyquist() == 0.0);
        s.playback.setDsd(QStringLiteral("native"));
        CHECK(s.eq->dsdPassthrough());
        s.playback.setDsd(QLatin1String(route));
        s.playback.setDsd(QStringLiteral("pcm"));
        CHECK_FALSE(s.eq->dsdPassthrough());
        CHECK(s.eq->nyquist() == 88200.0);
    }

    // 只有轉換狀態改變（輸出狀態相同、不會再通知）也要重算
    s.playback.setDsd(QStringLiteral("remodulatedDop"));
    auto conversion = s.playback.rateConversion();
    conversion.intermediateRate = 384000;
    s.playback.setRateConversion(conversion);
    CHECK(s.eq->nyquist() == 192000.0);

    // PCM 轉 DSD：等化器在轉換之前，用來源的取樣率
    s.playback.setOutputStatus(playing(44100));
    s.playback.setRateConversion({auralis::RateConversionStatus::State::ToDsd, 44100, 5644800});
    CHECK_FALSE(s.eq->dsdPassthrough());
    CHECK(s.eq->nyquist() == 22050.0);
}
