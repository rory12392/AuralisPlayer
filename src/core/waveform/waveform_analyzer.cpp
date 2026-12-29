#include "waveform/waveform_analyzer.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <vector>

namespace auralis::core {

namespace {

/// 一次讀的樣本框數。
constexpr qint64 kReadFrames = 4096;
/// 實際長度和宣告的長度差超過 1/50 時不採用。
constexpr qint64 kLengthTolerance = 50;
/// DSD64 時一個視窗的框數（一框 32 個位元）：256 個位元約 91 微秒，夠短留得住節奏的起伏，
/// 又夠長把 DSD 本身的高頻雜訊平均掉。取樣率更高時等比例加長，時間不變。
constexpr qint64 kDsd64WindowFrames = 8;
constexpr quint32 kDsd64Rate = 2822400;

Error waveformError(const QString& message) {
    return Error{message, 0, QStringLiteral("analyzeWaveform")};
}

/// 活著的期間這條執行緒的 CPU 與磁碟都是背景優先權，不和解碼、音訊執行緒搶。
class BackgroundPriority {
public:
    BackgroundPriority()
        : m_active(SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) != 0) {}
    ~BackgroundPriority() {
        if (m_active) {
            SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_END);
        }
    }
    BackgroundPriority(const BackgroundPriority&) = delete;
    BackgroundPriority& operator=(const BackgroundPriority&) = delete;

private:
    bool m_active;
};

/// 一段 PCM 樣本（所有聲道）的峰值，0 到 1（浮點來源可以超過 1）。
float pcmPeak(const AudioFormat& format, const std::byte* data, qint64 frames) {
    const qint64 count = frames * format.channels;
    if (format.isFloat) {
        const auto* samples = reinterpret_cast<const float*>(data);
        float peak = 0.0F;
        for (qint64 i = 0; i < count; ++i) {
            // NaN 的比較是 false，不會變成峰值
            const float value = std::fabs(samples[i]);
            peak = value > peak ? value : peak;
        }
        return peak;
    }
    // 取最大與最小再比，不必處理「最小的負數沒有對應的正數」
    if (format.container == 16) {
        const auto* samples = reinterpret_cast<const std::int16_t*>(data);
        std::int16_t high = 0;
        std::int16_t low = 0;
        for (qint64 i = 0; i < count; ++i) {
            high = std::max(high, samples[i]);
            low = std::min(low, samples[i]);
        }
        return std::max(static_cast<float>(high), -static_cast<float>(low)) / 32768.0F;
    }
    const auto* samples = reinterpret_cast<const std::int32_t*>(data);
    std::int32_t high = 0;
    std::int32_t low = 0;
    for (qint64 i = 0; i < count; ++i) {
        high = std::max(high, samples[i]);
        low = std::min(low, samples[i]);
    }
    return std::max(static_cast<float>(high), -static_cast<float>(low)) / 2147483648.0F;
}

/// DSD：每個聲道數一個視窗裡的 1。視窗可以跨過呼叫的邊界。
class DsdPeak {
public:
    explicit DsdPeak(const AudioFormat& format)
        : m_ones(format.channels, 0),
          m_window(kDsd64WindowFrames * std::max<qint64>(1, format.dsdRate / kDsd64Rate)) {}

    float add(const std::byte* data, qint64 frames) {
        const auto* words = reinterpret_cast<const std::uint32_t*>(data);
        float peak = 0.0F;
        for (qint64 frame = 0; frame < frames; ++frame) {
            for (int& ones : m_ones) {
                ones += std::popcount(*words++);
            }
            if (++m_filled < m_window) {
                continue;
            }
            const auto bits = static_cast<float>(m_window * 32);
            for (int& ones : m_ones) {
                // 1 的比例 0.5 是靜音，0.25 與 0.75 是 0 dB
                peak = std::max(peak, std::fabs(static_cast<float>(ones) / bits - 0.5F) * 4.0F);
                ones = 0;
            }
            m_filled = 0;
        }
        return peak;
    }

private:
    std::vector<int> m_ones;
    qint64 m_window;
    qint64 m_filled = 0;
};

} // namespace

Result<QByteArray> analyzeWaveform(IAudioSource& source, const std::function<bool()>& cancelled) {
    const AudioFormat format = source.format();
    const qint64 total = source.lengthFrames();
    if (!format.isValid() || total <= 0) {
        return waveformError(QStringLiteral("不知道長度"));
    }
    const bool dsd = format.dsdRate > 0;
    const qint64 framesPerSecond = dsd ? format.dsdRate / 32 : format.rate;
    const int frameBytes = format.bytesPerFrame();
    std::vector<std::byte> buffer(static_cast<std::size_t>(kReadFrames * frameBytes));
    std::array<float, kWaveformPoints> peaks{};
    DsdPeak dsdPeak(format);

    qint64 done = 0;
    bool ended = false;
    while (!ended) {
        if (cancelled()) {
            return QByteArray();
        }
        const BackgroundPriority background;
        for (const qint64 until = done + framesPerSecond / 2; done < until;) {
            const auto read = source.read(buffer.data(), kReadFrames);
            if (!read) {
                return read.error();
            }
            if (read.value() == 0) {
                ended = true;
                break;
            }
            // 一塊可能跨過幾個點，照點的邊界切開；超過宣告長度的尾巴算進最後一點
            for (qint64 offset = 0; offset < read.value();) {
                const qint64 frame = done + offset;
                const qint64 point =
                    std::min<qint64>(frame * kWaveformPoints / total, kWaveformPoints - 1);
                const qint64 pointEnd =
                    point == kWaveformPoints - 1
                        ? done + read.value()
                        : ((point + 1) * total + kWaveformPoints - 1) / kWaveformPoints;
                const qint64 count = std::min(read.value() - offset, pointEnd - frame);
                const std::byte* data = buffer.data() + offset * frameBytes;
                float& peak = peaks[static_cast<std::size_t>(point)];
                peak =
                    std::max(peak, dsd ? dsdPeak.add(data, count) : pcmPeak(format, data, count));
                offset += count;
            }
            done += read.value();
        }
    }
    if (std::abs(done - total) * kLengthTolerance > total) {
        return waveformError(QStringLiteral("實際長度 %1 和檔案寫的 %2 不同").arg(done).arg(total));
    }

    QByteArray result(kWaveformPoints, Qt::Uninitialized);
    for (int i = 0; i < kWaveformPoints; ++i) {
        const float value = std::min(peaks[static_cast<std::size_t>(i)], 1.0F);
        result[i] = static_cast<char>(static_cast<unsigned char>(std::lround(value * 255.0F)));
    }
    return result;
}

} // namespace auralis::core
