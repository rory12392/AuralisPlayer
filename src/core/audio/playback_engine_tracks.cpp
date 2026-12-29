// 播放引擎的曲目接續（US-05）：預開下一首、同格式無縫接續、區段、位置與跳轉
// （換格式時的靜音切換在 playback_engine_switch.cpp）。
// 除了 setNextTrackProvider() 與 position()，這裡的函式都在解碼執行緒（或 play() 先填緩衝時）呼叫。
#include "audio/playback_engine.h"

#include <algorithm>
#include <utility>

namespace auralis::core {

void PlaybackEngine::setNextTrackProvider(NextTrackProvider* provider) {
    m_preparer.setProvider(provider);
}

PlaybackEngine::Position PlaybackEngine::position() const {
    const std::lock_guard lock(m_stateMutex);
    const qint64 rendered = m_renderedFrames.load(std::memory_order_relaxed);
    // 送進裝置的資料已經越過哪一首的開始位置，正在聽的就是那一首
    Position position;
    if (m_requests.seekInFlight) {
        position.token = m_requests.seekToken.load(std::memory_order_relaxed);
        position.frames = toOutputFrames(m_requests.seekFrame.load(std::memory_order_relaxed));
        return position;
    }
    if (const TrackMark* current = heardMark(rendered)) {
        position.token = current->token;
        position.frames = std::max<qint64>(0, rendered - current->start);
        position.ended = m_requests.trackEnded;
    }
    return position;
}

const PlaybackEngine::TrackMark* PlaybackEngine::heardMark(qint64 rendered) const {
    const TrackMark* current = m_marks.empty() ? nullptr : &m_marks.front();
    for (const TrackMark& mark : m_marks) {
        if (mark.start > rendered) {
            break;
        }
        current = &mark;
    }
    return current;
}

bool PlaybackEngine::prefill(const std::function<bool()>& cancelled) {
    bool more = true;
    m_prefill = Prefill::Filling;
    // 開始播放的要求被取代時停在區塊之間，不再讀檔（play() 接著停止並回報取消）
    while (more && m_prefill == Prefill::Filling && !(cancelled && cancelled())) {
        if (m_awaitingNext) {
            // 第一首比緩衝短：在這裡等下一首準備好，裝置才不會一開始就欠載；撤回時改等新的
            if (m_requests.dropNext.exchange(false, std::memory_order_acq_rel)) {
                dropNext();
            } else if (m_preparer.waitReady(kFullWait)) {
                m_awaitingNext = false;
                more = advanceSource();
            }
            continue;
        }
        if (!canProduce()) {
            break;
        }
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
    if (!m_askedNext) {
        m_askedNext = true;
        // 最後一個標記就是正在解碼的這首（撤回後再問時也是同一首）
        m_preparer.request(m_marks.empty() ? 0 : m_marks.back().token);
    }
    if (m_nextReady) {
        return;
    }
    auto prepared = m_preparer.take();
    if (!prepared) {
        return;
    }
    m_nextReady = true;
    m_next = std::move(prepared->track);
    m_nextSeekError = std::move(prepared->seekError);
    // 下一首的輸出格式在收下時就決定（有轉換器時問它；DSD 直通照來源格式比對）
    m_rate.nextPlan = {};
    if (m_next) {
        const AudioFormat format = m_next->source->format();
        m_rate.nextPlan =
            DsdFormat::from(format).isValid() ? planDsdOutput(format) : planOutput(format);
    }
}

bool PlaybackEngine::advanceSource() {
    prefetchNext();
    if (!m_nextReady) {
        // 還沒準備好：不算播完，也不在這裡等（prefill() 與 decodeLoop() 好了再呼叫一次）
        m_awaitingNext = true;
        return true;
    }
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
        if (m_rate.converting) {
            if (deferDrain()) {
                return true;
            }
            drainConverter();
        }
        return false;
    }
    const AudioFormat format = m_next->source->format();
    // DSD 路徑：DSD 曲目（音源是 DSD）；調變成 DSD 的 PCM 曲目照 PCM（經轉換器）接續
    const bool dsd = (m_activeDsdSink && !m_rate.converting) || DsdFormat::from(format).isValid();
    // 同一個裝置接著播：DSD 看來源格式；PCM 看決定好的輸出格式（經轉換器時來源可以不同；
    // 調變成 DSD 時比轉換器輸出的 DSD 格式）
    bool sameDevice = dsd ? format == m_status.sourceFormat
                          : m_rate.nextPlan.output ==
                                (m_activeDsdSink ? m_rate.dsdOutput : m_status.outputFormat);
    if (m_rate.remodulating ||
        m_rate.nextPlan.state == RateConversionStatus::State::DsdRemodulated) {
        // 重新調變只和同一種來源、同一個轉換的重新調變接續（濾波與調變的狀態照留）；
        // 換 DSD 速率、和直通或 PCM 互接時，調變器與 DSD 轉 PCM 都要換，一律重開裝置
        sameDevice = m_rate.remodulating &&
                     m_rate.nextPlan.state == RateConversionStatus::State::DsdRemodulated &&
                     format == m_status.sourceFormat &&
                     m_rate.nextPlan.output == m_rate.dsdOutput &&
                     m_rate.nextPlan.pcm == m_rate.pcm;
    }
    // 同輸出格式、同來源格式、都經轉換器：保留濾波狀態直接接續（無縫，AC-20-4）
    const bool keepConverter = sameDevice && m_rate.converting && m_rate.nextPlan.convert &&
                               format == m_status.sourceFormat;
    if (m_rate.converting && !keepConverter && deferDrain()) {
        return true;
    }
    if (m_rate.converting && !keepConverter && !drainConverter()) {
        return true; // 出錯（等上層重開）或要求停止
    }
    if (!sameDevice) {
        // 格式不同：等緩衝裡的這首送完再重開裝置（decodeLoop → switchOutput）。
        // converting 留著：緩衝裡的這首是轉換過的，等著重開的空窗裡重做、跳轉都照轉換的路徑；
        // 重開時 openOutput() 依下一首重設
        m_reopenPending = true;
        return true;
    }
    OutputPlan plan = m_rate.nextPlan;
    if (!dsd && !keepConverter) {
        m_rate.converting = plan.convert && startConverter(format, plan.output);
        if (m_rate.failed.load(std::memory_order_acquire)) {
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
        replaceProcessors(m_rate.remodulating ? m_rate.pcm : m_status.outputFormat, m_next->track,
                          true, m_status.volumeAvailable);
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
    auto begun = beginTrack(std::move(next), std::exchange(m_nextSeekError, std::nullopt));
    if (!begun) {
        m_error = begun.error();
        return false;
    }
    return true;
}

Result<bool> PlaybackEngine::beginTrack(EngineTrack track, std::optional<Error> seekError) {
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
            TrackMark{track.token, m_writtenFrames - toOutputFrames(offset) + latency, m_status});
    }
    if (seekError) {
        m_preparer.retire(std::move(track.source));
        return std::move(*seekError);
    }
    const qint64 first = track.startFrame + offset;
    // 關檔可能被硬碟卡住：上一首交給準備執行緒關
    m_preparer.retire(std::exchange(m_source, std::move(track.source)));
    m_segment.sourceFrame = first;
    m_redo.trackWriteStart = m_writtenFrames;
    m_segment.start = track.startFrame;
    m_segment.end = track.endFrame;
    m_segment.left = track.endFrame >= 0 ? std::max<qint64>(0, track.endFrame - first) : -1;
    const qint64 length = m_source->lengthFrames();
    m_segment.expectedLeft = m_segment.left >= 0 ? m_segment.left
                             : length >= 0       ? std::max<qint64>(0, length - first)
                                                 : -1;
    m_askedNext = false;
    m_nextReady = false;
    m_awaitingNext = false;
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
        m_requests.seekToken.store(m_marks.back().token, std::memory_order_relaxed);
        // 和 position() 同一把鎖：要求一送出，位置就是目標
        m_requests.seekFrame.store(frame, std::memory_order_relaxed);
        m_requests.seekPending.store(true, std::memory_order_release);
        m_requests.seekInFlight = true;
    }
    return true;
}

void PlaybackEngine::invalidateNextTrack() noexcept {
    m_requests.dropNext.store(true, std::memory_order_release);
}

bool PlaybackEngine::handleSeek() {
    bool abandoned = false;
    {
        const std::lock_guard lock(m_stateMutex);
        // 要求之後已經換到下一首：放棄這次跳轉
        abandoned = m_marks.empty() ||
                    m_marks.back().token != m_requests.seekToken.load(std::memory_order_relaxed);
        if (abandoned) {
            m_requests.seekInFlight = false;
        }
    }
    if (abandoned) {
        // 上一次跳轉為了這次提早離開時，欠載計數還沒恢復：替它填完
        return !m_requests.switching.load(std::memory_order_acquire) || refillAfterSeek();
    }
    // 1. 請音訊執行緒丟掉緩衝裡舊位置的資料；這段時間補的靜音不算欠載
    m_level.recording = false; // 刻意排空：重新填滿才恢復記錄最低水位
    m_requests.switching.store(true, std::memory_order_release);
    m_requests.flush.store(true, std::memory_order_release);
    while (m_requests.flush.load(std::memory_order_acquire)) {
        if (m_stopDecoding.load(std::memory_order_acquire)) {
            return true;
        }
        std::this_thread::sleep_for(kFullWait);
    }
    // 2. 音源移到新位置；已經預開（或正在準備）的下一首仍然是這首之後的那首，保留
    const qint64 frame = m_requests.seekFrame.load(std::memory_order_relaxed);
    const qint64 target = m_segment.start + frame;
    // 處理器作用中（PCM）：先空跑目標前一小段，濾波歷史對上新位置，不帶著舊位置的歷史（AC-21-6）。
    // DSD 轉 PCM、重新調變的處理器接在轉出來的 PCM，音源是 DSD 位元流，不空跑
    bool anyActive = false;
    for (const auto& processor : m_processors) {
        anyActive = anyActive || processor->isActive();
    }
    const qint64 preroll = framesPerSecond(m_status.sourceFormat) * kRedoPrerollMs / 1000;
    const bool dsdSource = m_rate.remodulating || (m_activeDsdSink && !m_rate.converting);
    const qint64 from =
        anyActive && !dsdSource ? std::max(m_segment.start, target - preroll) : target;
    auto sought = m_source->seek(from);
    // 空跑失敗時 prerollProcessors 已記下原因
    if (!sought || (from < target && !prerollProcessors(from, target))) {
        if (!sought) {
            m_error = sought.error();
        }
        m_requests.switching.store(false, std::memory_order_release);
        const std::lock_guard lock(m_stateMutex);
        m_requests.seekInFlight = false;
        return false;
    }
    m_reopenPending = false;
    m_awaitingNext = false;
    // 預填時解到曲尾、還沒 drain：音源已經移到新位置，不再換曲
    m_prefill = Prefill::Off;
    // 重做的交叉淡化還沒做完時放棄：舊資料是跳轉前的位置
    m_redo.fadeFrames = 0;
    if (m_rate.converting) {
        // 跳轉後不能留下舊位置的濾波狀態（殘響）
        resetConversion();
    }
    m_segment.sourceFrame = target;
    m_segment.left = m_segment.end >= 0 ? std::max<qint64>(0, m_segment.end - target) : -1;
    const qint64 length = m_source->lengthFrames();
    m_segment.expectedLeft = m_segment.left >= 0 ? m_segment.left
                             : length >= 0       ? std::max<qint64>(0, length - target)
                                                 : -1;
    {
        // 緩衝是空的，送出的框數不會再變：從這裡重新對齊寫入位置與標記
        const std::lock_guard lock(m_stateMutex);
        const qint64 rendered = m_renderedFrames.load(std::memory_order_relaxed);
        const qint64 latency = converterLatency();
        m_marks.assign(1, TrackMark{m_requests.seekToken.load(std::memory_order_relaxed),
                                    rendered - toOutputFrames(frame) + latency, m_status});
        m_writtenFrames = rendered;
        // 輸出監看換世代：跳轉前的資料不再接續
        m_monitor.restart(rendered);
        m_redo.trackWriteStart = rendered;
        m_redo.gainSettledAt = rendered;
        m_redo.processedUntil = rendered;
        // 這段時間又有新的要求（讀 m_requests.seekFrame 之後才送來的）時，位置繼續回報它的目標
        m_requests.seekInFlight = m_requests.seekPending.load(std::memory_order_acquire);
    }
    // 3. 先填滿緩衝再恢復欠載計數
    return refillAfterSeek();
}

bool PlaybackEngine::refillAfterSeek() {
    const auto interrupted = [this] {
        return m_stopDecoding.load(std::memory_order_acquire) ||
               m_requests.seekPending.load(std::memory_order_acquire);
    };
    bool more = true;
    while (more && canProduce() && !interrupted()) {
        more = produceChunk();
    }
    if (more && interrupted()) {
        // 緩衝還沒填滿，補的靜音仍然不算欠載：新的跳轉填滿後恢復，停止時不用恢復
        return true;
    }
    // 轉換器出錯時不恢復：之後補的靜音是等上層重開（AC-20-6）
    m_requests.switching.store(m_rate.failed.load(std::memory_order_acquire),
                               std::memory_order_release);
    return more;
}

void PlaybackEngine::dropNext() {
    // 換格式等著重開裝置、等下一首準備時也撤得回：目前的音源已經讀到結尾，下一個區塊會再問一次
    if (m_reopenPending && m_rate.converting) {
        // 轉換器已經 drain 過：新的下一首照同一個轉換接續時從乾淨的狀態開始
        resetConversion();
    }
    releaseNext();
    m_reopenPending = false;
    m_awaitingNext = false;
    m_askedNext = false;
    m_nextReady = false;
}

void PlaybackEngine::releaseNext() {
    m_preparer.cancel();
    if (m_next) {
        m_preparer.retire(std::move(m_next->source));
        m_next.reset();
    }
    m_nextSeekError.reset();
}

} // namespace auralis::core
