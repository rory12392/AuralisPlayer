// 播放引擎的音量（AC-02-7）：播放中改音量時，把緩衝裡還沒送出的資料收回來用新音量重做
// （和處理器設定共用的重做在 playback_engine_redo.cpp），不重開裝置、不等整個緩衝播完。
// 解碼執行緒（setVolume() 是呼叫端的執行緒）。DSD 轉 PCM 時音量接在包裝器之後（T-87）。
#include "audio/playback_engine.h"

#include <algorithm>
#include <cstring>

namespace auralis::core {

bool PlaybackEngine::prepareDsdVolume(const AudioFormat& outputFormat, qint64 outputChunkFrames) {
    // DoP 與原生 DSD 送的是位元流本身，任何增益都會把它變成噪音；轉 PCM 的輸出是一般 PCM，
    // 音量接在包裝器之後（使用者決定；轉 PCM 本身的增益維持 0 dB）
    if (!m_dsdSink->convertsToPcm() || outputFormat.dsdRate != 0 || outputFormat.rate == 0) {
        return false;
    }
    m_volume.prepare(outputFormat);
    m_floatBuffer.assign(static_cast<std::size_t>(outputChunkFrames * outputFormat.channels), 0.0);
    return true;
}

void PlaybackEngine::produceDsdChunk(qint64 frames) {
    const qint64 out = m_activeDsdSink->convert(m_readBuffer.data(), frames, m_dsdBuffer.data());
    const AudioFormat& format = m_status.outputFormat;
    // volumeAvailable 只有轉 PCM 時成立：處理器（ReplayGain 除外）與音量都接在包裝器之後，
    // DoP、原生 DSD 的位元流原封不動
    bool anyActive = false;
    for (const auto& processor : m_processors) {
        anyActive = anyActive || processor->isActive();
    }
    if (m_status.volumeAvailable && m_volume.isMuted()) {
        // 0%：數位靜音（全 0，不加抖動）
        std::memset(m_dsdBuffer.data(), 0, static_cast<std::size_t>(out * format.bytesPerFrame()));
    } else if (m_status.volumeAvailable && (anyActive || m_volume.isActive())) {
        // 和 PCM 曲目同一套：64 位元浮點處理後以 TPDF 抖動轉回包裝器輸出的位元深度。
        // 不重做緩衝（音源與包裝器的濾波狀態移不回去），所以不記增益穩定的位置
        toDouble(m_dsdBuffer.data(), format, out, m_floatBuffer.data());
        for (const auto& processor : m_processors) {
            if (processor->isActive()) {
                processor->process(m_floatBuffer.data(), out, format.channels);
            }
        }
        if (m_volume.isActive()) {
            m_volume.process(m_floatBuffer.data(), out, format.channels);
        }
        fromDouble(m_floatBuffer.data(), format, out, m_dsdBuffer.data(), m_dither);
    }
    writeToRing(m_dsdBuffer.data(), out);
}

void PlaybackEngine::setVolume(int percent) noexcept {
    m_volume.setPercent(percent);
    m_requests.volumeDirty.store(true, std::memory_order_release);
}

} // namespace auralis::core
