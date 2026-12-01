#include "biquad.h"

#include <cmath>
#include <numbers>

namespace auralis::mod::dsp {

namespace {

BiquadCoefficients normalized(double b0, double b1, double b2, double a0, double a1, double a2) {
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

double dbToLinear(double db) noexcept {
    return std::pow(10.0, db / 20.0);
}

} // namespace

BiquadCoefficients rbjCoefficients(const EqBand& band, double sampleRate) noexcept {
    const double a = std::pow(10.0, band.gainDb / 40.0);
    const double w0 = 2.0 * std::numbers::pi * band.freqHz / sampleRate;
    const double cosW = std::cos(w0);
    const double alpha = std::sin(w0) / (2.0 * band.q);
    switch (band.type) {
    case EqFilterType::LowShelf: {
        const double s = 2.0 * std::sqrt(a) * alpha;
        return normalized(a * ((a + 1.0) - (a - 1.0) * cosW + s),
                          2.0 * a * ((a - 1.0) - (a + 1.0) * cosW),
                          a * ((a + 1.0) - (a - 1.0) * cosW - s), (a + 1.0) + (a - 1.0) * cosW + s,
                          -2.0 * ((a - 1.0) + (a + 1.0) * cosW), (a + 1.0) + (a - 1.0) * cosW - s);
    }
    case EqFilterType::HighShelf: {
        const double s = 2.0 * std::sqrt(a) * alpha;
        return normalized(a * ((a + 1.0) + (a - 1.0) * cosW + s),
                          -2.0 * a * ((a - 1.0) + (a + 1.0) * cosW),
                          a * ((a + 1.0) + (a - 1.0) * cosW - s), (a + 1.0) - (a - 1.0) * cosW + s,
                          2.0 * ((a - 1.0) - (a + 1.0) * cosW), (a + 1.0) - (a - 1.0) * cosW - s);
    }
    case EqFilterType::Peak:
        break;
    }
    return normalized(1.0 + alpha * a, -2.0 * cosW, 1.0 - alpha * a, 1.0 + alpha / a, -2.0 * cosW,
                      1.0 - alpha / a);
}

EqCoefficientSet coefficientSet(const EqValues& values, double sampleRate, bool enabled) noexcept {
    EqCoefficientSet set;
    if (!enabled || !(sampleRate > 0.0)) {
        return set;
    }
    set.preampGain = dbToLinear(values.preampDb);
    const double nyquist = sampleRate / 2.0;
    for (int i = 0; i < kBandCount; ++i) {
        const EqBand& band = values.bands[i];
        // 頻率不低於 Nyquist 的段沒有意義（RBJ 公式在這裡會折回低頻），略過
        if (band.enabled && band.freqHz < nyquist) {
            set.stages[i] = rbjCoefficients(band, sampleRate);
        }
    }
    return set;
}

std::complex<double> response(const BiquadCoefficients& c, double hz, double sampleRate) {
    const std::complex<double> z1 =
        std::polar(1.0, -2.0 * std::numbers::pi * hz / sampleRate); // z^-1
    const std::complex<double> z2 = z1 * z1;
    return (c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2);
}

} // namespace auralis::mod::dsp
