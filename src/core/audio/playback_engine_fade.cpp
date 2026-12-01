// 播放引擎：從目前位置重開之前的淡出（AC-20-3、AC-21-6）。關閉或開啟升頻、轉換器出錯、
// 經轉換器或 DSD 轉 PCM 時的處理器重做都要關掉裝置再重開；直接停會在有聲音的地方切斷（爆音），
// 所以先讓音訊執行緒把緩衝裡接下來的聲音淡出、再送一段靜音才停。非即時執行緒呼叫。
#include "audio/playback_engine.h"

namespace auralis::core {

namespace {

/// 淡出的長度與之後再送的靜音（毫秒）：靜音要蓋過裝置自己的緩衝，停的時候裝置裡已經全是靜音
/// （和換格式的 50 毫秒相同）。
constexpr int kFadeOutMs = 20;
constexpr int kFadeSilenceMs = 50;
/// 後端沒在呼叫 render（裝置已失敗、換格式重開中）時最多等多久。
constexpr auto kFadeTimeout = std::chrono::milliseconds(300);

} // namespace

void PlaybackEngine::fadeOut() {
    if (!m_backend || !m_ring || m_outputFrameBytes == 0) {
        return;
    }
    // 解碼執行緒先停：之後這條執行緒不寫緩衝，緩衝裡已經有的資料由音訊執行緒淡出
    m_stopDecoding.store(true, std::memory_order_release);
    if (m_decodeThread.joinable()) {
        m_decodeThread.join();
    }
    if (m_backend->playbackError()) {
        return; // 裝置已經停止取資料
    }
    // 之後補的靜音是刻意的，不算欠載
    m_switching.store(true, std::memory_order_release);
    AudioFormat format;
    {
        const std::lock_guard lock(m_stateMutex);
        format = m_status.outputFormat;
    }
    // 不改變位元流的 DSD 包裝器（DoP、原生 DSD）不能乘增益；PCM 只處理 16 位元與 32 位元容器
    const bool pcm = !m_activeDsdSink || m_activeDsdSink->convertsToPcm();
    const bool fadeable =
        pcm && format.rate > 0 && (format.container == 16 || format.container == 32);
    m_fade.request(format, framesPerSecond(format) * kFadeOutMs / 1000, fadeable);
    const auto deadline = std::chrono::steady_clock::now() + kFadeTimeout;
    const auto waitUntil = [&](const auto& condition) {
        while (!condition() && std::chrono::steady_clock::now() < deadline &&
               !m_backend->playbackError()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    waitUntil([this] { return m_fade.done(); });
    const qint64 silence = framesPerSecond(format) * kFadeSilenceMs / 1000;
    const qint64 base = m_paddedFrames.load(std::memory_order_acquire);
    waitUntil([&] { return m_paddedFrames.load(std::memory_order_acquire) - base >= silence; });
}

} // namespace auralis::core
