// AC-20-2 的量測工具（T-130）：寫在測試裡，不連外部程式。
// - toneAmplitude：整數頻率、剛好 1 秒（整數個週期）的單一頻率 DFT，沒有洩漏，直接得到振幅。
// - spectrum：Kaiser 窗（β=20，旁瓣約 −190 dB）＋基 2 FFT 的振幅頻譜，給掃頻用。
#pragma once

#include <cmath>
#include <complex>
#include <cstdint>
#include <numbers>
#include <vector>

namespace auralis::test::upsampler {

/// x[start .. start+rate) 裡頻率 freq（整數 Hz）的振幅。
/// rate 個樣本＝1 秒，整數 Hz 的正弦剛好是整數個週期，所以不加窗也沒有洩漏；
/// 相位用 (freq × n) mod rate 的整數查表，沒有累積誤差。
class ToneMeter {
public:
    explicit ToneMeter(uint32_t rate) : m_rate(rate), m_cos(rate), m_sin(rate) {
        for (uint32_t i = 0; i < rate; ++i) {
            const double phase = 2.0 * std::numbers::pi * i / rate;
            m_cos[i] = std::cos(phase);
            m_sin[i] = std::sin(phase);
        }
    }

    double amplitude(const std::vector<double>& x, std::size_t start, uint32_t freq) const {
        double re = 0.0;
        double im = 0.0;
        uint64_t index = 0;
        for (uint32_t n = 0; n < m_rate; ++n) {
            const double v = x[start + n];
            re += v * m_cos[index];
            im -= v * m_sin[index];
            index += freq;
            if (index >= m_rate) {
                index -= m_rate;
            }
        }
        return 2.0 * std::hypot(re, im) / m_rate;
    }

private:
    uint32_t m_rate;
    std::vector<double> m_cos;
    std::vector<double> m_sin;
};

/// 第一類修正貝索函數 I0（Kaiser 窗用）。
inline double besselI0(double x) {
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 200; ++k) {
        term *= (x / (2.0 * k)) * (x / (2.0 * k));
        sum += term;
        if (term < sum * 1e-18) {
            break;
        }
    }
    return sum;
}

/// 原地的基 2 FFT（長度要是 2 的次方）。
inline void fft(std::vector<std::complex<double>>& a) {
    const std::size_t n = a.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; (j & bit) != 0; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(a[i], a[j]);
        }
    }
    for (std::size_t len = 2; len <= n; len <<= 1) {
        const double angle = -2.0 * std::numbers::pi / static_cast<double>(len);
        for (std::size_t i = 0; i < n; i += len) {
            for (std::size_t k = 0; k < len / 2; ++k) {
                // 旋轉因子每個直接算，不用遞推（遞推的誤差會蓋過 −190 dB 的量測）
                const std::complex<double> w = std::polar(1.0, angle * static_cast<double>(k));
                const std::complex<double> u = a[i + k];
                const std::complex<double> v = a[i + k + len / 2] * w;
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
        }
    }
}

/// x[start .. start+n) 加 Kaiser 窗後的振幅頻譜（n 是 2 的次方；回傳 n/2+1 個 bin）。
inline std::vector<double> spectrum(const std::vector<double>& x, std::size_t start,
                                    std::size_t n) {
    constexpr double kBeta = 20.0;
    const double norm = besselI0(kBeta);
    std::vector<std::complex<double>> a(n);
    for (std::size_t i = 0; i < n; ++i) {
        const double t = 2.0 * static_cast<double>(i) / static_cast<double>(n - 1) - 1.0;
        const double w = besselI0(kBeta * std::sqrt(std::max(0.0, 1.0 - t * t))) / norm;
        a[i] = x[start + i] * w;
    }
    fft(a);
    std::vector<double> magnitude(n / 2 + 1);
    for (std::size_t i = 0; i < magnitude.size(); ++i) {
        magnitude[i] = std::abs(a[i]);
    }
    return magnitude;
}

inline double toDb(double ratio) {
    return 20.0 * std::log10(ratio);
}

} // namespace auralis::test::upsampler
