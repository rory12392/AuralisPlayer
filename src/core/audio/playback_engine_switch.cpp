// 播放引擎的換格式（AC-05-3）：下一首的輸出格式不同時，排空緩衝、送短靜音、重開裝置、
// 寫入短靜音後接著播。從 playback_engine_tracks.cpp 拆出（T-129），都在解碼執行緒呼叫。
#include "audio/playback_engine.h"

#include <algorithm>
#include <cstring>

namespace auralis::core {

namespace {

/// 換格式時頭尾各送多少毫秒的數位靜音：關裝置前確定裝置已經在送靜音、重開後 DAC 鎖定新取樣率時
/// 也是靜音，切換處不會有爆音（AC-05-3）。
constexpr int kSwitchSilenceMs = 50;

} // namespace

bool PlaybackEngine::switchOutput() {
    const auto stopRequested = [this] {
        return m_stopDecoding.load(std::memory_order_acquire);
    };
    // 1. 排空：讓裝置把這首剩下的資料送完，之後 render 補的都是靜音（刻意排空，不算欠載）。
    // DSD 先經包裝器寫一段靜音碼：有濾波狀態的包裝器（轉 PCM）要再餵濾波器長度的資料，
    // 曲目最後一段才推得出來，不會被 render 補的靜音取代（50 ms 遠大於濾波器長度）
    m_switching.store(true, std::memory_order_release);
    if (m_activeDsdSink && !writeSilence(kSwitchSilenceMs)) {
        return true;
    }
    while (m_ring->readable() > 0) {
        if (stopRequested()) {
            return true;
        }
        std::this_thread::sleep_for(kFullWait);
    }
    // 2. 再送一段靜音，確定裝置緩衝裡已經全是靜音才停，不會在有聲音的地方被切斷
    const qint64 silence = framesPerSecond(m_status.outputFormat) * kSwitchSilenceMs / 1000;
    const qint64 base = m_paddedFrames.load(std::memory_order_acquire);
    while (m_paddedFrames.load(std::memory_order_acquire) - base < silence) {
        if (stopRequested()) {
            return true;
        }
        std::this_thread::sleep_for(kFullWait);
    }
    m_backend->stop();
    m_backend->close();

    // 3. 以下一首的格式重開裝置；開不了時回報是哪一首（種類看後端的 lastErrorKind()）
    m_reopenPending = false;
    EngineTrack next = std::move(*m_next);
    m_next.reset();
    const auto fail = [this, token = next.token](Error error) {
        const std::lock_guard lock(m_stateMutex);
        m_marks.assign(1, TrackMark{token, 0});
        m_renderedFrames.store(0, std::memory_order_relaxed);
        // 後端沒在跑，換成空的緩衝讓 isFinished() 成立
        m_ring = std::make_unique<RingBuffer>(1);
        m_error = std::move(error);
        return false;
    };
    auto opened = openOutput(next.source->format(), next.track, *m_backend);
    if (!opened) {
        return fail(opened.error());
    }
    {
        const std::lock_guard lock(m_stateMutex);
        m_marks.clear();
        m_renderedFrames.store(0, std::memory_order_relaxed);
    }
    m_writtenFrames = 0;
    m_gainSettledAt = 0;
    m_processedUntil = 0;

    // 4. 新裝置先送一段靜音，再接下一首；先填滿緩衝才啟動
    writeSilence(kSwitchSilenceMs);
    auto begun = beginTrack(std::move(next));
    if (!begun) {
        return fail(begun.error());
    }
    bool more = true;
    while (more && canProduce()) {
        more = produceChunk();
    }
    // 轉換器出錯（開裝置時準備失敗、預填中出錯）時不恢復欠載計數：之後補的靜音是等上層重開
    m_switching.store(m_converterFailed.load(std::memory_order_acquire), std::memory_order_release);
    auto started = m_backend->start(*this);
    if (!started) {
        return fail(started.error());
    }
    return more;
}

bool PlaybackEngine::writeSilence(int milliseconds) {
    // PCM 的數位靜音是 0；DSD 的靜音位元組是 0x69，交給包裝器轉成它的靜音封包（例：DoP）。
    // PCM 直接寫輸出格式（經轉換器時和來源不同），DSD 寫來源格式再經包裝器
    const AudioFormat& format = m_activeDsdSink ? m_status.sourceFormat : m_status.outputFormat;
    const qint64 total = framesPerSecond(format) * milliseconds / 1000;
    const qint64 chunk = std::min<qint64>(kChunkFrames, static_cast<qint64>(m_readBuffer.size()) /
                                                            std::max(1, format.bytesPerFrame()));
    std::memset(m_readBuffer.data(), m_activeDsdSink ? 0x69 : 0, m_readBuffer.size());
    for (qint64 done = 0; done < total;) {
        // 緩衝還有這首的資料時（換格式排空前）等裝置送出空間
        while (!hasRoomForChunk()) {
            if (m_stopDecoding.load(std::memory_order_acquire)) {
                return false;
            }
            std::this_thread::sleep_for(kFullWait);
        }
        const qint64 frames = std::min(chunk, total - done);
        if (m_activeDsdSink) {
            const qint64 out =
                m_activeDsdSink->convert(m_readBuffer.data(), frames, m_dsdBuffer.data());
            writeToRing(m_dsdBuffer.data(), out);
        } else {
            writeToRing(m_readBuffer.data(), frames);
        }
        done += frames;
    }
    return true;
}

} // namespace auralis::core
