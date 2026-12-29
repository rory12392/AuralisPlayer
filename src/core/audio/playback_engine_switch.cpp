// 播放引擎的換格式（AC-05-3）：下一首的輸出格式不同時，排空緩衝、送短靜音、重開裝置、
// 寫入短靜音後接著播。從 playback_engine_tracks.cpp 拆出（T-129），都在解碼執行緒呼叫。
// 停止（stop()）與每段輸出串流關閉時的欠載日誌也在這裡：關裝置的地方只有這兩處（T-159）。
#include "audio/playback_engine.h"
#include "audio/wasapi_format.h"

#include <QLoggingCategory>

#include <algorithm>
#include <cstring>
#include <utility>

Q_LOGGING_CATEGORY(lcEngine, "auralis.engine")

namespace auralis::core {

namespace {

/// 換格式時頭尾各送多少毫秒的數位靜音：關裝置前確定裝置已經在送靜音、重開後 DAC 鎖定新取樣率時
/// 也是靜音，切換處不會有爆音（AC-05-3）。
constexpr int kSwitchSilenceMs = 50;

/// 日誌裡的輸出格式；原生 DSD 沒有 PCM 取樣率，寫 DSD 速率。
QString describeStreamFormat(const AudioFormat& format) {
    if (format.rate <= 0) {
        return QStringLiteral("DSD %1 Hz %2ch").arg(format.dsdRate).arg(format.channels);
    }
    return describeFormat(format);
}

} // namespace

void PlaybackEngine::stop() {
    if (!m_backend) {
        return;
    }
    // 先停解碼執行緒：換格式時它會停止與重開後端，所以等它結束才由這裡停後端；
    // 後端的 stop() 回傳後音訊執行緒不會再呼叫 render()，之後才能動緩衝
    m_stopDecoding.store(true, std::memory_order_release);
    if (m_decodeThread.joinable()) {
        m_decodeThread.join();
    }
    m_backend->stop();
    logStreamClosed();
    m_backend->close();
    m_backend = nullptr;
    m_monitor.stop();
    m_fade.clear();
    m_source.reset();
    releaseNext();
    {
        const std::lock_guard lock(m_stateMutex);
        m_processors.clear();
        m_requests.seekInFlight = false;
        m_ring.reset();
        m_level.framesPerSecond = 0;
    }
    m_activeDsdSink.reset();
    m_rate.converting = false;
    m_rate.remodulating = false;
    m_rate.converter.reset();
    m_outputFrameBytes = 0;
}

void PlaybackEngine::beginStreamLog() {
    m_streamStart = std::chrono::steady_clock::now();
    m_streamUnderruns = m_underruns.load(std::memory_order_relaxed);
}

void PlaybackEngine::logStreamClosed() {
    // 只有 beginStreamLog() 之後（後端真的開始送資料）才算一段；開了沒啟動的（取消、啟動失敗）不寫
    if (!m_streamStart) {
        return;
    }
    const std::chrono::duration<double> seconds = std::chrono::steady_clock::now() - *m_streamStart;
    m_streamStart.reset();
    // 欠載計數在 play() 才歸零，換格式重開時不歸零：寫這段自己的增量
    const qint64 underruns = m_underruns.load(std::memory_order_relaxed) - m_streamUnderruns;
    AudioFormat format;
    {
        const std::lock_guard lock(m_stateMutex);
        format = m_status.outputFormat;
    }
    const QString text = QStringLiteral("輸出串流關閉：%1 %2，%3 秒，欠載 %4 次")
                             .arg(m_backend->name(), describeStreamFormat(format),
                                  QString::number(seconds.count(), 'f', 1))
                             .arg(underruns);
    if (underruns > 0) {
        qCWarning(lcEngine).noquote() << text;
    } else {
        qCInfo(lcEngine).noquote() << text;
    }
}

bool PlaybackEngine::switchOutput() {
    const auto stopRequested = [this] {
        return m_stopDecoding.load(std::memory_order_acquire);
    };
    // 1. 排空：讓裝置把這首剩下的資料送完，之後 render 補的都是靜音（刻意排空，不算欠載）。
    // DSD 先經包裝器寫一段靜音碼：有濾波狀態的包裝器（轉 PCM）要再餵濾波器長度的資料，
    // 曲目最後一段才推得出來，不會被 render 補的靜音取代（50 ms 遠大於濾波器長度）
    m_requests.switching.store(true, std::memory_order_release);
    if (m_activeDsdSink && !writeSilence(kSwitchSilenceMs)) {
        return true;
    }
    while (m_ring->readable() > 0) {
        if (stopRequested()) {
            return true;
        }
        std::this_thread::sleep_for(kFullWait);
    }
    {
        const std::lock_guard lock(m_stateMutex);
        m_requests.trackEnded = true;
    }
    // 2. 再送一段靜音，確定裝置緩衝裡已經全是靜音才停，不會在有聲音的地方被切斷
    const qint64 silence =
        closingSilence(framesPerSecond(m_status.outputFormat) * kSwitchSilenceMs / 1000);
    const qint64 base = m_silence.paddedFrames.load(std::memory_order_acquire);
    while (m_silence.paddedFrames.load(std::memory_order_acquire) - base < silence) {
        if (stopRequested()) {
            return true;
        }
        std::this_thread::sleep_for(kFullWait);
    }
    m_backend->stop();
    logStreamClosed();
    m_backend->close();
    m_level.recording = false; // 新的緩衝從空的開始填，填滿才恢復

    // 3. 以下一首的格式重開裝置；開不了時回報是哪一首（種類看後端的 lastErrorKind()）
    m_reopenPending = false;
    EngineTrack next = std::move(*m_next);
    m_next.reset();
    const auto fail = [this, token = next.token](Error error) {
        const std::lock_guard lock(m_stateMutex);
        m_marks.assign(1, TrackMark{token, 0, m_status});
        m_renderedFrames.store(0, std::memory_order_relaxed);
        // 後端沒在跑，換成空的緩衝讓 isFinished() 成立
        m_ring = std::make_unique<RingBuffer>(1);
        m_level.framesPerSecond = 0;
        m_requests.trackEnded = false;
        m_error = std::move(error);
        return false;
    };
    auto opened = openOutput(next.source->format(), next.track, *m_backend);
    if (!opened) {
        m_preparer.retire(std::move(next.source));
        return fail(opened.error());
    }
    {
        const std::lock_guard lock(m_stateMutex);
        m_marks.clear();
        m_renderedFrames.store(0, std::memory_order_relaxed);
        m_maxRenderFrames.store(0, std::memory_order_relaxed);
        m_requests.trackEnded = false;
    }
    m_writtenFrames = 0;
    m_redo.gainSettledAt = 0;
    m_redo.processedUntil = 0;

    // 4. 新裝置先送一段靜音，再接下一首；先填滿緩衝才啟動
    writeSilence(kSwitchSilenceMs);
    auto begun = beginTrack(std::move(next), std::exchange(m_nextSeekError, std::nullopt));
    if (!begun) {
        return fail(begun.error());
    }
    bool more = true;
    m_prefill = Prefill::Filling;
    while (more && m_prefill == Prefill::Filling && canProduce() && !stopRequested()) {
        more = produceChunk();
    }
    if (stopRequested()) {
        return true; // 不啟動後端：上層接著停止、關閉裝置
    }
    if (m_prefill == Prefill::Filling) {
        m_prefill = Prefill::Off;
    }
    // 轉換器出錯（開裝置時準備失敗、預填中出錯）時不恢復欠載計數：之後補的靜音是等上層重開
    m_requests.switching.store(m_rate.failed.load(std::memory_order_acquire),
                               std::memory_order_release);
    m_level.recording = false; // 同 play()：裝置啟動取走的第一口不算
    auto started = m_backend->start(*this);
    if (!started) {
        return fail(started.error());
    }
    beginStreamLog();
    return more;
}

bool PlaybackEngine::writeSilence(int milliseconds) {
    // PCM 的數位靜音是 0；DSD 的靜音位元組是 0x69，交給包裝器轉成它的靜音封包（例：DoP）。
    // PCM 直接寫輸出格式（經轉換器時和來源不同），DSD 寫來源格式再經包裝器；
    // 調變成 DSD 時寫轉換器輸出的 DSD 格式（讀檔的緩衝是 PCM 的大小，也以包裝器的緩衝為限）
    const bool toDsd = m_activeDsdSink && m_rate.converting;
    const AudioFormat& format = toDsd             ? m_rate.dsdOutput
                                : m_activeDsdSink ? m_status.sourceFormat
                                                  : m_status.outputFormat;
    const qint64 total = framesPerSecond(format) * milliseconds / 1000;
    const qint64 chunk = std::min<qint64>(
        toDsd ? std::min(kChunkFrames, m_rate.capacity) : kChunkFrames,
        static_cast<qint64>(m_readBuffer.size()) / std::max(1, format.bytesPerFrame()));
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
