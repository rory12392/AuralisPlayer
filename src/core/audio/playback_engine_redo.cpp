// 播放引擎的緩衝重做（AC-02-7 音量、AC-21-6 處理器設定）：設定在播放中改變時，把緩衝裡還沒送出的
// 資料從尾端收回，音源移回去用新設定重做，不重開裝置、不等整個緩衝（解碼超前的長度）播完。音量與處理器
// 共用這一套。serveUnwrite() 在即時音訊執行緒，其他在解碼執行緒。
#include "audio/playback_engine.h"

#include <algorithm>
#include <cstring>

namespace auralis::core {

bool PlaybackEngine::redoNeedsRestart() const {
    const std::lock_guard lock(m_stateMutex);
    // DSD 曲目只有轉 PCM 時能調音量（DoP、原生 DSD 不經處理器），用它分辨轉 PCM
    return m_status.rate.state == RateConversionStatus::State::Converting ||
           m_status.rate.state == RateConversionStatus::State::ToDsd ||
           (m_status.sourceFormat.dsdRate != 0 && m_status.volumeAvailable);
}

bool PlaybackEngine::redoBuffer(bool volume) {
    if (volume) {
        // 從這裡起寫進緩衝的區塊都往新音量過渡；斜坡的起點就是下面收回之後的接續處
        m_volume.latch();
    }
    // 只收回目前解碼的這首（上一首的音源已經關了）、而且是增益已經穩定之後寫的部分：
    // 留下的最後一個樣本用的增益就是處理器現在的增益，接續處才連續
    const qint64 maxFrames =
        m_writtenFrames - std::max(m_redo.trackWriteStart, m_redo.gainSettledAt);
    // DSD 包裝器（轉 PCM）與轉換器的濾波狀態移不回去：不重做。音量約緩衝長度後聽得到；
    // 處理器的要求由上層從目前位置重開（redoNeedsRestart）；DSD 直通本來就不經處理器
    if (m_activeDsdSink || m_rate.converting || maxFrames <= 0) {
        return true;
    }
    // 音訊執行緒收回之後，同一次呼叫就會取走一個裝置緩衝；裝置緩衝很大時再多留一個，
    // 解碼執行緒才來得及重做，不會欠載
    const qint64 keep =
        std::max(framesPerSecond(m_status.outputFormat) * kRedoKeepMs / 1000,
                 kDeviceBuffers * m_maxRenderFrames.load(std::memory_order_relaxed));
    m_requests.unwriteKeep.store(keep, std::memory_order_relaxed);
    m_requests.unwriteMax.store(maxFrames, std::memory_order_relaxed);
    m_requests.unwrite.store(true, std::memory_order_release);
    // 寫入位置由音訊執行緒往回移，這段時間這裡不寫緩衝
    while (m_requests.unwrite.load(std::memory_order_acquire)) {
        if (m_stopDecoding.load(std::memory_order_acquire)) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const qint64 dropped = m_requests.unwritten.load(std::memory_order_relaxed);
    if (dropped <= 0) {
        return true;
    }
    m_level.recording = false; // 刻意收回到只剩 keep：重新填滿才恢復記錄最低水位
    // 音源移回收回的那一段的開頭；seek 之後的樣本和從頭解碼相同，所以重做的只有設定不同
    const qint64 target = m_segment.sourceFrame - dropped;
    const qint64 junction = m_writtenFrames - dropped;
    // 處理器參與（收回的舊資料處理過，或現在有處理器作用）時，處理器的濾波歷史停在緩衝尾端，
    // 直接接上會在接續處跳變：先空跑一小段把歷史帶回來，接續處再從舊資料交叉淡化過去。
    // 只有音量時不用（音量沒有歷史，斜坡從目前的增益出發本來就連續）
    bool anyActive = false;
    for (const auto& processor : m_processors) {
        anyActive = anyActive || processor->isActive();
    }
    const bool blend = anyActive || m_redo.processedUntil > junction;
    // 上一次重做的淡化還沒做完時，它的舊資料已經不在接續處：放棄
    m_redo.fadeFrames = 0;
    if (blend) {
        m_redo.fadeFrames = std::min<qint64>(dropped, static_cast<qint64>(m_redo.fadeOld.size()) /
                                                          m_outputFrameBytes);
        m_redo.fadePos = 0;
        m_ring->peekUnwritten(m_redo.fadeOld.data(),
                              static_cast<std::size_t>(m_redo.fadeFrames * m_outputFrameBytes));
    }
    const qint64 preroll = framesPerSecond(m_status.sourceFormat) * kRedoPrerollMs / 1000;
    const qint64 from = blend ? std::max<qint64>(0, target - preroll) : target;
    auto sought = m_source->seek(from);
    if (!sought) {
        m_error = sought.error();
        return false;
    }
    if (from < target && !prerollProcessors(from, target)) {
        return false;
    }
    m_segment.sourceFrame = target;
    m_writtenFrames = junction;
    m_monitor.rewind(junction);
    m_redo.processedUntil = std::min(m_redo.processedUntil, junction);
    if (m_segment.left >= 0) {
        m_segment.left += dropped;
    }
    if (m_segment.expectedLeft >= 0) {
        m_segment.expectedLeft += dropped;
    }
    // 這首原本已經讀到結尾、等著換格式重開裝置或等下一首準備時：收回的部分讀完會再標記一次
    m_reopenPending = false;
    m_awaitingNext = false;
    return true;
}

bool PlaybackEngine::prerollProcessors(qint64 from, qint64 to) {
    const AudioFormat& format = m_status.sourceFormat;
    qint64 at = from;
    while (at < to) {
        auto read = m_source->read(m_readBuffer.data(), std::min(kChunkFrames, to - at));
        if (!read) {
            m_error = read.error();
            return false;
        }
        const qint64 frames = read.value();
        if (frames <= 0) {
            break;
        }
        toDouble(m_readBuffer.data(), format, frames, m_floatBuffer.data());
        for (const auto& processor : m_processors) {
            if (processor->isActive()) {
                processor->process(m_floatBuffer.data(), frames, format.channels);
            }
        }
        at += frames;
    }
    if (at != to) {
        // 讀到的比預期少（不該發生）：直接移到接續處，交叉淡化照樣蓋過接續處
        auto sought = m_source->seek(to);
        if (!sought) {
            m_error = sought.error();
            return false;
        }
    }
    return true;
}

void PlaybackEngine::blendRedo(std::byte* data, qint64 frames) {
    const AudioFormat& format = m_status.outputFormat;
    const qint64 n = std::min(frames, m_redo.fadeFrames - m_redo.fadePos);
    const std::byte* old = m_redo.fadeOld.data() + m_redo.fadePos * m_outputFrameBytes;
    // 新舊逐位元相同（處理器都不作用、設定沒變）時原樣送出：不讓抖動破壞位元完美
    if (std::memcmp(old, data, static_cast<std::size_t>(n * m_outputFrameBytes)) != 0) {
        double* from = m_redo.fadeFloat.data();
        double* to = from + m_redo.fadeFloat.size() / 2;
        toDouble(old, format, n, from);
        toDouble(data, format, n, to);
        const double total = static_cast<double>(m_redo.fadeFrames);
        for (qint64 frame = 0; frame < n; ++frame) {
            const double t = static_cast<double>(m_redo.fadePos + frame + 1) / total;
            for (int ch = 0; ch < format.channels; ++ch) {
                const qint64 i = frame * format.channels + ch;
                to[i] = from[i] + (to[i] - from[i]) * t;
            }
        }
        fromDouble(to, format, n, data, m_dither);
    }
    m_redo.fadePos += n;
}

void PlaybackEngine::serveUnwrite() noexcept {
    // 即時路徑：只碰環形緩衝與原子變數
    const qint64 readable = static_cast<qint64>(m_ring->readable()) / m_outputFrameBytes;
    qint64 drop = readable - m_requests.unwriteKeep.load(std::memory_order_relaxed);
    const qint64 most = m_requests.unwriteMax.load(std::memory_order_relaxed);
    drop = drop > most ? most : drop;
    if (drop > 0) {
        m_ring->unwrite(static_cast<std::size_t>(drop * m_outputFrameBytes));
    } else {
        drop = 0;
    }
    m_requests.unwritten.store(drop, std::memory_order_relaxed);
    m_requests.unwrite.store(false, std::memory_order_release);
}

} // namespace auralis::core
