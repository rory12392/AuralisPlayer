// 預設組的資料（AC-21-3、AC-21-5）：bands_json 的格式與驗證、資料表的讀寫、重名序號、可能削波。
#include "dsp_test_helpers.h"
#include "eq_preset_store.h"
#include "preset_test_helpers.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

using namespace auralis::test::dsp;

namespace {

/// 一段寫法正確的 bands_json，第 1 段的 gain_db 換成 gain。
QString bandsJsonWithGain(const QString& gain) {
    QString json = QStringLiteral("{\"version\":1,\"bands\":[");
    for (int i = 0; i < kBandCount; ++i) {
        json += QStringLiteral("{\"enabled\":true,\"type\":\"pk\",\"freq_hz\":1000,\"gain_db\":%1,"
                               "\"q\":1.41}%2")
                    .arg(i == 0 ? gain : QStringLiteral("0"))
                    .arg(i + 1 < kBandCount ? QStringLiteral(",") : QString());
    }
    return json + QStringLiteral("]}");
}

EqValues sampleValues() {
    EqValues values = flatValues();
    values.preampDb = -4.5;
    values.bands[0] = {true, EqFilterType::LowShelf, 105.0, 6.5, 0.7};
    values.bands[4] = {false, EqFilterType::Peak, 3200.0, -3.25, 2.5};
    values.bands[9] = {true, EqFilterType::HighShelf, 10000.0, -2.0, 0.71};
    return values;
}

} // namespace

TEST_CASE("AC-21-3：bands_json 寫出再讀回，10 段的值完全相同（停用的段也保留參數）") {
    const EqValues values = sampleValues();
    const auto decoded = decodeBands(encodeBands(values));
    REQUIRE(decoded.has_value());
    CHECK(*decoded == values.bands);
    CHECK(encodeBands(values).contains(QStringLiteral("\"type\":\"lsc\"")));
}

TEST_CASE("AC-21-3：bands_json 讀入時拒絕非有限值、超出範圍、段數不對、不認得的版本與類型") {
    CHECK(decodeBands(bandsJsonWithGain(QStringLiteral("3.5"))).has_value());
    // 非有限值：JSON 沒有 NaN／Infinity，寫成字面值或溢位的數字都要拒絕
    CHECK_FALSE(decodeBands(bandsJsonWithGain(QStringLiteral("NaN"))).has_value());
    CHECK_FALSE(decodeBands(bandsJsonWithGain(QStringLiteral("Infinity"))).has_value());
    CHECK_FALSE(decodeBands(bandsJsonWithGain(QStringLiteral("1e999"))).has_value());
    CHECK_FALSE(decodeBands(bandsJsonWithGain(QStringLiteral("null"))).has_value());
    CHECK_FALSE(decodeBands(bandsJsonWithGain(QStringLiteral("\"3\""))).has_value());
    CHECK_FALSE(decodeBands(bandsJsonWithGain(QStringLiteral("15.01"))).has_value());
    QString json = bandsJsonWithGain(QStringLiteral("0"));
    CHECK_FALSE(decodeBands(QString(json).replace(QStringLiteral("\"version\":1"),
                                                  QStringLiteral("\"version\":2")))
                    .has_value());
    CHECK_FALSE(
        decodeBands(QString(json).replace(QStringLiteral("\"pk\""), QStringLiteral("\"bp\"")))
            .has_value());
    CHECK_FALSE(decodeBands(QStringLiteral("{\"version\":1,\"bands\":[]}")).has_value());
    CHECK_FALSE(decodeBands(QStringLiteral("不是 JSON")).has_value());
}

TEST_CASE("AC-21-1：範圍檢查照 AC-21-1，非有限值一律不合格") {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    CHECK(validFrequency(20.0));
    CHECK(validFrequency(20000.0));
    CHECK_FALSE(validFrequency(19.9));
    CHECK_FALSE(validFrequency(nan));
    CHECK(validGain(-15.0));
    CHECK_FALSE(validGain(inf));
    CHECK(validQ(0.1));
    CHECK_FALSE(validQ(10.5));
    CHECK(validPreamp(-30.0));
    CHECK_FALSE(validPreamp(0.5));
    CHECK_FALSE(validPreamp(nan));
}

TEST_CASE("AC-21-3：資料表新增、讀回、修改、重新命名、刪除；不合格的值不寫出") {
    PresetEnv env;
    auto db = env.database();
    EqPresetStore store(*db);
    const auto id = store.insert(QStringLiteral("耳機 HD600"), sampleValues());
    REQUIRE(id.hasValue());
    auto loaded = store.load();
    REQUIRE(loaded.hasValue());
    REQUIRE(loaded.value().presets.size() == 1);
    CHECK(loaded.value().presets[0].id == id.value());
    CHECK(loaded.value().presets[0].values == sampleValues());

    EqValues changed = sampleValues();
    changed.bands[3] = {true, EqFilterType::Peak, 640.0, 2.0, 1.2};
    REQUIRE(store.update(id.value(), changed).hasValue());
    REQUIRE(store.rename(id.value(), QStringLiteral("HD600")).hasValue());
    loaded = store.load();
    REQUIRE(loaded.hasValue());
    CHECK(loaded.value().presets[0].name == QStringLiteral("HD600"));
    CHECK(loaded.value().presets[0].values == changed);

    // 同名是可預期的失敗（序號由呼叫端加）
    CHECK_FALSE(store.insert(QStringLiteral("HD600"), flatValues()).hasValue());
    EqValues bad = flatValues();
    bad.bands[0].gainDb = std::numeric_limits<double>::infinity();
    CHECK_FALSE(store.insert(QStringLiteral("壞的"), bad).hasValue());
    CHECK_FALSE(store.update(id.value(), bad).hasValue());

    REQUIRE(store.remove(id.value()).hasValue());
    loaded = store.load();
    REQUIRE(loaded.hasValue());
    CHECK(loaded.value().presets.isEmpty());
}

TEST_CASE("AC-21-3：讀不到的列（壞的 bands_json、超出範圍的前級增益）不列出，但名稱算用過") {
    PresetEnv env;
    auto db = env.database();
    const QString insert =
        QStringLiteral("INSERT INTO eq_presets(name, preamp_db, bands_json, created_at, "
                       "updated_at) VALUES (?, ?, ?, 1, 1)");
    REQUIRE(
        db->execute(insert, {QStringLiteral("好的"), -1.0, bandsJsonWithGain(QStringLiteral("2"))})
            .hasValue());
    REQUIRE(db->execute(insert, {QStringLiteral("壞的 JSON"), -1.0,
                                 bandsJsonWithGain(QStringLiteral("1e999"))})
                .hasValue());
    REQUIRE(db->execute(insert,
                        {QStringLiteral("壞的前級"), 3.0, bandsJsonWithGain(QStringLiteral("2"))})
                .hasValue());
    EqPresetStore store(*db);
    const auto loaded = store.load();
    REQUIRE(loaded.hasValue());
    REQUIRE(loaded.value().presets.size() == 1);
    CHECK(loaded.value().presets[0].name == QStringLiteral("好的"));
    CHECK(loaded.value().unreadable == 2);
    CHECK(loaded.value().takenNames.contains(QStringLiteral("壞的 JSON")));
}

TEST_CASE("AC-21-3：重名時名稱加「 2」「 3」") {
    CHECK(uniqueName(QStringLiteral("新預設組"), {}) == QStringLiteral("新預設組"));
    CHECK(uniqueName(QStringLiteral("新預設組"), {QStringLiteral("新預設組")}) ==
          QStringLiteral("新預設組 2"));
    CHECK(uniqueName(QStringLiteral("新預設組"),
                     {QStringLiteral("新預設組"), QStringLiteral("新預設組 2")}) ==
          QStringLiteral("新預設組 3"));
    // 區分大小寫（和資料表的 UNIQUE 一樣）
    CHECK(uniqueName(QStringLiteral("hd600"), {QStringLiteral("HD600")}) ==
          QStringLiteral("hd600"));
}

TEST_CASE("AC-21-5：可能削波＝開啟的頻段中最大的正增益加前級增益大於 0 dB，建議值是 −最大提升") {
    EqValues values = flatValues();
    values.bands[0] = {true, EqFilterType::Peak, 100.0, 6.5, 1.0};
    values.bands[1] = {false, EqFilterType::Peak, 200.0, 12.0, 1.0}; // 停用的不算
    values.bands[2] = {true, EqFilterType::Peak, 21000.0, 4.0, 1.0}; // 高於 Nyquist 的也算
    values.preampDb = -3.0;
    ClipCheck check = checkClipping(values);
    CHECK(check.maxBoostDb == 6.5);
    CHECK(check.mayClip);
    CHECK(check.suggestedPreampDb == -6.5);

    values.preampDb = -6.5; // 剛好 0 dB 不提示
    CHECK_FALSE(checkClipping(values).mayClip);

    // 全是衰減時最大提升是 0：前級 0 dB 不提示
    EqValues cut = flatValues();
    cut.bands[0] = {true, EqFilterType::Peak, 100.0, -6.0, 1.0};
    check = checkClipping(cut);
    CHECK(check.maxBoostDb == 0.0);
    CHECK_FALSE(check.mayClip);
    CHECK(check.suggestedPreampDb == 0.0);
}
