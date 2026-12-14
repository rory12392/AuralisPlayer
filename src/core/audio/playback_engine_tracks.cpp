// 播放引擎的曲目接續（US-05）：預開下一首、同格式無縫接續、區段、位置與跳轉
// （換格式時的靜音切換在 playback_engine_switch.cpp）。
// 除了 setNextTrackProvider() 與 position()，這裡的函式都在解碼執行緒（或 play() 先填緩衝時）呼叫。
#include "audio/playback_engine.h"

#include <algorithm>

namespace auralis::core {

void PlaybackEngine::setNextTrackProvider(NextTrackProvider* provider) noexcept {
    m_provider.store(provider, std::memory_order_release);
}

PlaybackEngine::Position PlaybackEngine::position() const {
    const std::lock_guard lock(m_stateMutex);
    const qint64 rendered = m_renderedFrames.load(std::memory_order_relaxed);
    // 送進裝置的資料已經越過哪一首的開始位置，正在聽的就是那一首
    Position position;
    if (m_seekInFlight) {
        position.token = m_seekToken.load(std::memory_order_relaxed);
        position.frames = toOutputFrames(m_seekFrame.load(std::memory_order_relaxed));
        return position;
    }
    if (m_marks.empty()) {
        return position;
    }
    const TrackMark* current = &m_marks.front();
    for (const TrackMark& mark : m_marks) {
        if (mark.start > rendered) {
            break;
        }
        current = &mark;
    }
    position.token = current->token;
    position.frames = std::max<qint64>(0, rendered - current->start);
    return position;
}

bool PlaybackEngine::prefill(const std::function<bool()>& cancelled) {
    bool more = true;
    m_prefill = Prefill::Filling;
    // 開始播放的要求被取代時停在區塊之間，不再讀檔（play() 接著停止並回報取消）
    while (more && m_prefill == Prefill::Filling && canProduce() && !(cancelled && cancelled())) {
        more = produceChunk();
    }
    if (m_prefill == Prefill::Filling) {
        m_prefill = Prefill::Off;
    }
    if (!more) {
        finishDecoding(m_error);
    }
    return more;
}

void PlaybackEngine::prefetchNext() {
    if (m_askedNext) {
        return;
    }
    m_askedNext = true;
    NextTrackProvider* provider = m_provider.load(std::memory_order_acquire);
    if (!provider) {
        return;
    }
    // 最後一個標記就是正在解碼的這首（撤回後再問時也是同一首）
    m_next = provider->nextTrackAfter(m_marks.empty() ? 0 : m_marks.back().token);
    if (m_next && !m_next->source) {
        m_next.reset();
    }
    // 下一首的輸出格式在預開時就決定（有轉換器時問它；DSD 照來源格式比對）
    m_nextPlan = {};
    if (m_next) {
        const AudioFormat format = m_next->source->format();
        m_nextPlan = DsdFormat::from(format).isValid() ? OutputPlan{format} : planOutput(format);
    }
}

bool PlaybackEngine::advanceSource() {
    prefetchNext();
    // 預填中要 drain：後端還沒在送，尾巴可能比緩衝剩下的空間長（長延遲），交給解碼執行緒
    const auto deferDrain = [this] {
        if (m_prefill != Prefill::Filling) {
            return false;
        }
        m_prefill = Prefill::EndReached;
        return true;
    };
    if (!m_next) {
        // 播完了：推出轉換器裡剩下的樣本（曲尾的群延遲）再結束
        if (m_converting) {
            if (deferDrain()) {
                return true;
            }
            drainConverter();
        }
        return false;
    }
    const AudioFormat format = m_next->source->format();
    // DSD 路徑：DSD 曲目（音源是 DSD）；調變成 DSD 的 PCM 曲目照 PCM（經轉換器）接續
    const bool dsd = (m_activeDsdSink && !m_converting) || DsdFormat::from(format).isValid();
    // 同一個裝置接著播：DSD 看來源格式；PCM 看決定好的輸出格式（經轉換器時來源可以不同；
    // 調變成 DSD 時比轉換器輸出的 DSD 格式）
    const bool sameDevice =
        dsd ? format == m_status.sourceFormat
            : m_nextPlan.output == (m_activeDsdSink ? m_dsdOutput : m_status.outputFormat);
    // 同輸出格式、同來源格式、都經轉換器：保留濾波狀態直接接續（無縫，AC-20-4）
    const bool keepConverter =
        sameDevice && m_converting && m_nextPlan.convert && format == m_status.sourceFormat;
    if (m_converting && !keepConverter && deferDrain()) {
        return true;
    }
    if (m_converting && !keepConverter && !drainConverter()) {
        return true; // 出錯（等上層重開）或要求停止
    }
    if (!sameDevice) {
        // 格式不同：等緩衝裡的這首送完再重開裝置（decodeLoop → switchOutput）。
        // m_converting 留著：緩衝裡的這首是轉換過的，等著重開的空窗裡重做、跳轉都照轉換的路徑；
        // 重開時 openOutput() 依下一首重設
        m_reopenPending = true;
        return true;
    }
    OutputPlan plan = m_nextPlan;
    if (!dsd && !keepConverter) {
        m_converting = plan.convert && startConverter(format, plan.output);
        if (m_converterFailed.load(std::memory_order_acquire)) {
            return true; // 準備失敗：等上層重開（這時的輸出格式已經是轉換後的）
        }
    }
    if (!(format == m_status.sourceFormat)) {
        // 經轉換器時來源格式可以不同：讀檔的緩衝照新的來源格式
        m_readBuffer.assign(static_cast<std::size_t>(kChunkFrames * format.bytesPerFrame()),
                            std::byte{0});
    }
    // 在同一個裝置上緊接著寫進緩衝。處理器每首一個新實例（註冊的變更從下一首起作用）
    if (dsd) {
        replaceProcessors(m_status.outputFormat, m_next->track, true, m_status.volumeAvailable);
    } else {
        replaceProcessors(format, m_next->track, false, false);
    }
    {
        const std::lock_guard lock(m_stateMutex);
        m_status.sourceFormat = format;
        if (!dsd) {
            applyPlan(m_status, plan);
        }
    }
    EngineTrack next = std::move(*m_next);
    m_next.reset();
    auto begun = beginTrack(std::move(next));
    if (!begun) {
        m_error = begun.error();
        return false;
    }
    return true;
}

Result<bool> PlaybackEngine::beginTrack(EngineTrack track) {
    const qint64 offset = std::max<qint64>(0, track.offsetFrame);
    {
        const std::lock_guard lock(m_stateMutex);
        // 已經聽完的曲目不用再記
        const qint64 rendered = m_renderedFrames.load(std::memory_order_relaxed);
        while (m_marks.size() > 1 && m_marks[1].start <= rendered) {
            m_marks.pop_front();
        }
        // 從中間開始時，位置一開始就是 offset（從區段起點算）；經轉換器時第一個樣本晚
        // latencyFrames() 才出現在輸出裡
        const qint64 latency = converterLatency();
        m_marks.push_back(
            TrackMark{track.token, m_writtenFrames - toOutputFrames(offset) + latency});
    }
    const qint64 first = track.startFrame + offset;
    if (first > 0) {
        auto sought = track.source->seek(first);
        if (!sought) {
            return sought.error();
        }
    }
    m_source = std::move(track.source);
    m_sourceFrame = first;
    m_trackWriteStart = m_writtenFrames;
    m_trackStart = track.startFrame;
    m_trackEnd = track.endFrame;
    m_segmentLeft = track.endFrame >= 0 ? std::max<qint64>(0, track.endFrame - first) : -1;
    const qint64 length = m_source->lengthFrames();
    m_expectedLeft = m_segmentLeft >= 0 ? m_segmentLeft
                     : length >= 0      ? std::max<qint64>(0, length - first)
                                        : -1;
    m_askedNext = false;
    return true;
}

qint64 PlaybackEngine::toOutputFrames(qint64 sourceFrames) const noexcept {
    const qint64 in = framesPerSecond(m_status.sourceFormat);
    return in > 0 ? sourceFrames * framesPerSecond(m_status.outputFormat) / in : sourceFrames;
}

bool PlaybackEngine::seek(qint64 frame) {
    if (!m_backend || frame < 0 || m_decodeDone.load(std::memory_order_acquire)) {
        return false;
    }
    {
        const std::lock_guard lock(m_stateMutex);
        // 下一首已經寫進緩衝（正在聽的不是正在解碼的）：舊音源已經關了，只能由上層重來
        if (m_marks.empty() ||
            m_marks.back().start > m_renderedFrames.load(std::memory_order_relaxed) ||
            m_decodeDone.load(std::memory_order_acquire)) {
            return false;
        }
        m_seekToken.store(m_marks.back().token, std::memory_order_relaxed);
        // 和 position() 同一把鎖：要求一送出，位置就是目標
        m_seekFrame.store(frame, std::memory_order_relaxed);
        m_seekPending.store(true, std::memory_order_release);
        m_seekInFlight = true;
    }
    return true;
}

void PlaybackEngine::invalidateNextTrack() noexcept {
    m_dropNext.store(true, std::memory_order_release);
}

bool PlaybackEngine::handleSeek() {
    {
        const std::lock_guard lock(m_stateMutex);
        // 要求之後已經換到下一首：放棄這次跳轉
        if (m_marks.empty() ||
            m_marks.back().token != m_seekToken.load(std::memory_order_relaxed)) {
            m_seekInFlight = false;
            return true;
        }
    }
    // 1. 請音訊執行緒丟掉緩衝裡舊位置的資料；這段時間補的靜音不算欠載
    m_switching.store(true, std::memory_order_release);
    m_flushRequest.store(true, std::memory_order_release);
    while (m_flushRequest.load(std::memory_order_acquire)) {
        if (m_stopDecoding.load(std::memory_order_acquire)) {
            return true;
        }
        std::this_thread::sleep_for(kFullWait);
    }
    // 2. 音源移到新位置；已經預開的下一首仍然是這首之後的那首，保留
    const qint64 frame = m_seekFrame.load(std::memory_order_relaxed);
    const qint64 target = m_trackStart + frame;
    // 處理器作用中（PCM）：先空跑目標前一小段，濾波歷史對上新位置，不帶著舊位置的歷史（AC-21-6）。
    // DSD 轉 PCM 的處理器接在包裝器之後，音源是 DSD 位元流，不空跑
    bool anyActive = false;
    for (const auto& processor : m_processors) {
        anyActive = anyActive || processor->isActive();
    }
    const qint64 preroll = framesPerSecond(m_status.sourceFormat) * kRedoPrerollMs / 1000;
    const qint64 from = anyActive && !(m_activeDsdSink && !m_converting)
                            ? std::max(m_trackStart, target - preroll)
                            : target;
    auto sought = m_source->seek(from);
    // 空跑失敗時 prerollProcessors 已記下原因
    if (!sought || (from < target && !prerollProcessors(from, target))) {
        if (!sought) {
            m_error = sought.error();
        }
        m_switching.store(false, std::memory_order_release);
        const std::lock_guard lock(m_stateMutex);
        m_seekInFlight = false;
        return false;
    }
    m_reopenPending = false;
    // 預填時解到曲尾、還沒 drain：音源已經移到新位置，不再換曲
    m_prefill = Prefill::Off;
    // 重做的交叉淡化還沒做完時放棄：舊資料是跳轉前的位置
    m_fadeFrames = 0;
    if (m_converting) {
        // 跳轉後不能留下舊位置的濾波狀態（殘響）
        m_converter->reset();
    }
    m_sourceFrame = target;
    m_segmentLeft = m_trackEnd >= 0 ? std::max<qint64>(0, m_trackEnd - target) : -1;
    const qint64 length = m_source->lengthFrames();
    m_expectedLeft = m_segmentLeft >= 0 ? m_segmentLeft
                     : length >= 0      ? std::max<qint64>(0, length - target)
                                        : -1;
    {
        // 緩衝是空的，送出的框數不會再變：從這裡重新對齊寫入位置與標記
        const std::lock_guard lock(m_stateMutex);
        const qint64 rendered = m_renderedFrames.load(std::memory_order_relaxed);
        const qint64 latency = converterLatency();
        m_marks.assign(1, TrackMark{m_seekToken.load(std::memory_order_relaxed),
                                    rendered - toOutputFrames(frame) + latency});
        m_writtenFrames = rendered;
        // 輸出監看換世代：跳轉前的資料不再接續
        m_monitor.restart(rendered);
        m_trackWriteStart = rendered;
        m_gainSettledAt = rendered;
        m_processedUntil = rendered;
        // 這段時間又有新的要求（讀 m_seekFrame 之後才送來的）時，位置繼續回報它的目標
        m_seekInFlight = m_seekPending.load(std::memory_order_acquire);
    }
    // 3. 先填滿緩衝再恢復欠載計數（轉換器出錯時不恢復：之後補的靜音是等上層重開，AC-20-6）
    bool more = true;
    while (more && canProduce()) {
        more = produceChunk();
    }
    m_switching.store(m_converterFailed.load(std::memory_order_acquire), std::memory_order_release);
    return more;
}

void PlaybackEngine::dropNext() {
    // 換格式等著重開裝置時也撤得回：目前的音源已經讀到結尾，下一個區塊會再問一次提供者
    if (m_reopenPending && m_converting) {
        // 轉換器已經 drain 過：新的下一首照同一個轉換接續時從乾淨的狀態開始
        m_converter->reset();
    }
    m_next.reset();
    m_reopenPending = false;
    m_askedNext = false;
}

} // namespace auralis::core
