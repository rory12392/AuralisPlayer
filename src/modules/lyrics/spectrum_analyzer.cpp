#include "spectrum_analyzer.h"

#include <kiss_fftr.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace auralis::mod::lyr {

namespace {

/// 降取樣後的有效取樣率以 48 kHz 為準（44.1–96 kHz 都只算 kFftSize 點）。
constexpr quint32 kTargetRate = 48000;

} // namespace

SpectrumAnalyzer::SpectrumAnalyzer()
    : m_fft(kiss_fftr_alloc(kFftSize, 0, nullptr, nullptr)), m_window(kFftSize), m_input(kFftSize),
      m_output(static_cast<size_t>(kFftSize / 2 + 1) * 2) {
    // 週期性 Hann 窗：總和剛好是 kFftSize / 2，振幅換算用得到
    for (int i = 0; i < kFftSize; ++i) {
        m_window[static_cast<size_t>(i)] =
            static_cast<float>(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / kFftSize));
    }
}

SpectrumAnalyzer::~SpectrumAnalyzer() {
    kiss_fftr_free(m_fft);
}

double SpectrumAnalyzer::bandEdgeHz(int index) {
    return kLowHz * std::pow(kHighHz / kLowHz, static_cast<double>(index) / kBands);
}

int SpectrumAnalyzer::decimation(quint32 sampleRate) {
    return std::max(1, static_cast<int>(sampleRate / kTargetRate));
}

qint64 SpectrumAnalyzer::spectrumFrames(quint32 sampleRate) {
    return static_cast<qint64>(kFftSize) * decimation(sampleRate);
}

qint64 SpectrumAnalyzer::waveformFrames(quint32 sampleRate) {
    return std::max<qint64>(1, std::llround(sampleRate * kWaveformMs / 1000.0));
}

void SpectrumAnalyzer::analyzeSpectrum(const float* samples, qint64 frames, quint16 channels,
                                       quint32 sampleRate, double elapsedMs) {
    if (samples == nullptr || frames <= 0 || channels == 0 || sampleRate == 0) {
        return;
    }
    // 降取樣用相鄰 D 框（所有聲道）的平均：對視覺化夠用，20 kHz 在 48 kHz 有效取樣率下約衰減
    // 2.6 dB；高取樣率也只算 kFftSize 點，所以每格的計算量固定
    const int factor = decimation(sampleRate);
    const qint64 need = spectrumFrames(sampleRate);
    const qint64 use = std::min(frames, need);
    const qint64 pad = need - use;
    const float* base = samples + (frames - use) * channels;
    const float scale = 1.0f / static_cast<float>(factor * channels);
    for (int j = 0; j < kFftSize; ++j) {
        float sum = 0.0f;
        for (int k = 0; k < factor; ++k) {
            const qint64 f = static_cast<qint64>(j) * factor + k - pad;
            if (f < 0) {
                continue;
            }
            const float* frame = base + f * channels;
            for (quint16 c = 0; c < channels; ++c) {
                sum += frame[c];
            }
        }
        m_input[static_cast<size_t>(j)] = sum * scale * m_window[static_cast<size_t>(j)];
    }
    auto* out = reinterpret_cast<kiss_fft_cpx*>(m_output.data());
    kiss_fftr(m_fft, m_input.data(), out);

    const double effective = static_cast<double>(sampleRate) / factor;
    const double binHz = effective / kFftSize;
    const int lastBin = kFftSize / 2;
    // 振幅 = 2|X| / 窗的總和（kFftSize / 2）：0 dBFS 的正弦是 1
    const double toAmplitude = 4.0 / kFftSize;
    const float fall = static_cast<float>(std::max(0.0, elapsedMs) / kFallMs);
    for (int band = 0; band < kBands; ++band) {
        const double lo = bandEdgeHz(band);
        const double hi = bandEdgeHz(band + 1);
        float target = 0.0f;
        if (lo < effective / 2.0) {
            // 中心頻率落在頻帶裡的 bin 取最大值；低頻的頻帶比 bin 窄，沒有 bin 時取最接近中心的
            int first = static_cast<int>(std::ceil(lo / binHz));
            int last = std::min(lastBin, static_cast<int>(std::ceil(hi / binHz)) - 1);
            if (first > last) {
                first = last =
                    std::min(lastBin, static_cast<int>(std::lround(std::sqrt(lo * hi) / binHz)));
            }
            double peak = 0.0;
            for (int bin = first; bin <= last; ++bin) {
                peak = std::max(peak, static_cast<double>(std::hypot(out[bin].r, out[bin].i)));
            }
            const double db = 20.0 * std::log10(std::max(peak * toAmplitude, 1e-12));
            target = static_cast<float>(std::clamp((db - kFloorDb) / -kFloorDb, 0.0, 1.0));
        }
        float& level = m_levels[static_cast<size_t>(band)];
        level = std::max(target, level - fall);
    }
}

void SpectrumAnalyzer::analyzeWaveform(const float* samples, qint64 frames, quint16 channels,
                                       quint32 sampleRate) {
    if (samples == nullptr || frames <= 0 || channels == 0 || sampleRate == 0) {
        return;
    }
    const qint64 use = std::min(frames, waveformFrames(sampleRate));
    const float* base = samples + (frames - use) * channels;
    const float scale = 1.0f / channels;
    for (int i = 0; i < kWaveformPoints; ++i) {
        const qint64 begin = use * i / kWaveformPoints;
        const qint64 end = std::max(begin + 1, use * (i + 1) / kWaveformPoints);
        float best = 0.0f;
        for (qint64 f = begin; f < end && f < use; ++f) {
            float sum = 0.0f;
            for (quint16 c = 0; c < channels; ++c) {
                sum += base[f * channels + c];
            }
            const float v = sum * scale;
            if (std::abs(v) > std::abs(best)) {
                best = v;
            }
        }
        m_waveform[static_cast<size_t>(i)] = std::clamp(best, -1.0f, 1.0f);
    }
}

void SpectrumAnalyzer::reset() {
    m_levels.fill(0.0f);
    m_waveform.fill(0.0f);
}

} // namespace auralis::mod::lyr
