#pragma once

#include <QtGlobal>

#include <array>
#include <vector>

struct kiss_fftr_state;

namespace auralis::mod::lyr {

/// 視覺化的分析（US-23）：把輸出監看讀到的交錯 PCM 算成頻譜條與波形。
/// 緩衝與 FFT 設定在建構時配置好，分析時不配置記憶體。
/// 執行緒：同一個物件只在一條執行緒使用（模組在 UI 執行緒，每格畫面一次）。
class SpectrumAnalyzer final {
public:
    /// 頻譜條數：20 Hz–20 kHz 依對數頻率等分。
    static constexpr int kBands = 64;
    /// FFT 長度（降取樣後的框數）：44.1–96 kHz 的有效取樣率下約 43–93 毫秒。
    static constexpr int kFftSize = 4096;
    /// 波形固定點數與視窗長度。
    static constexpr int kWaveformPoints = 256;
    static constexpr double kWaveformMs = 50.0;
    /// −72 dBFS 以下為 0、0 dBFS 為 1。
    static constexpr double kFloorDb = -72.0;
    /// 回落：從 1 降到 0 要 300 毫秒（線性），上升立即。
    static constexpr double kFallMs = 300.0;
    static constexpr double kLowHz = 20.0;
    static constexpr double kHighHz = 20000.0;

    SpectrumAnalyzer();
    ~SpectrumAnalyzer();
    SpectrumAnalyzer(const SpectrumAnalyzer&) = delete;
    SpectrumAnalyzer& operator=(const SpectrumAnalyzer&) = delete;

    /// 第 index 條（0–kBands）的頻帶邊界（Hz）：第 i 條是 [bandEdgeHz(i), bandEdgeHz(i + 1))。
    static double bandEdgeHz(int index);
    /// 降取樣倍數：讓有效取樣率落在 44.1–96 kHz（框數不變時高取樣率也只算 kFftSize 點）。
    static int decimation(quint32 sampleRate);
    /// 算一次頻譜要讀的框數（kFftSize × 降取樣倍數）。
    static qint64 spectrumFrames(quint32 sampleRate);
    /// 算一次波形要讀的框數（約 50 毫秒）。
    static qint64 waveformFrames(quint32 sampleRate);

    /// 用 samples（frames × channels 交錯）最後 spectrumFrames(sampleRate) 框算頻譜；不足時前面
    /// 補 0。elapsedMs 是距離上一次的時間，用來回落。
    void analyzeSpectrum(const float* samples, qint64 frames, quint16 channels, quint32 sampleRate,
                         double elapsedMs);
    /// 用最後 waveformFrames(sampleRate) 框算 kWaveformPoints 點（每段取絕對值最大的那個樣本，
    /// 保留正負號），聲道取平均。
    void analyzeWaveform(const float* samples, qint64 frames, quint16 channels, quint32 sampleRate);
    /// 清空（世代改變、停止、DSD）：頻譜與波形都歸 0，不帶舊資料的回落。
    void reset();

    const std::array<float, kBands>& levels() const { return m_levels; }
    const std::array<float, kWaveformPoints>& waveform() const { return m_waveform; }

private:
    kiss_fftr_state* m_fft = nullptr;
    std::vector<float> m_window;
    std::vector<float> m_input;
    /// kiss_fft_cpx（實部、虛部交錯），長度 kFftSize / 2 + 1。
    std::vector<float> m_output;
    std::array<float, kBands> m_levels{};
    std::array<float, kWaveformPoints> m_waveform{};
};

} // namespace auralis::mod::lyr
