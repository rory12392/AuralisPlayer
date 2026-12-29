// 播放引擎的狀態與快照（US-37 AC-37-4、US-32 AC-32-6）：聽到的那首的狀態、訊號路徑的六段、
// 緩衝水位與最低水位。
// 最低水位在解碼執行緒寫入環形緩衝之前量（低點一定出現在寫入之前），即時音訊執行緒不參與。
#include "audio/playback_engine_snapshot.h"

#include "audio/playback_engine.h"

#include <QCoreApplication>

#include <algorithm>

namespace auralis::core {

void fillSignalPath(PlaybackSnapshot& snapshot, const PlaybackEngineStatus& status) {
    using State = RateConversionStatus::State;
    const bool dsdToPcm = !status.dsdReason.isEmpty();
    auto& path = snapshot.path;
    path[PlaybackSnapshot::Source] = {false, status.sourceFormat, {}};

    AudioFormat format = dsdToPcm ? status.outputFormat : status.sourceFormat;
    const bool remodulated = status.rate.state == State::DsdRemodulated;
    if (remodulated) {
        // DSD 重新調變：解碼段先把 DSD 轉成浮點 PCM，處理器接在它之後（AC-31-2）
        format =
            AudioFormat{status.rate.intermediateRate, 32, 32, status.sourceFormat.channels, true};
        path[PlaybackSnapshot::Decode] = {
            false, format, QCoreApplication::translate("PlaybackEngine", "DSD 轉 PCM")};
    } else {
        path[PlaybackSnapshot::Decode] = {!dsdToPcm, format, status.dsdReason};
    }
    path[PlaybackSnapshot::Dsp] = {status.processors.isEmpty(), format,
                                   status.processors.join(QStringLiteral("、"))};

    const bool converting = status.rate.state == State::Converting;
    if (converting) {
        format = status.outputFormat;
    }
    path[PlaybackSnapshot::RateConversion] = {!converting, format,
                                              converting ? status.rateDetail : QString()};

    const bool modulating = remodulated || status.rate.state == State::ToDsd;
    if (modulating) {
        // 轉換器輸出的 DSD（包成 DoP 之前）；排法固定，見 AudioFormat 與 DsdFormat
        format = AudioFormat{0, 1, 32, status.sourceFormat.channels, false, status.rate.outputRate};
    }
    path[PlaybackSnapshot::Modulation] = {!modulating, format,
                                          modulating ? status.rateDetail : QString()};
    path[PlaybackSnapshot::Output] = {false, status.deviceFormat, status.backend};

    snapshot.processors = status.processors;
    snapshot.bitPerfect = status.bitPerfect;
    snapshot.reasons = status.reasons;
}

PlaybackEngine::Status PlaybackEngine::heardStatus() const {
    // 跳轉還沒處理時也對：seek() 只在聽到的就是正在解碼的那首時成立，標記在那之後才會變
    const TrackMark* heard = heardMark(m_renderedFrames.load(std::memory_order_relaxed));
    Status status = heard ? heard->status : m_status;
    const qint64 frames = m_maxRenderFrames.load(std::memory_order_relaxed);
    if (status.deviceBufferMs < 0 && frames > 0) {
        // 後端不知道自己的緩衝（ASIO、外掛）：裝置一次要的量就是一個緩衝
        status.deviceBufferMs = static_cast<double>(frames) * 1000.0 /
                                static_cast<double>(framesPerSecond(status.outputFormat));
    }
    if (!heard || !heard->decoded) {
        status.processors = activeProcessors();
    }
    return status;
}

QStringList PlaybackEngine::activeProcessors() const {
    QStringList reasons;
    for (const auto& processor : m_processors) {
        if (processor->isActive()) {
            reasons.append(processor->reason());
        }
    }
    return reasons;
}

PlaybackEngine::Status PlaybackEngine::status() const {
    const std::lock_guard lock(m_stateMutex);
    Status status = heardStatus();
    // 說明照實際處理順序（T-194）：DSD 轉 PCM（處理器之前）→ 處理器 → 取樣率轉換 → 音量 →
    // 輸出端（浮點轉整數、共享模式）
    status.reasons.clear();
    if (!status.dsdReason.isEmpty()) {
        status.reasons.append(status.dsdReason);
    }
    // DSD 重新調變：三個速率寫成一項，從 DSD 轉 PCM 開始，所以排在處理器之前（AC-31-2）
    const bool remodulated = status.rate.state == RateConversionStatus::State::DsdRemodulated;
    if (remodulated) {
        status.reasons.append(status.rateReason);
    }
    status.reasons.append(status.processors);
    status.bitPerfect = status.reasons.isEmpty() && status.pathReasons.isEmpty();
    // 處理順序：處理器 → 取樣率轉換 → 音量（AC-21-7），說明也照這個順序；
    // 調變成 DSD 時音量在轉換器之前（AC-28-4）
    const bool volumeFirst = status.rate.state == RateConversionStatus::State::ToDsd;
    if (!status.rateReason.isEmpty() && !volumeFirst && !remodulated) {
        status.bitPerfect = false;
        status.reasons.append(status.rateReason);
    }
    // 音量照使用者的設定回報（改回 100% 時增益還要約 30 毫秒才回到 1.0，那一小段不另外顯示）
    if (status.volumeAvailable) {
        status.volumeAt = status.reasons.size();
    }
    if (status.volumeAvailable && m_volume.percent() != 100) {
        status.bitPerfect = false;
        status.volumeReason = m_volume.reason();
        status.reasons.append(status.volumeReason);
    }
    if (!status.rateReason.isEmpty() && volumeFirst) {
        status.bitPerfect = false;
        status.reasons.append(status.rateReason);
    }
    status.reasons.append(status.pathReasons);
    return status;
}

void PlaybackEngine::replaceRing(std::unique_ptr<RingBuffer> ring, const Status& status,
                                 qint64 outputChunkFrames) {
    const qint64 fps = framesPerSecond(status.outputFormat);
    const qint64 sourceFps = framesPerSecond(status.sourceFormat);
    // 有 outputChunkFrames 的空間才寫，寫進的是一個來源區塊轉出來的量：
    // 兩者的差是填不到的（轉換器與包裝器留的餘量）
    const qint64 written = sourceFps > 0 ? kChunkFrames * fps / sourceFps : outputChunkFrames;
    const qint64 full = static_cast<qint64>(ring->capacity()) / m_outputFrameBytes -
                        std::max<qint64>(0, outputChunkFrames - written);
    const std::lock_guard lock(m_stateMutex);
    m_ring.swap(ring);
    m_status = status;
    m_level.frameBytes = m_outputFrameBytes;
    m_level.framesPerSecond = fps;
    m_level.fullFrames = full;
}

void PlaybackEngine::recordLevel() noexcept {
    if (!m_level.recording || m_level.framesPerSecond <= 0) {
        return;
    }
    // 播放中只有這條執行緒換緩衝與單位，這裡讀不用拿鎖
    const qint64 frames =
        std::min(static_cast<qint64>(m_ring->readable()) / m_level.frameBytes, m_level.fullFrames);
    const qint64 us = frames * 1000000 / m_level.framesPerSecond;
    // takeLowestBufferMs() 可能同時取走並清成 -1，所以用比較後交換
    qint64 lowest = m_level.lowestUs.load(std::memory_order_relaxed);
    while ((lowest < 0 || us < lowest) &&
           !m_level.lowestUs.compare_exchange_weak(lowest, us, std::memory_order_relaxed)) {
    }
}

PlaybackEngine::BufferLevel PlaybackEngine::bufferLevel() const {
    const std::lock_guard lock(m_stateMutex);
    if (!m_ring || m_level.framesPerSecond <= 0) {
        return {};
    }
    // 讀寫位置不是同時讀到的（這裡不是生產者也不是消費者），差值可能短暫超出範圍；
    // 轉換器一次吐出比平常多的量時也會略高於「滿」。都限制在 0 到「滿」之間
    const qint64 frames = std::clamp<qint64>(
        static_cast<qint64>(m_ring->readable()) / m_level.frameBytes, 0, m_level.fullFrames);
    const auto fps = static_cast<double>(m_level.framesPerSecond);
    return {static_cast<double>(frames) * 1000.0 / fps,
            static_cast<double>(m_level.fullFrames) * 1000.0 / fps};
}

double PlaybackEngine::takeLowestBufferMs() noexcept {
    const qint64 us = m_level.lowestUs.exchange(-1, std::memory_order_relaxed);
    return us < 0 ? -1.0 : static_cast<double>(us) / 1000.0;
}

} // namespace auralis::core
