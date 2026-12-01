#pragma once

#include <auralis/audio_format.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace auralis::core {

/// 停止前的淡出（AC-20-3、AC-21-6）：音訊執行緒把從緩衝讀出的 PCM 乘上線性下降到 0 的增益，
/// 降到 0 之後只送靜音。request() 在非即時執行緒呼叫（設定先寫好，再以 release 送出要求），
/// active()、apply() 在即時路徑：不配置、不加鎖、不 I/O。
class RenderFade {
public:
    /// 準備 format 的 frames 框淡出並送出要求；fadeable 為 false（DoP、原生 DSD：任何增益都會把
    /// 位元流變成噪音）時不淡出，直接當成已經降到 0。
    void request(const AudioFormat& format, qint64 frames, bool fadeable) noexcept {
        m_format = format;
        m_total = fadeable && frames > 0 ? frames : 0;
        m_position = 0;
        m_done.store(m_total == 0, std::memory_order_relaxed);
        m_active.store(true, std::memory_order_release);
    }
    /// 撤銷（停止之後、下一次播放前；音訊執行緒沒在跑）。
    void clear() noexcept {
        m_active.store(false, std::memory_order_relaxed);
        m_done.store(false, std::memory_order_relaxed);
    }
    bool active() const noexcept { return m_active.load(std::memory_order_acquire); }
    /// 已經降到 0：之後緩衝裡剩下的不再送出。
    bool done() const noexcept { return m_done.load(std::memory_order_acquire); }

    /// 即時路徑：data 是剛從緩衝讀出的 frames 框（輸出格式），原地套用淡出；降到 0 之後的框寫成 0。
    void apply(std::byte* data, qint64 frames) noexcept {
        const int channels = m_format.channels;
        const int frameBytes = m_format.bytesPerFrame();
        for (qint64 f = 0; f < frames; ++f) {
            std::byte* frame = data + f * frameBytes;
            if (m_position >= m_total) {
                std::memset(frame, 0, static_cast<std::size_t>(frameBytes));
                continue;
            }
            ++m_position;
            const double gain =
                1.0 - static_cast<double>(m_position) / static_cast<double>(m_total);
            for (int ch = 0; ch < channels; ++ch) {
                scale(frame, ch, gain);
            }
        }
        if (m_position >= m_total) {
            m_done.store(true, std::memory_order_release);
        }
    }

private:
    void scale(std::byte* frame, int channel, double gain) const noexcept {
        if (m_format.isFloat) {
            float value = 0;
            std::memcpy(&value, frame + channel * 4, sizeof(value));
            value = static_cast<float>(value * gain);
            std::memcpy(frame + channel * 4, &value, sizeof(value));
        } else if (m_format.container == 16) {
            qint16 value = 0;
            std::memcpy(&value, frame + channel * 2, sizeof(value));
            value = static_cast<qint16>(std::lround(value * gain));
            std::memcpy(frame + channel * 2, &value, sizeof(value));
        } else {
            // 32 位元容器（24 位元左對齊）：乘完清掉有效位元以下的位元，格式照舊
            qint32 value = 0;
            std::memcpy(&value, frame + channel * 4, sizeof(value));
            const auto mask = static_cast<qint32>(~((qint64{1} << (32 - m_format.bits)) - 1));
            value = static_cast<qint32>(std::lround(value * gain)) & mask;
            std::memcpy(frame + channel * 4, &value, sizeof(value));
        }
    }

    // 以下在 request() 寫好、即時路徑讀（m_position 只有音訊執行緒改）
    AudioFormat m_format;
    qint64 m_total = 0;
    qint64 m_position = 0;
    std::atomic<bool> m_active{false};
    std::atomic<bool> m_done{false};
};

} // namespace auralis::core
