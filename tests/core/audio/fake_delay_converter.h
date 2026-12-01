#pragma once

// 長延遲（AC-27-4，T-149）的測試用轉換器：每個輸入框重複 factor 次（整數倍升頻），再經過
// latency 個輸出框的延遲線原樣輸出。latencyFrames() 回 latency；drain 像真的濾波器一樣
// 分幾次（每次最多 outCapacity 框）吐出延遲線裡剩下的 latency 框，吐完回 0。
// 延遲可以比引擎的預填緩衝（0.5 秒）長（例：0.7 秒）。

#include <auralis/rate_converter.h>

#include <algorithm>
#include <atomic>
#include <optional>
#include <vector>

namespace auralis::test {

class FakeDelayConverter final : public RateConverter {
public:
    /// latency：延遲的輸出框數；factor：輸出取樣率是來源的幾倍（裝置要收這個取樣率才轉換）。
    FakeDelayConverter(qint64 latency, int factor) : m_latency(latency), m_factor(factor) {}

    QString name() const override { return QStringLiteral("假的長延遲轉換器"); }
    std::optional<AudioFormat> outputFormat(const AudioFormat& source,
                                            const DeviceCaps& caps) override {
        const quint32 rate = source.rate * static_cast<quint32>(m_factor);
        if (!caps.rates.contains(rate)) {
            return std::nullopt;
        }
        AudioFormat out;
        out.rate = rate;
        out.bits = 24;
        out.container = 32;
        out.channels = source.channels;
        return out;
    }
    Result<bool> prepare(const AudioFormat& input, const AudioFormat& output) override {
        ++prepareCalls;
        m_channels = output.channels;
        m_delay.assign(static_cast<std::size_t>(std::max<qint64>(1, m_latency) * m_channels), 0.0);
        m_pos = 0;
        m_tail = m_latency;
        (void)input;
        return true;
    }
    RateConvertResult process(const double* in, qint64 inFrames, double* out,
                              qint64 outCapacity) noexcept override {
        const qint64 frames = std::min(inFrames, outCapacity / m_factor);
        qint64 produced = 0;
        for (qint64 f = 0; f < frames; ++f) {
            for (int r = 0; r < m_factor; ++r) {
                push(in + f * m_channels, out + produced * m_channels);
                ++produced;
            }
        }
        m_tail = m_latency;
        return {frames, produced, 0};
    }
    qint64 latencyFrames() const noexcept override { return m_latency; }
    RateConvertResult drain(double* out, qint64 outCapacity) noexcept override {
        ++drainCalls;
        // 延遲線裡的照順序吐出來、補 0 進去；一次最多 outCapacity 框，呼叫端重複呼叫到 0
        static constexpr double kZeros[8] = {};
        const qint64 produced = std::min(m_tail, outCapacity);
        for (qint64 f = 0; f < produced; ++f) {
            push(kZeros, out + f * m_channels);
        }
        m_tail -= produced;
        return {0, produced, 0};
    }
    void reset() noexcept override {
        ++resetCalls;
        std::fill(m_delay.begin(), m_delay.end(), 0.0);
        m_pos = 0;
        m_tail = m_latency;
    }
    QString lastError() const override { return QStringLiteral("假的長延遲轉換器錯誤"); }

    std::atomic<int> prepareCalls{0};
    std::atomic<int> drainCalls{0};
    std::atomic<int> resetCalls{0};

private:
    void push(const double* frame, double* out) noexcept {
        if (m_latency == 0) {
            std::copy(frame, frame + m_channels, out);
            return;
        }
        double* slot = m_delay.data() + m_pos * m_channels;
        std::copy(slot, slot + m_channels, out);
        std::copy(frame, frame + m_channels, slot);
        m_pos = (m_pos + 1) % m_latency;
    }

    qint64 m_latency;
    int m_factor;
    int m_channels = 2;
    std::vector<double> m_delay;
    qint64 m_pos = 0;
    /// drain 還要吐出幾框（process 之後是整條延遲線）。
    qint64 m_tail = 0;
};

/// 裝置能力：44.1 與 48 kHz 兩族到 705.6／768 kHz（16 倍）。
inline DeviceCaps capsTo768() {
    DeviceCaps caps;
    caps.rates = {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000, 705600, 768000};
    caps.maxBits = 24;
    return caps;
}

/// 延遲秒數換成 rate 的輸出框數。
inline qint64 latencyFrames(double seconds, quint32 rate) {
    return static_cast<qint64>(seconds * rate + 0.5);
}

} // namespace auralis::test
