// 視覺化分析的效能量測（US-23，T-163）。不在 ctest 裡跑（隱藏標籤），手動：
// auralis_lyr_tests "[.perf]" -s。每格分析在 UI 執行緒要 ≤ 1 毫秒（AC-23-5 的 4K ≥ 50 fps
// 要留餘裕），量最重的 768 kHz 雙聲道。
#include "spectrum_analyzer.h"

#include <catch2/catch_test_macros.hpp>

#include <QElapsedTimer>

#include <cmath>
#include <numbers>
#include <vector>

using namespace auralis::mod::lyr;

TEST_CASE("AC-23-5：每格分析的時間（768 kHz 雙聲道）", "[.perf]") {
    const quint32 rate = 768000;
    const qint64 n = SpectrumAnalyzer::spectrumFrames(rate);
    std::vector<float> s(static_cast<size_t>(n * 2));
    for (qint64 i = 0; i < n; ++i) {
        const auto v =
            static_cast<float>(0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * i / rate));
        s[static_cast<size_t>(i * 2)] = v;
        s[static_cast<size_t>(i * 2 + 1)] = v;
    }
    SpectrumAnalyzer a;
    constexpr int kRounds = 500;
    QElapsedTimer timer;
    timer.start();
    for (int i = 0; i < kRounds; ++i) {
        a.analyzeSpectrum(s.data(), n, 2, rate, 16.0);
    }
    const double spectrumMs = timer.nsecsElapsed() / 1e6 / kRounds;
    timer.restart();
    for (int i = 0; i < kRounds; ++i) {
        a.analyzeWaveform(s.data(), n, 2, rate);
    }
    const double waveformMs = timer.nsecsElapsed() / 1e6 / kRounds;
    WARN("頻譜 " << spectrumMs << " ms／格，波形 " << waveformMs << " ms／格");
    CHECK(spectrumMs <= 1.0);
    CHECK(waveformMs <= 1.0);
}
