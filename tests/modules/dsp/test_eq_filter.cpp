// 等化器的濾波器（AC-21-1）：RBJ 峰值、低架、高架的增益對照設計值；Nyquist 略過；前級增益。
#include "biquad.h"
#include "dsp_test_helpers.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <complex>

using namespace auralis::test::dsp;

namespace {

/// 係數組（前級＋10 段）在 hz 的增益（dB）。
double setGainDb(const EqCoefficientSet& set, double hz, double rate) {
    std::complex<double> h = set.preampGain;
    for (const BiquadCoefficients& stage : set.stages) {
        h *= response(stage, hz, rate);
    }
    return toDb(std::abs(h));
}

double bandGainDb(const EqBand& band, double hz, double rate) {
    return toDb(std::abs(response(rbjCoefficients(band, rate), hz, rate)));
}

/// 頻率響應的容差：RBJ 的設計值是解析解，64 位元浮點下誤差遠小於 0.001 dB。
constexpr double kResponseTolDb = 0.001;
/// 實際跑正弦量方均根的容差：量測窗不是整數週期、加上暫態，留 0.05 dB。
constexpr double kMeasuredTolDb = 0.05;

} // namespace

TEST_CASE("AC-21-1：峰值濾波器在中心頻率的增益等於設定值，遠離中心回到 0 dB") {
    for (const double rate : {44100.0, 96000.0}) {
        for (const double gain : {-15.0, -6.0, 3.5, 15.0}) {
            const EqBand band{true, EqFilterType::Peak, 1000.0, gain, 1.41};
            CHECK(bandGainDb(band, 1000.0, rate) == Catch::Approx(gain).margin(kResponseTolDb));
            CHECK(bandGainDb(band, 10.0, rate) == Catch::Approx(0.0).margin(0.05));
        }
    }
}

TEST_CASE("AC-21-1：低架濾波器在直流是設定增益、轉折頻率是一半、高頻回到 0 dB") {
    const double rate = 48000.0;
    const EqBand band{true, EqFilterType::LowShelf, 200.0, 8.0, 0.707};
    CHECK(bandGainDb(band, 0.0, rate) == Catch::Approx(8.0).margin(kResponseTolDb));
    CHECK(bandGainDb(band, 200.0, rate) == Catch::Approx(4.0).margin(kResponseTolDb));
    CHECK(bandGainDb(band, 23999.0, rate) == Catch::Approx(0.0).margin(0.01));
}

TEST_CASE("AC-21-1：高架濾波器在 Nyquist 是設定增益、轉折頻率是一半、低頻回到 0 dB") {
    const double rate = 48000.0;
    const EqBand band{true, EqFilterType::HighShelf, 4000.0, -10.0, 0.707};
    CHECK(bandGainDb(band, rate / 2.0, rate) == Catch::Approx(-10.0).margin(kResponseTolDb));
    CHECK(bandGainDb(band, 4000.0, rate) == Catch::Approx(-5.0).margin(kResponseTolDb));
    CHECK(bandGainDb(band, 0.0, rate) == Catch::Approx(0.0).margin(kResponseTolDb));
}

TEST_CASE("AC-21-1：處理器實際處理正弦波，量到的增益和設計值相同（含前級增益）") {
    const quint32 rate = 48000;
    const qint64 frames = 48000;
    struct Case {
        EqValues values;
        double hz;
        double expectedDb;
    };
    const Case cases[] = {
        {oneBand(EqFilterType::Peak, 1000.0, 6.0, 2.0), 1000.0, 6.0},
        {oneBand(EqFilterType::Peak, 1000.0, 6.0, 2.0, -6.0), 1000.0, 0.0},
        {oneBand(EqFilterType::LowShelf, 300.0, -9.0, 0.707), 300.0, -4.5},
        {oneBand(EqFilterType::HighShelf, 3000.0, 12.0, 0.707), 3000.0, 6.0},
    };
    for (const Case& c : cases) {
        EqRig rig(c.values, true, rate);
        auto samples = sine(c.hz, rate, frames, 2, 0.1);
        rig.run(samples, 2);
        // 跳過開頭 0.25 秒的暫態
        const double measured = toDb(rms(samples, 2, frames / 4) / (0.1 / std::sqrt(2.0)));
        CHECK(measured == Catch::Approx(c.expectedDb).margin(kMeasuredTolDb));
        CHECK(toDb(rms(samples, 2, frames / 4, 1) / (0.1 / std::sqrt(2.0))) ==
              Catch::Approx(c.expectedDb).margin(kMeasuredTolDb));
    }
}

TEST_CASE("AC-21-1：停用的段不作用，10 段一起作用時增益相乘") {
    const double rate = 48000.0;
    EqValues values = flatValues();
    values.bands[2] = {true, EqFilterType::Peak, 500.0, 6.0, 1.0};
    values.bands[5] = {true, EqFilterType::Peak, 500.0, -2.0, 1.0};
    values.bands[7] = {false, EqFilterType::Peak, 500.0, 15.0, 1.0};
    values.preampDb = -1.0;
    const EqCoefficientSet set = coefficientSet(values, rate, true);
    CHECK(setGainDb(set, 500.0, rate) == Catch::Approx(3.0).margin(kResponseTolDb));
    // 關閉時整組不改變訊號
    const EqCoefficientSet off = coefficientSet(values, rate, false);
    CHECK(off.preampGain == 1.0);
    CHECK(setGainDb(off, 500.0, rate) == Catch::Approx(0.0).margin(1e-12));
}

TEST_CASE("Nyquist：頻率大於或等於取樣率一半的段略過（等於 Nyquist 也略過）") {
    EqValues values = flatValues();
    values.bands[0] = {true, EqFilterType::Peak, 22050.0, 12.0, 1.0}; // 等於 44.1 kHz 的 Nyquist
    values.bands[1] = {true, EqFilterType::Peak, 20000.0, 6.0, 1.0};  // 低於
    values.bands[9] = {false, EqFilterType::Peak, 16000.0, 6.0, 1.0};

    CHECK(bandsAtOrAboveNyquist(values, 44100.0) == QList<int>{0});
    const EqCoefficientSet cd = coefficientSet(values, 44100.0, true);
    CHECK(cd.stages[0].b0 == 1.0);
    CHECK(cd.stages[0].b1 == 0.0);
    CHECK(cd.stages[0].a1 == 0.0);
    CHECK(cd.stages[1].b1 != 0.0); // 低於 Nyquist，照常作用
    // 32 kHz（Nyquist 16 kHz）：22.05 kHz、20 kHz、16 kHz（停用的段也標示）都不低於它
    CHECK(bandsAtOrAboveNyquist(values, 32000.0) == QList<int>{0, 1, 9});
    CHECK(bandsAtOrAboveNyquist(values, 0.0).isEmpty());
    const EqCoefficientSet low = coefficientSet(values, 32000.0, true);
    CHECK(low.stages[1].b0 == 1.0);
    CHECK(low.stages[1].b1 == 0.0);
}

TEST_CASE("Nyquist：處理器只開著等於 Nyquist 的段時，輸出和輸入逐值相同") {
    EqValues values = flatValues();
    values.bands[3] = {true, EqFilterType::Peak, 8000.0, 12.0, 1.0};
    EqRig rig(values, true, 16000); // Nyquist 8 kHz：第 4 段略過
    auto samples = sine(440.0, 16000.0, 4000, 2, 0.3);
    const auto original = samples;
    rig.run(samples, 2);
    CHECK(samples == original);
}
