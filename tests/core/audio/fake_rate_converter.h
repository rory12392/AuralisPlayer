#pragma once

// 取樣率轉換（US-20，T-129）的測試共用：假的轉換器與輸出的比對。
// 假轉換器：整數倍的重複（每個輸入框重複 factor 次），可加 latency 個輸出框的延遲線
// （開頭先吐 latency 框 0、drain 時把延遲線裡的吐出來），能驗證框數、格式與 drain／reset 的呼叫。

#include "volume_probe.h"

#include <auralis/rate_converter.h>

#include <QByteArray>

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <thread>
#include <vector>

namespace auralis::test {

class FakeRateConverter final : public RateConverter {
public:
    /// process 出錯的方式（failAfter 次之後）：回報錯誤碼、不吃也不吐、吐出超過容量、吃掉超過輸入。
    enum class Failure { Error, Stall, TooManyProduced, TooManyConsumed };

    /// latency：延遲的輸出框數；maxRate：使用者上限（取裝置支援、不超過它的最高整數倍取樣率）。
    explicit FakeRateConverter(qint64 latency = 0, quint32 maxRate = 384000)
        : m_latency(latency), m_maxRate(maxRate) {}

    QString name() const override { return QStringLiteral("假轉換器"); }
    std::optional<AudioFormat> outputFormat(const AudioFormat& source,
                                            const DeviceCaps& caps) override {
        ++outputFormatCalls;
        if (sameRateOutput) {
            // 外掛給了格式、但取樣率沒有比來源高（T-197）
            AudioFormat out = source;
            out.bits = 24;
            out.container = 32;
            out.isFloat = false;
            return out;
        }
        quint32 best = 0;
        for (quint32 rate : caps.rates) {
            if (rate % source.rate == 0 && rate <= m_maxRate && rate > best) {
                best = rate;
            }
        }
        if (best <= source.rate) {
            return std::nullopt;
        }
        AudioFormat out;
        out.rate = best;
        out.bits = floatOutput ? 32 : 24;
        out.container = 32;
        out.channels = source.channels;
        out.isFloat = floatOutput;
        return out;
    }
    Result<bool> prepare(const AudioFormat& input, const AudioFormat& output) override {
        ++prepareCalls;
        if (failPrepare || (failPrepareFrom > 0 && prepareCalls >= failPrepareFrom)) {
            return Error{QStringLiteral("假的準備失敗"), 0, QStringLiteral("prepare")};
        }
        m_factor = static_cast<int>(output.rate / input.rate);
        m_channels = input.channels;
        m_delay.assign(static_cast<std::size_t>(std::max<qint64>(1, m_latency) * m_channels), 0.0);
        m_pos = 0;
        m_drained = false;
        lastInput = input;
        lastOutput = output;
        return true;
    }
    RateConvertResult process(const double* in, qint64 inFrames, double* out,
                              qint64 outCapacity) noexcept override {
        thread.store(GetCurrentThreadId());
        if (failAfter >= 0 && processCalls.load() >= failAfter) {
            switch (failure.load()) {
            case Failure::Error:
                return {0, 0, -1};
            case Failure::Stall:
                return {0, 0, 0};
            case Failure::TooManyProduced:
                return {std::min<qint64>(inFrames, 1), outCapacity + 1, 0};
            case Failure::TooManyConsumed:
                return {inFrames + 1, 0, 0};
            }
        }
        ++processCalls;
        const qint64 frames = std::min(inFrames, outCapacity / m_factor);
        qint64 produced = 0;
        for (qint64 f = 0; f < frames; ++f) {
            for (int r = 0; r < m_factor; ++r) {
                push(in + f * m_channels, out + produced * m_channels);
                ++produced;
            }
        }
        inputFrames += frames;
        m_drained = false;
        return {frames, produced, 0};
    }
    qint64 latencyFrames() const noexcept override { return m_latency; }
    RateConvertResult drain(double* out, qint64 outCapacity) noexcept override {
        ++drainCalls;
        if (failDrain) {
            return {0, 0, -1};
        }
        if (m_drained || m_latency == 0) {
            m_drained = true;
            return {0, 0, 0};
        }
        // 延遲線裡的 latency 框照順序吐出來，之後補 0 進去（等於推進 latency 框的靜音）
        qint64 produced = 0;
        while (produced < m_latency && produced < outCapacity) {
            static constexpr double kZeros[8] = {};
            push(kZeros, out + produced * m_channels);
            ++produced;
        }
        m_drained = true;
        return {0, produced, 0};
    }
    void reset() noexcept override {
        ++resetCalls;
        std::fill(m_delay.begin(), m_delay.end(), 0.0);
        m_pos = 0;
    }
    QString lastError() const override { return QStringLiteral("假的轉換器錯誤"); }

    std::atomic<int> outputFormatCalls{0};
    std::atomic<int> prepareCalls{0};
    std::atomic<int> processCalls{0};
    std::atomic<int> drainCalls{0};
    std::atomic<int> resetCalls{0};
    std::atomic<qint64> inputFrames{0};
    std::atomic<unsigned long> thread{0};
    /// process 呼叫這麼多次之後回報錯誤（-1 表示不出錯）。
    std::atomic<int> failAfter{-1};
    std::atomic<Failure> failure{Failure::Error};
    /// drain 回報錯誤。
    std::atomic<bool> failDrain{false};
    bool failPrepare = false;
    /// outputFormat 一律回來源取樣率的格式（不高於來源）。
    bool sameRateOutput = false;
    /// 輸出 32 位元浮點（預設 24-in-32 整數；T-194 驗證裝置不收浮點時的原因順序）。
    bool floatOutput = false;
    /// 第幾次（從 1 算）起 prepare 失敗；0 表示不失敗（接續時準備失敗用）。
    int failPrepareFrom = 0;
    AudioFormat lastInput;
    AudioFormat lastOutput;

private:
    /// 一個框進延遲線、吐出 latency 框之前進去的那一框。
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

    qint64 m_latency = 0;
    quint32 m_maxRate = 384000;
    int m_factor = 1;
    int m_channels = 2;
    std::vector<double> m_delay;
    qint64 m_pos = 0;
    bool m_drained = false;
};

/// 記錄的處理器：乘上固定增益，記下 prepareTrack 拿到的格式（看它排在轉換器前面還是後面）。
class RecordingProcessorFactory final : public IProcessorFactory {
public:
    RecordingProcessorFactory(QString reason, double gain)
        : m_reason(std::move(reason)), m_gain(gain) {}
    QString name() const override { return m_reason; }
    std::unique_ptr<IProcessor> create() override {
        ++created;
        return std::make_unique<Processor>(*this);
    }
    std::atomic<int> created{0};
    std::atomic<quint32> preparedRate{0};
    std::atomic<qint64> processedFrames{0};

private:
    class Processor final : public IProcessor {
    public:
        explicit Processor(RecordingProcessorFactory& owner) : m_owner(owner) {}
        void prepare(const AudioFormat& format) override { m_owner.preparedRate = format.rate; }
        bool isActive() const noexcept override { return true; }
        QString reason() const override { return m_owner.m_reason; }
        void process(double* samples, qint64 frames, int channels) noexcept override {
            for (qint64 i = 0; i < frames * channels; ++i) {
                samples[i] *= m_owner.m_gain;
            }
            m_owner.processedFrames += frames;
        }

    private:
        RecordingProcessorFactory& m_owner;
    };

    QString m_reason;
    double m_gain;
};

/// 裝置能力：44.1 與 48 kHz 兩族到 192 kHz。
inline DeviceCaps capsTo192() {
    DeviceCaps caps;
    caps.rates = {44100, 48000, 88200, 96000, 176400, 192000};
    caps.maxBits = 24;
    return caps;
}

/// 16 位元 pcm 的每個樣本（交錯）重複 factor 框、前面加 latency 框 0，對應 24-in-32 的期望值；
/// 和 out（24-in-32）比，回傳最大誤差（以 24 位元的最低位元計）。比對 frames 個輸出框。
inline qint64 worstRepeatError(const QByteArray& pcm16, int channels, int factor, qint64 latency,
                               const QByteArray& out, qint64 frames) {
    const AudioFormat in16 = pcmFormat(44100, 16);
    AudioFormat out24 = pcmFormat(44100, 24);
    qint64 worst = 0;
    const qint64 inFrames = pcm16.size() / (2 * channels);
    for (qint64 f = 0; f < frames; ++f) {
        const qint64 src = (f - latency) / factor;
        for (int ch = 0; ch < channels; ++ch) {
            const qint64 expected = f < latency || src >= inFrames
                                        ? 0
                                        : sampleAt(pcm16, in16, src * channels + ch) << 16;
            const qint64 got = sampleAt(out, out24, f * channels + ch);
            worst = std::max(worst, std::abs(got - expected) / lsb(out24));
        }
    }
    return worst;
}

} // namespace auralis::test
