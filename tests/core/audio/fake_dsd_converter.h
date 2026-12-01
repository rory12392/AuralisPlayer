#pragma once

// 轉換器輸出 DSD（US-28 AC-28-4，T-151）的測試共用：假的「PCM → DSD」轉換器與原生 DSD 包裝器。
// 假轉換器每個輸入框吐出固定倍數的 DSD 框，內容是只看輸出框序號的固定圖樣（和輸入無關），
// 所以送到裝置的位元組可以逐位元比對；另外記下輸入的最大絕對值（驗證音量在轉換器之前）。

#include <auralis/dsd.h>
#include <auralis/rate_converter.h>

#include <QByteArray>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace auralis::test {

/// 第 frame 個 DSD 框、第 ch 聲道、第 byte 個位元組的圖樣（避開 0x69 靜音碼的週期）。
inline quint8 dsdPattern(qint64 frame, int ch, int byte) {
    return static_cast<quint8>((frame * 4 + byte) * 13 + ch * 101 + 1);
}

/// frames 個 DSD 框的圖樣（雙聲道，<auralis/dsd.h> 的排法）。
inline QByteArray dsdPatternBytes(qint64 frames, int channels = 2) {
    QByteArray out(frames * channels * 4, Qt::Uninitialized);
    for (qint64 f = 0; f < frames; ++f) {
        for (int ch = 0; ch < channels; ++ch) {
            for (int b = 0; b < 4; ++b) {
                out[(f * channels + ch) * 4 + b] = static_cast<char>(dsdPattern(f, ch, b));
            }
        }
    }
    return out;
}

inline AudioFormat dsdOutputFormat(quint32 dsdRate, quint16 channels = 2) {
    AudioFormat format;
    format.dsdRate = dsdRate;
    format.bits = 1;
    format.container = 32;
    format.channels = channels;
    return format;
}

class FakeDsdConverter final : public RateConverter {
public:
    /// dsdRate：要輸出的 DSD 位元率；force 為 true 時不看裝置能力一律輸出它（測試引擎的拒絕）。
    explicit FakeDsdConverter(quint32 dsdRate = 2822400, bool force = false)
        : m_dsdRate(dsdRate), m_force(force) {}

    QString name() const override { return QStringLiteral("假的 DSD 調變器"); }
    std::optional<AudioFormat> outputFormat(const AudioFormat& source,
                                            const DeviceCaps& caps) override {
        ++outputFormatCalls;
        lastCaps = caps;
        if (!m_force && !caps.dsdRates.contains(m_dsdRate)) {
            return std::nullopt;
        }
        return dsdOutputFormat(m_dsdRate, source.channels);
    }
    Result<bool> prepare(const AudioFormat& input, const AudioFormat& output) override {
        ++prepareCalls;
        m_ratio = static_cast<qint64>(output.dsdRate / 32 / input.rate);
        m_channels = input.channels;
        m_frame = 0;
        return true;
    }
    RateConvertResult process(const double* in, qint64 inFrames, double* out,
                              qint64 outCapacity) noexcept override {
        const qint64 frames = std::min(inFrames, outCapacity / m_ratio);
        double peak = inputPeak.load();
        for (qint64 i = 0; i < frames * m_channels; ++i) {
            peak = std::max(peak, std::abs(in[i]));
        }
        inputPeak.store(peak);
        auto* bytes = reinterpret_cast<quint8*>(out);
        for (qint64 f = 0; f < frames * m_ratio; ++f, ++m_frame) {
            for (int ch = 0; ch < m_channels; ++ch) {
                for (int b = 0; b < 4; ++b) {
                    *bytes++ = dsdPattern(m_frame, ch, b);
                }
            }
        }
        inputFrames += frames;
        return {frames, frames * m_ratio, 0};
    }
    qint64 latencyFrames() const noexcept override { return 0; }
    RateConvertResult drain(double*, qint64) noexcept override {
        ++drainCalls;
        return {0, 0, 0};
    }
    void reset() noexcept override { ++resetCalls; }
    QString lastError() const override { return {}; }

    std::atomic<int> outputFormatCalls{0};
    std::atomic<int> prepareCalls{0};
    std::atomic<int> drainCalls{0};
    std::atomic<int> resetCalls{0};
    std::atomic<qint64> inputFrames{0};
    std::atomic<double> inputPeak{0.0};
    DeviceCaps lastCaps;

private:
    quint32 m_dsdRate;
    bool m_force;
    qint64 m_ratio = 1;
    int m_channels = 2;
    qint64 m_frame = 0;
};

/// 原生 DSD 包裝器（不記狀態）：交給後端的就是 DSD 格式本身，位元流原封不動。
class PassthroughDsdSink final : public DsdSink {
public:
    QString name() const override { return QStringLiteral("原生 DSD（測試）"); }
    Result<AudioFormat> open(const DsdFormat& format) override {
        m_frameBytes = format.bytesPerFrame();
        return dsdOutputFormat(format.dsdRate, format.channels);
    }
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override { return dsdFrames; }
    qint64 convert(const std::byte* dsd, qint64 dsdFrames, std::byte* out) noexcept override {
        std::memcpy(out, dsd, static_cast<std::size_t>(dsdFrames * m_frameBytes));
        return dsdFrames;
    }

private:
    int m_frameBytes = 0;
};

/// 轉 PCM 的包裝器（只用來驗證引擎拒絕：PCM 轉 DSD 不能再轉回 PCM）。
class ToPcmDsdSink final : public DsdSink {
public:
    QString name() const override { return QStringLiteral("轉 PCM（測試）"); }
    Result<AudioFormat> open(const DsdFormat& format) override {
        AudioFormat out;
        out.rate = 176400;
        out.bits = 24;
        out.container = 32;
        out.channels = format.channels;
        return out;
    }
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override { return dsdFrames; }
    qint64 convert(const std::byte*, qint64 dsdFrames, std::byte* out) noexcept override {
        std::memset(out, 0, static_cast<std::size_t>(dsdFrames * 8));
        return dsdFrames;
    }
    QString reason() const override { return QStringLiteral("DSD 轉 PCM"); }
};

} // namespace auralis::test
