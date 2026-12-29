#include "audio/playback_engine.h"

#include <algorithm>
#include <cstring>

namespace auralis::core {

namespace {

/// 目前曲目剩幾秒時預開下一首：硬碟停頓這麼久以內，下一首都來得及準備好。
constexpr qint64 kPrefetchSeconds = 30;

} // namespace

qint64 PlaybackEngine::framesPerSecond(const AudioFormat& format) noexcept {
    return format.rate > 0 ? format.rate : format.dsdRate / 32;
}

PlaybackEngine::PlaybackEngine(ProcessorChainImpl& processors) : m_chain(processors) {}

PlaybackEngine::~PlaybackEngine() {
    stop();
}

Result<PlaybackEngine::Status> PlaybackEngine::play(std::unique_ptr<IAudioSource> source,
                                                    IOutputBackend& backend) {
    EngineTrack track;
    track.source = std::move(source);
    return play(std::move(track), backend);
}

Result<PlaybackEngine::Status> PlaybackEngine::play(EngineTrack track, IOutputBackend& backend,
                                                    const std::function<bool()>& cancelled) {
    stop();
    if (!track.source) {
        return Error{QStringLiteral("沒有音源"), 0, QStringLiteral("PlaybackEngine::play")};
    }
    // 轉換器在開始播放時取一次：之後鏈裡的設定改變，由上層比對世代、從目前位置重開
    {
        auto ref = m_chain.rateConverter();
        m_rate.converter = std::move(ref.converter);
        m_rate.generation = ref.generation;
    }
    m_rate.failed.store(false, std::memory_order_relaxed);
    // 處理器在開裝置時才建立、讀到的是當時的設定，之前的重做要求不用再做
    m_redo.generation = m_chain.redoGeneration();
    m_redo.startGeneration = m_redo.generation;
    {
        const std::lock_guard lock(m_stateMutex);
        m_rate.error.clear();
    }
    m_rate.caps = {};
    m_rate.rejectedOutput = {};
    m_rate.rejectedRemodulation = {};
    auto opened = openOutput(track.source->format(), track.track, backend);
    if (!opened) {
        return opened.error();
    }
    m_error.reset();
    m_renderedFrames.store(0, std::memory_order_relaxed);
    m_maxRenderFrames.store(0, std::memory_order_relaxed);
    m_level.pastUnderruns += m_underruns.exchange(0, std::memory_order_relaxed);
    m_level.recording = false; // 預填不算：填滿才開始記錄最低水位
    m_level.lowestUs.store(-1, std::memory_order_relaxed);
    m_stopDecoding.store(false, std::memory_order_relaxed);
    m_decodeDone.store(false, std::memory_order_relaxed);
    // 開裝置時轉換器準備失敗：補的靜音是等上層重開，不算欠載（AC-20-6）
    m_requests.switching.store(m_rate.failed.load(std::memory_order_relaxed),
                               std::memory_order_relaxed);
    m_requests.flush.store(false, std::memory_order_relaxed);
    m_requests.seekPending.store(false, std::memory_order_relaxed);
    m_requests.dropNext.store(false, std::memory_order_relaxed);
    m_requests.volumeDirty.store(false, std::memory_order_relaxed);
    m_requests.unwrite.store(false, std::memory_order_relaxed);
    m_writtenFrames = 0;
    m_redo.gainSettledAt = 0;
    m_redo.processedUntil = 0;
    // 前面沒有聲音，音量直接從設定值開始，不用過渡
    m_volume.snap();
    m_reopenPending = false;
    {
        const std::lock_guard lock(m_stateMutex);
        m_marks.clear();
        m_requests.seekInFlight = false;
        m_requests.trackEnded = false;
    }
    m_backend = &backend;
    auto seekError = NextTrackPreparer::seekToStart(track);
    auto begun = beginTrack(std::move(track), std::move(seekError));
    if (!begun) {
        const Error error = begun.error();
        stop();
        return error;
    }

    // 先填滿緩衝，裝置一開始就有資料，不會以欠載開場（格式不同的下一首等裝置跑起來再換）
    const bool more = prefill(cancelled);
    if (cancelled && cancelled()) {
        stop();
        return Error{QStringLiteral("開始播放已取消"), 0, QStringLiteral("PlaybackEngine::play")};
    }
    m_level.recording = false; // 裝置啟動取走的第一口不算：重新填滿才開始記錄
    auto started = backend.start(*this);
    if (!started) {
        const Error error = started.error();
        stop();
        return error;
    }
    beginStreamLog();
    // 解碼執行緒在後端啟動之後才開：換格式時由它停止與重開後端，不和這裡同時碰後端
    if (more) {
        m_decodeThread = std::thread([this] { decodeLoop(); });
    }
    return this->status();
}

bool PlaybackEngine::isFinished() const noexcept {
    return m_ring && m_decodeDone.load(std::memory_order_acquire) && m_ring->readable() == 0;
}

std::optional<Error> PlaybackEngine::decodeError() const {
    if (!m_decodeDone.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    return m_error;
}

qint64 PlaybackEngine::render(std::byte* dest, qint64 frames) noexcept {
    // 即時路徑：不配置、不加鎖、不 I/O；只碰環形緩衝與原子變數
    if (m_requests.flush.load(std::memory_order_acquire)) {
        // 跳轉：丟掉舊位置的資料（讀取位置只有消費者能動）；解碼執行緒等這裡做完才寫新位置
        m_silence.ringFramesOut +=
            static_cast<qint64>(m_ring->discard(m_ring->readable())) / m_outputFrameBytes;
        m_requests.flush.store(false, std::memory_order_release);
    }
    if (m_fade.active() && m_fade.done()) {
        // 停止前淡出完了（DoP、原生 DSD 一開始就是）：緩衝裡剩下的不再送出，只補靜音
        m_silence.ringFramesOut +=
            static_cast<qint64>(m_ring->discard(m_ring->readable())) / m_outputFrameBytes;
    }
    if (m_requests.unwrite.load(std::memory_order_acquire)) {
        serveUnwrite();
    }
    const auto bytes = static_cast<std::size_t>(frames * m_outputFrameBytes);
    const std::size_t got = m_ring->read(dest, bytes);
    if (got > 0 && m_fade.active()) {
        m_fade.apply(dest, static_cast<qint64>(got) / m_outputFrameBytes);
    }
    if (got > 0 && m_silence.frames > 0) {
        m_silence.ringFramesOut += static_cast<qint64>(got) / m_outputFrameBytes;
        m_silence.phase = m_silence.ringFramesOut % m_silence.frames;
    }
    if (got < bytes) {
        // 補靜音（排空、欠載、播完）：PCM 是 0，DSD 是包裝器轉換過的靜音碼（AC-04-6）
        padSilence(dest + got, bytes - got);
        m_silence.paddedFrames.fetch_add(static_cast<qint64>(bytes - got) / m_outputFrameBytes,
                                         std::memory_order_relaxed);
        if (!m_decodeDone.load(std::memory_order_acquire) &&
            !m_requests.switching.load(std::memory_order_acquire)) {
            m_underruns.fetch_add(1, std::memory_order_relaxed);
        }
    }
    const qint64 rendered = static_cast<qint64>(got) / m_outputFrameBytes;
    m_renderedFrames.fetch_add(rendered, std::memory_order_relaxed);
    if (frames > m_maxRenderFrames.load(std::memory_order_relaxed)) {
        m_maxRenderFrames.store(frames, std::memory_order_relaxed); // 只有這條執行緒寫
    }
    return rendered;
}

bool PlaybackEngine::hasRoomForChunk() const noexcept {
    // 調變成 DSD：轉換器一次吐出的 DSD 框再經包裝器
    const qint64 frames = m_rate.converting ? m_rate.chunkFrames : kChunkFrames;
    const qint64 chunkFrames = m_activeDsdSink ? m_activeDsdSink->maxOutputFrames(frames) : frames;
    return m_ring->writable() >= static_cast<std::size_t>(chunkFrames * m_outputFrameBytes);
}

bool PlaybackEngine::canProduce() const noexcept {
    return !m_reopenPending && !m_awaitingNext && !m_rate.failed.load(std::memory_order_acquire) &&
           hasRoomForChunk();
}

std::optional<QString> PlaybackEngine::rateConverterError() const {
    if (!m_rate.failed.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    const std::lock_guard lock(m_stateMutex);
    return m_rate.error;
}

bool PlaybackEngine::produceChunk() {
    // 區段（CUE 曲目）只讀到終點
    const qint64 want = m_segment.left >= 0 ? std::min(kChunkFrames, m_segment.left) : kChunkFrames;
    qint64 frames = 0;
    if (want > 0) {
        auto read = m_source->read(m_readBuffer.data(), want);
        if (!read) {
            m_error = read.error();
            return false;
        }
        frames = read.value();
    }
    if (frames == 0) {
        return advanceSource();
    }
    const AudioFormat& format = m_status.sourceFormat;
    m_segment.sourceFrame += frames;
    if (m_segment.left >= 0) {
        m_segment.left -= frames;
    }
    if (m_segment.expectedLeft >= 0) {
        m_segment.expectedLeft = std::max<qint64>(0, m_segment.expectedLeft - frames);
        if (m_segment.expectedLeft <= framesPerSecond(format) * kPrefetchSeconds) {
            prefetchNext();
        }
    }
    if (m_activeDsdSink && !m_rate.converting) {
        produceDsdChunk(frames);
        return true;
    }
    if (m_rate.remodulating) {
        produceRemodulated(frames);
        return true;
    }
    if (m_rate.converting) {
        // 經轉換器：一律 64 位元浮點；處理器 → 轉換器 → 音量（音量在 convertChunk 裡）
        toDouble(m_readBuffer.data(), format, frames, m_floatBuffer.data());
        if (m_activeDsdSink) {
            // 調變成 DSD：調變後的位元流不能調音量，音量在轉換器之前以 PCM 處理（AC-28-4）
            processBeforeModulator(m_floatBuffer.data(), frames, format.channels);
        } else {
            for (const auto& processor : m_processors) {
                if (processor->isActive()) {
                    processor->process(m_floatBuffer.data(), frames, format.channels);
                }
            }
        }
        // 出錯時停止送出、等上層重開（不是解碼結束）；要求停止時迴圈自己會結束
        convertChunk(m_floatBuffer.data(), frames, format.channels);
        return true;
    }
    bool anyActive = false;
    for (const auto& processor : m_processors) {
        anyActive = anyActive || processor->isActive();
    }
    // 音量 100% 而且沒有在過渡時不作用：和沒有音量控制時走同一條整數直通
    const bool volumeActive = m_volume.isActive();
    qint64 rampFrames = 0;
    if (m_volume.isMuted()) {
        // 0%：數位靜音（全 0，不加抖動）
        std::memset(m_readBuffer.data(), 0,
                    static_cast<std::size_t>(frames * format.bytesPerFrame()));
    } else if (anyActive || volumeActive) {
        // 有處理器作用：64 位元浮點處理後以 TPDF 抖動轉回原本的位元深度
        toDouble(m_readBuffer.data(), format, frames, m_floatBuffer.data());
        for (const auto& processor : m_processors) {
            if (processor->isActive()) {
                processor->process(m_floatBuffer.data(), frames, format.channels);
            }
        }
        if (volumeActive) {
            m_volume.process(m_floatBuffer.data(), frames, format.channels);
            rampFrames = m_volume.lastRampFrames();
        }
        fromDouble(m_floatBuffer.data(), format, frames, m_readBuffer.data(), m_dither);
    }
    if (rampFrames > 0) {
        m_redo.gainSettledAt = m_writtenFrames + rampFrames;
    }
    if (anyActive) {
        m_redo.processedUntil = m_writtenFrames + frames;
    }
    if (m_redo.fadePos < m_redo.fadeFrames) {
        blendRedo(m_readBuffer.data(), frames);
    }
    writeToRing(m_readBuffer.data(), frames);
    return true;
}

void PlaybackEngine::writeToRing(const std::byte* data, qint64 frames) {
    // 輸出監看先複製（沒有讀者、DSD 位元流時不複製）：環形緩衝一寫入就可能被送出
    m_monitor.write(data, frames, m_writtenFrames);
    recordLevel();
    m_ring->write(data, static_cast<std::size_t>(frames * m_outputFrameBytes));
    m_writtenFrames += frames;
    // 刻意排空之後重新填滿過一次才恢復記錄最低水位
    m_level.recording = m_level.recording || !hasRoomForChunk();
}

void PlaybackEngine::decodeLoop() {
    while (!m_stopDecoding.load(std::memory_order_acquire)) {
        if (m_requests.seekPending.exchange(false, std::memory_order_acq_rel)) {
            if (!handleSeek()) {
                finishDecoding(m_error);
                return;
            }
            continue;
        }
        if (m_requests.dropNext.exchange(false, std::memory_order_acq_rel)) {
            dropNext();
        }
        // 音量與處理器設定的重做共用同一套（同時都有時合併成一次）
        const quint64 redoGeneration = m_chain.redoGeneration();
        if ((m_requests.volumeDirty.load(std::memory_order_acquire) ||
             redoGeneration != m_redo.generation) &&
            std::chrono::steady_clock::now() - m_redo.last >= kRedoInterval) {
            m_redo.generation = redoGeneration;
            const bool volume = m_requests.volumeDirty.exchange(false, std::memory_order_acq_rel);
            if (!redoBuffer(volume)) {
                finishDecoding(m_error);
                return;
            }
            m_redo.last = std::chrono::steady_clock::now();
            continue;
        }
        if (m_rate.failed.load(std::memory_order_acquire)) {
            // 轉換器出錯：不再送轉換後的資料，等上層關掉轉換器、從目前位置重開（AC-20-7）
            std::this_thread::sleep_for(kFullWait);
            continue;
        }
        if (m_prefill == Prefill::EndReached) {
            // 預填時解到曲尾：後端已經在送，這裡 drain 轉換器的尾巴再換曲（或結束）
            m_prefill = Prefill::Off;
            if (!advanceSource()) {
                finishDecoding(m_error);
                return;
            }
            continue;
        }
        if (m_reopenPending) {
            if (!switchOutput()) {
                finishDecoding(m_error);
                return;
            }
            continue;
        }
        if (m_awaitingNext) {
            // 解到結尾而下一首還沒準備好：每輪回來看一次，上面的要求照常處理
            if (!m_preparer.waitReady(kFullWait)) {
                continue;
            }
            m_awaitingNext = false;
            if (!advanceSource()) {
                finishDecoding(m_error);
                return;
            }
            continue;
        }
        if (!hasRoomForChunk()) {
            std::this_thread::sleep_for(kFullWait);
            continue;
        }
        if (!produceChunk()) {
            finishDecoding(m_error);
            return;
        }
    }
}

void PlaybackEngine::finishDecoding(std::optional<Error> error) {
    m_error = std::move(error);
    // 解完時還沒處理的跳轉不會再處理：位置照實際送出的回報（seek() 在同一把鎖內看 m_decodeDone）
    const std::lock_guard lock(m_stateMutex);
    m_requests.seekInFlight = false;
    m_decodeDone.store(true, std::memory_order_release);
}

} // namespace auralis::core
