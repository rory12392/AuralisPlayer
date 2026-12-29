#pragma once

#include <auralis/audio_format.h>

#include <QList>
#include <QString>
#include <QStringList>

#include <array>
#include <cstddef>

namespace auralis {

/// 訊號路徑的一段（US-37 AC-37-4）。值型別。
struct SignalStage {
    /// 這一段沒有對訊號做事（畫面寫「旁通」）；format 照樣是經過這裡時的格式。
    bool bypassed = true;
    /// 這一段之後的格式；停止時無效（isValid() 為 false）。
    AudioFormat format;
    /// 給使用者看的說明（例：處理器名稱、「44.1 → 352.8 kHz」）；沒有要說明的時候為空。
    QString detail;

    friend bool operator==(const SignalStage&, const SignalStage&) = default;
};

/// 記憶體播放開著、目前曲目卻照一般方式讀檔的原因（US-32 AC-32-1）。
enum class MemoryFallback {
    /// 沒有退回：從記憶體播放、設定關閉，或停止中。
    None,
    /// 檔案大於設定的上限。
    TooLarge,
    /// 可用的實體記憶體不夠，或配置失敗。
    LowMemory,
    /// 這種檔案的音源不能從記憶體開。
    Unsupported,
    /// 讀進記憶體時出錯，或檔案正在被改寫。
    ReadFailed,
    /// 要接續或重開時還沒讀完：不等它，不斷音比較重要。
    NotReady,
    /// 播放中途才開啟設定，下一首生效。
    NextTrack
};

/// 低干擾播放各項的實際狀態（US-32 AC-32-6）。值型別。
/// 記憶體播放由播放服務填，其他由主程式接的來源填；沒有接的與停止時是不知道。
struct LowInterferenceStatus {
    enum class Item { Unknown = -1, Off = 0, On = 1 };
    /// 目前曲目從記憶體播放；Off 時 memoryFallback 說明是設定關閉（None）還是退回。
    Item memoryPlayback = Item::Unknown;
    /// 播放中暫緩背景工作，與被暫緩的項數（-1 表示不知道）。
    Item deferBackground = Item::Unknown;
    int deferredJobs = -1;
    /// 行程已退出 Windows 的省電節流。
    Item powerThrottlingOff = Item::Unknown;
    /// 正在防止系統睡眠。
    Item sleepPrevented = Item::Unknown;
    /// 行程優先權已提高。
    Item priorityRaised = Item::Unknown;
    /// 目前曲目沒有從記憶體播放的原因。
    MemoryFallback memoryFallback = MemoryFallback::None;

    friend bool operator==(const LowInterferenceStatus&, const LowInterferenceStatus&) = default;
};

/// 播放引擎的狀態快照（PlaybackService::snapshot）：訊號頁、輸出面板與設定頁共用同一份，
/// 不各自計算。值型別，唯讀。
/// 沒有值的數字一律是 -1（不知道，畫面顯示「—」），不用 0 代替。
///
/// 「這次播放」：從停止狀態開始播起，到停止為止。自動接續、手動換首、跳轉、換輸出、
/// 因設定改變重開裝置都算同一次；暫停不歸零也不計時。
struct PlaybackSnapshot {
    enum class State { Stopped, Playing, Paused };

    /// path 的索引，順序就是訊號經過的順序。
    enum Stage : std::size_t {
        /// 音源的格式。不會是旁通；沒有說明文字（檔案格式由畫面依曲目寫）。
        Source,
        /// 解碼。解出來的樣本就是來源的內容時是旁通（PCM、DoP 與原生 DSD 直通）；
        /// DSD 轉 PCM 算在這一段，不是旁通；DSD 重新調變時也是，format 是中間的浮點 PCM。
        Decode,
        /// 處理器鏈（ReplayGain、等化器、外掛），名稱在 processors。
        Dsp,
        /// 取樣率轉換。
        RateConversion,
        /// PCM 調變成 DSD；format 是調變出來的 DSD（還沒包成 DoP）。DSD 重新調變時解碼段與這一段
        /// 都有作用。
        Modulation,
        /// 裝置實際開啟的格式（DoP 是包成的 PCM）；說明是輸出路徑的名稱。不會是旁通。
        Output,
        StageCount
    };

    State state = State::Stopped;

    // ---- 訊號路徑（停止時各段都沒有格式） ----

    std::array<SignalStage, StageCount> path;
    /// 作用中的處理器，照處理順序（和 reasons 裡的文字相同）。
    QStringList processors;
    /// 位元完美與原因：和 PlaybackService::outputStatus() 相同。音量不是一段，只出現在原因裡。
    bool bitPerfect = true;
    QStringList reasons;

    // ---- 解碼超前的緩衝（毫秒） ----

    /// 目前水位；暫停時是暫停前最後的值。
    double bufferMs = -1;
    /// 解碼執行緒實際填得到的水位（水位百分比的分母）。
    double bufferFullMs = -1;
    /// 這次播放的最低水位；有欠載時是 0。開始前的預填、裝置啟動取走的第一口、跳轉、
    /// 換格式、音量或處理器改變時收回重做、曲尾沒有下一首這些刻意排空不算。還沒量到時 -1。
    double bufferLowestMs = -1;
    /// 每 30 秒播放時間一格的最低水位，舊的在前、最後一格是目前這 30 秒，最多 60 格。
    /// 那一格有欠載時是 0；沒有量到時 -1。
    QList<double> bufferHistoryMs;

    // ---- 這次播放 ----

    /// 欠載次數。
    qint64 underruns = -1;
    /// 連續播放時間（毫秒），不含暫停。
    qint64 playedMs = -1;

    // ---- 低干擾播放 ----

    /// 裝置緩衝的實際長度（毫秒）；輸出後端不回報時用這次開啟以來一次要的最大量推算。
    double deviceBufferMs = -1;
    LowInterferenceStatus lowInterference;
    /// 裝置不接受設定的緩衝長度，這次用的是裝置預設。
    bool deviceBufferFellBack = false;

    friend bool operator==(const PlaybackSnapshot&, const PlaybackSnapshot&) = default;
};

} // namespace auralis
