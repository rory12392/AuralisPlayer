#include "audio/playback_engine.h"

#include <algorithm>
#include <cstring>

namespace auralis::core {

namespace {

/// 目前曲目剩幾秒時預開下一首（開檔與解碼第一個區塊的時間要在緩衝播完前做完）。
constexpr qint64 kPrefetchSeconds = 5;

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
        m_converter = std::move(ref.converter);
        m_converterGeneration = ref.generation;
    }
    m_converterFailed.store(false, std::memory_order_relaxed);
    // 處理器在開裝置時才建立、讀到的是當時的設定，之前的重做要求不用再做
    m_redoGeneration = m_chain.redoGeneration();
    m_startRedoGeneration = m_redoGeneration;
    {
        const std::lock_guard lock(m_stateMutex);
        m_converterError.clear();
    }
    m_caps = {};
    m_rejectedOutput = {};
    auto opened = openOutput(track.source->format(), track.track, backend);
    if (!opened) {
        return opened.error();
    }
    m_error.reset();
    m_renderedFrames.store(0, std::memory_order_relaxed);
    m_underruns.store(0, std::memory_order_relaxed);
    m_stopDecoding.store(false, std::memory_order_relaxed);
    m_decodeDone.store(false, std::memory_order_relaxed);
    // 開裝置時轉換器準備失敗：補的靜音是等上層重開，不算欠載（AC-20-6）
    m_switching.store(m_converterFailed.load(std::memory_order_relaxed), std::memory_order_relaxed);
    m_flushRequest.store(false, std::memory_order_relaxed);
    m_seekPending.store(false, std::memory_order_relaxed);
    m_dropNext.store(false, std::memory_order_relaxed);
    m_volumeDirty.store(false, std::memory_order_relaxed);
    m_unwriteRequest.store(false, std::memory_order_relaxed);
    m_writtenFrames = 0;
    m_gainSettledAt = 0;
    m_processedUntil = 0;
    // 前面沒有聲音，音量直接從設定值開始，不用過渡
    m_volume.snap();
    m_next.reset();
    m_reopenPending = false;
    {
        const std::lock_guard lock(m_stateMutex);
        m_marks.clear();
        m_seekInFlight = false;
    }
    m_backend = &backend;
    auto begun = beginTrack(std::move(track));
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

PlaybackEngine::Status PlaybackEngine::status() const {
    const std::lock_guard lock(m_stateMutex);
    Status status = m_status;
    // 說明照實際處理順序（T-194）：DSD 轉 PCM（處理器之前）→ 處理器 → 取樣率轉換 → 音量 →
    // 輸出端（浮點轉整數、共享模式）
    status.reasons.clear();
    if (!status.dsdReason.isEmpty()) {
        status.reasons.append(status.dsdReason);
    }
    status.bitPerfect = status.reasons.isEmpty() && status.pathReasons.isEmpty();
    for (const auto& processor : m_processors) {
        if (processor->isActive()) {
            status.bitPerfect = false;
            status.reasons.append(processor->reason());
        }
    }
    // 處理順序：處理器 → 取樣率轉換 → 音量（AC-21-7），說明也照這個順序；
    // 調變成 DSD 時音量在轉換器之前（AC-28-4）
    const bool volumeFirst = status.rate.state == RateConversionStatus::State::ToDsd;
    if (!status.rateReason.isEmpty() && !volumeFirst) {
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

qint64 PlaybackEngine::render(std::byte* dest, qint64 frames) noexcept {
    // 即時路徑：不配置、不加鎖、不 I/O；只碰環形緩衝與原子變數
    if (m_flushRequest.load(std::memory_order_acquire)) {
        // 跳轉：丟掉舊位置的資料（讀取位置只有消費者能動）；解碼執行緒等這裡做完才寫新位置
        m_ringFramesOut +=
            static_cast<qint64>(m_ring->discard(m_ring->readable())) / m_outputFrameBytes;
        m_flushRequest.store(false, std::memory_order_release);
    }
    if (m_fade.active() && m_fade.done()) {
        // 停止前淡出完了（DoP、原生 DSD 一開始就是）：緩衝裡剩下的不再送出，只補靜音
        m_ringFramesOut +=
            static_cast<qint64>(m_ring->discard(m_ring->readable())) / m_outputFrameBytes;
    }
    if (m_unwriteRequest.load(std::memory_order_acquire)) {
        serveUnwrite();
    }
    const auto bytes = static_cast<std::size_t>(frames * m_outputFrameBytes);
    const std::size_t got = m_ring->read(dest, bytes);
    if (got > 0 && m_fade.active()) {
        m_fade.apply(dest, static_cast<qint64>(got) / m_outputFrameBytes);
    }
    if (got > 0 && m_silenceFrames > 0) {
        m_ringFramesOut += static_cast<qint64>(got) / m_outputFrameBytes;
        m_silencePhase = m_ringFramesOut % m_silenceFrames;
    }
    if (got < bytes) {
        // 補靜音（排空、欠載、播完）：PCM 是 0，DSD 是包裝器轉換過的靜音碼（AC-04-6）
        padSilence(dest + got, bytes - got);
        m_paddedFrames.fetch_add(static_cast<qint64>(bytes - got) / m_outputFrameBytes,
                                 std::memory_order_relaxed);
        if (!m_decodeDone.load(std::memory_order_acquire) &&
            !m_switching.load(std::memory_order_acquire)) {
            m_underruns.fetch_add(1, std::memory_order_relaxed);
        }
    }
    const qint64 rendered = static_cast<qint64>(got) / m_outputFrameBytes;
    m_renderedFrames.fetch_add(rendered, std::memory_order_relaxed);
    return rendered;
}

bool PlaybackEngine::hasRoomForChunk() const noexcept {
    // 調變成 DSD：轉換器一次吐出的 DSD 框再經包裝器
    const qint64 chunkFrames =
        m_activeDsdSink
            ? m_activeDsdSink->maxOutputFrames(m_converting ? m_convertCapacity : kChunkFrames)
        : m_converting ? m_convertCapacity
                       : kChunkFrames;
    return m_ring->writable() >= static_cast<std::size_t>(chunkFrames * m_outputFrameBytes);
}

bool PlaybackEngine::canProduce() const noexcept {
    return !m_reopenPending && !m_converterFailed.load(std::memory_order_acquire) &&
           hasRoomForChunk();
}

std::optional<QString> PlaybackEngine::rateConverterError() const {
    if (!m_converterFailed.load(std::memory_order_acquire)) {
        return std::nullopt;
    }
    const std::lock_guard lock(m_stateMutex);
    return m_converterError;
}

bool PlaybackEngine::produceChunk() {
    // 區段（CUE 曲目）只讀到終點
    const qint64 want = m_segmentLeft >= 0 ? std::min(kChunkFrames, m_segmentLeft) : kChunkFrames;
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
    m_sourceFrame += frames;
    if (m_segmentLeft >= 0) {
        m_segmentLeft -= frames;
    }
    if (m_expectedLeft >= 0) {
        m_expectedLeft = std::max<qint64>(0, m_expectedLeft - frames);
        if (m_expectedLeft <= framesPerSecond(format) * kPrefetchSeconds) {
            prefetchNext();
        }
    }
    if (m_activeDsdSink && !m_converting) {
        produceDsdChunk(frames);
        return true;
    }
    if (m_converting) {
        // 經轉換器：一律 64 位元浮點；處理器 → 轉換器 → 音量（音量在 convertChunk 裡）
        toDouble(m_readBuffer.data(), format, frames, m_floatBuffer.data());
        for (const auto& processor : m_processors) {
            if (processor->isActive()) {
                processor->process(m_floatBuffer.data(), frames, format.channels);
            }
        }
        if (m_activeDsdSink) {
            // 調變成 DSD：調變後的位元流不能調音量，音量在轉換器之前以 PCM 處理（AC-28-4）
            if (m_volume.isMuted()) {
                std::fill_n(m_floatBuffer.data(), frames * format.channels, 0.0);
            } else if (m_volume.isActive()) {
                m_volume.process(m_floatBuffer.data(), frames, format.channels);
            }
        }
        // 出錯時停止送出、等上層重開（不是解碼結束）；要求停止時迴圈自己會結束
        convertChunk(frames);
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
        m_gainSettledAt = m_writtenFrames + rampFrames;
    }
    if (anyActive) {
        m_processedUntil = m_writtenFrames + frames;
    }
    if (m_fadePos < m_fadeFrames) {
        blendRedo(m_readBuffer.data(), frames);
    }
    writeToRing(m_readBuffer.data(), frames);
    return true;
}

void PlaybackEngine::writeToRing(const std::byte* data, qint64 frames) {
    // 輸出監看先複製（沒有讀者、DSD 位元流時不複製）：環形緩衝一寫入就可能被送出
    m_monitor.write(data, frames, m_writtenFrames);
    m_ring->write(data, static_cast<std::size_t>(frames * m_outputFrameBytes));
    m_writtenFrames += frames;
}

void PlaybackEngine::decodeLoop() {
    while (!m_stopDecoding.load(std::memory_order_acquire)) {
        if (m_seekPending.exchange(false, std::memory_order_acq_rel)) {
            if (!handleSeek()) {
                finishDecoding(m_error);
                return;
            }
            continue;
        }
        if (m_dropNext.exchange(false, std::memory_order_acq_rel)) {
            dropNext();
        }
        // 音量與處理器設定的重做共用同一套（同時都有時合併成一次）
        const quint64 redoGeneration = m_chain.redoGeneration();
        if ((m_volumeDirty.load(std::memory_order_acquire) || redoGeneration != m_redoGeneration) &&
            std::chrono::steady_clock::now() - m_lastRedo >= kRedoInterval) {
            m_redoGeneration = redoGeneration;
            const bool volume = m_volumeDirty.exchange(false, std::memory_order_acq_rel);
            if (!redoBuffer(volume)) {
                finishDecoding(m_error);
                return;
            }
            m_lastRedo = std::chrono::steady_clock::now();
            continue;
        }
        if (m_converterFailed.load(std::memory_order_acquire)) {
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
    m_seekInFlight = false;
    m_decodeDone.store(true, std::memory_order_release);
}

} // namespace auralis::core
