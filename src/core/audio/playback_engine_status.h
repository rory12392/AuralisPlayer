#pragma once

#include <auralis/audio_format.h>
#include <auralis/rate_converter.h>

#include <QString>
#include <QStringList>

namespace auralis::core {

/// 播放引擎（PlaybackEngine::Status）：一首曲目開始播放時的狀態。
/// 從 playback_engine.h 拆出（T-149）。
struct PlaybackEngineStatus {
    /// 音源交出的格式。
    AudioFormat sourceFormat;
    /// 交給輸出後端的格式（PCM 與來源相同；DSD 是包裝器的輸出格式）。
    AudioFormat outputFormat;
    /// 後端回報的裝置實際格式。
    AudioFormat deviceFormat;
    QString backend;
    bool bitPerfect = true;
    /// 不是位元完美時改變訊號的原因，照處理順序（T-194）：DSD 轉 PCM（在處理器之前）、處理器、
    /// 升頻或調變、音量，最後是輸出端的原因（浮點轉整數、共享模式）。
    QStringList reasons;
    /// 輸出端改變訊號的原因（浮點轉整數、共享模式），開裝置時決定；在 reasons 的最後面。
    QStringList pathReasons;
    /// DSD 包裝器轉 PCM 的原因（「DSD 轉 PCM」），開裝置時決定；
    /// 發生在處理器之前，在 reasons 的最前面。
    QString dsdReason;
    /// reasons 裡音量那一項的位置；音量 100% 時是它該插入的位置，不能調音量時 -1。
    /// 服務層暫停中改音量時照這個位置換掉或插入。
    qsizetype volumeAt = -1;
    /// 這首能不能調音量：DSD 經 DoP 或原生 DSD 直通時，任何增益都會把位元流變成噪音，所以不能；
    /// 轉 PCM 時可以（音量接在包裝器之後）。
    bool volumeAvailable = true;
    /// 音量不是 100% 而且能調時的原因「音量 n%」（也在 reasons 的最後一項）；否則為空。
    QString volumeReason;
    /// 這首有沒有經取樣率轉換器、沒經的原因與來源／送出的取樣率（給畫面）。
    RateConversionStatus rate;
    /// 經轉換器時的處理說明「升頻 44.1 → 352.8 kHz」（在 reasons 裡處理器之後、音量之前）。
    QString rateReason;
};

} // namespace auralis::core
