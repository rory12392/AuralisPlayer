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
    /// 不是位元完美時，改變訊號的處理器各自的原因（輸出路徑的原因在最前面）。
    QStringList reasons;
    /// 輸出路徑本身改變訊號的原因（共享模式、DSD 轉 PCM、浮點轉整數），開裝置時決定。
    QStringList pathReasons;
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
