#pragma once

#include "audio/playback_engine_types.h"

#include <auralis/audio_source.h>
#include <auralis/rate_converter.h>

#include <QString>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <memory>
#include <vector>

// PlaybackEngine 的私有成員依用途分組（只有引擎自己用）。都是直接內含的成員，沒有間接層：
// render() 會經過這些成員。每個成員由哪條執行緒碰、要不要鎖寫在各自的註解。

namespace auralis::core {

/// 目前解碼的曲目在音源裡的區段與進度。
/// 在 play() 設定；播放中只有解碼執行緒碰。
struct PlaybackEngineSegment {
    /// 目前解碼的曲目的區段起點與終點（跳轉用）。
    qint64 start = 0;
    qint64 end = -1;
    /// 區段還剩幾個樣本框可讀；-1 表示讀到音源結尾。
    qint64 left = -1;
    /// 預估還剩幾個樣本框（決定何時預開下一首）；-1 表示不知道。
    qint64 expectedLeft = -1;
    /// 音源下一次 read() 的位置（音源樣本框）。
    qint64 sourceFrame = 0;
};

/// 緩衝重做（音量、處理器設定改變）與接續處的交叉淡化。
/// 在 play() 設定；播放中只有解碼執行緒碰。
struct PlaybackEngineRedo {
    /// 目前解碼的曲目從 m_writtenFrames 的哪裡開始寫（音量重做最多收回到這裡）。
    qint64 trackWriteStart = 0;
    /// 寫到這裡為止增益還在過渡（音量重做不收回這之前的資料，接續處才連續）。
    qint64 gainSettledAt = 0;
    std::chrono::steady_clock::time_point last{};
    /// 解碼執行緒看過的處理器重做要求的世代（ProcessorChainImpl::redoGeneration）；
    /// startGeneration 是 play() 開始時的值（播放中不變，給上層讀）。
    quint64 generation = 0;
    quint64 startGeneration = 0;
    /// 寫到這裡為止有處理器作用過（重做時判斷收回的舊資料是不是處理過的）。
    qint64 processedUntil = 0;
    /// 接續處的交叉淡化：收回的舊資料（輸出格式）、兩份浮點緩衝、總長與進行到哪
    /// （開裝置時配好，播放中不配置）。
    std::vector<std::byte> fadeOld;
    std::vector<double> fadeFloat;
    qint64 fadeFrames = 0;
    qint64 fadePos = 0;
};

/// 取樣率轉換。在 play() 設定；播放中只有解碼執行緒碰（failed、error 除外）。
struct PlaybackEngineRate {
    /// 取樣率轉換：play() 從處理器鏈取一次，這次播放（含接續與換格式）都用它。
    std::shared_ptr<RateConverter> converter;
    quint64 generation = 0;
    /// 目前裝置的能力（有轉換器時開裝置前問）；這次播放中以轉換後的格式開不了的格式。
    DeviceCaps caps;
    AudioFormat rejectedOutput;
    /// 目前解碼的曲目經轉換器（解碼執行緒）；和 m_activeDsdSink 都有時是調變成 DSD。
    bool converting = false;
    /// 調變成 DSD 時轉換器輸出的 DSD 格式（包裝器之前）。
    AudioFormat dsdOutput;
    /// 預開的下一首的輸出格式（預開時就決定）。
    PlaybackEngineOutputPlan nextPlan;
    /// 轉換器一次最多寫出的輸出框數與它的緩衝（浮點與轉回輸出格式的位元組）。
    qint64 capacity = 0;
    std::vector<double> buffer;
    std::vector<std::byte> bytes;
    /// 解下一個來源區塊之前緩衝要有的空間（轉換器的輸出框數）：平常等於 capacity，
    /// 重新調變時一個 DSD 區塊分好幾次交給轉換器，是它的好幾倍。
    qint64 chunkFrames = 0;
    /// DSD 重新調變（US-31；converting 也成立）：DSD 解出來的浮點 PCM 的格式與一個區塊的緩衝。
    bool remodulating = false;
    AudioFormat pcm;
    std::vector<double> pcmBuffer;
    /// 這次播放中準備不了或開不了裝置的重新調變格式：之後的 DSD 曲目直通，不再試。
    AudioFormat rejectedRemodulation;
    /// 轉換器出錯：解碼執行緒不再送出，等上層重開（原因在 error，m_stateMutex 保護）。
    std::atomic<bool> failed{false};
    QString error;
};

/// render 補的靜音。
struct PlaybackEngineSilence {
    // 即時路徑讀的值：play() 啟動後端前寫好，播放中不變
    /// render 補的靜音（DSD 曲目才有：包裝器轉換過的一個區塊）；空的表示補 0。
    std::vector<std::byte> data;
    qint64 frames = 0;
    // 只有音訊執行緒碰（開裝置時歸零）：從緩衝送出與丟掉的樣本框數、下一個補的框在 data 的位置
    qint64 ringFramesOut = 0;
    qint64 phase = 0;
    /// render 補靜音的樣本框數（換格式時確認裝置已在送靜音才關）。
    std::atomic<qint64> paddedFrames{0};
};

/// 環形緩衝的水位（狀態快照用）。音訊執行緒不碰。
struct PlaybackEngineLevel {
    // m_ring 目前這個緩衝的單位與填得到的框數：和 m_ring 一起在 m_stateMutex 內換，
    // framesPerSecond 是 0 表示沒有水位可讀
    int frameBytes = 0;
    qint64 framesPerSecond = 0;
    qint64 fullFrames = 0;
    /// 要不要記錄最低水位：刻意排空後是 false，緩衝重新填滿才回到 true。
    /// 只有解碼執行緒（或還沒開它的 play()）碰。
    bool recording = false;
    /// 上次 takeLowestBufferMs() 之後的最低水位（微秒）；-1 表示還沒量到。
    std::atomic<qint64> lowestUs{-1};
    /// 之前每次 play() 的欠載次數總和（m_underruns 歸零前加進來）。
    qint64 pastUnderruns = 0;
};

/// 執行緒之間的要求旗標（公開方法、解碼執行緒、音訊執行緒）。
struct PlaybackEngineRequests {
    /// 換格式或跳轉中：刻意排空緩衝，補靜音不算欠載。
    std::atomic<bool> switching{false};
    /// 跳轉：解碼執行緒設 true，音訊執行緒丟掉緩衝裡的資料後設回 false。
    std::atomic<bool> flush{false};
    /// seek() 的要求：位置與當時正在聽的曲目。
    std::atomic<bool> seekPending{false};
    std::atomic<qint64> seekFrame{0};
    std::atomic<quint64> seekToken{0};
    /// seek() 已要求、解碼執行緒還沒重新對齊標記：這段時間 position() 回報跳轉的目標，
    /// 不回報舊位置（上層輪詢讀到舊位置會讓進度條先跳回去再跳過來）。讀寫都要拿 m_stateMutex。
    bool seekInFlight = false;
    /// 換格式：這首已經全部送出，還沒換到下一首（PlaybackEnginePosition::ended）。
    /// 讀寫都要拿 m_stateMutex。
    bool trackEnded = false;
    /// invalidateNextTrack() 的要求。
    std::atomic<bool> dropNext{false};
    /// setVolume() 之後還沒重做緩衝裡的資料。
    std::atomic<bool> volumeDirty{false};
    /// 音量重做：解碼執行緒設 unwrite 並停著等，音訊執行緒收回緩衝尾端的資料
    /// （留 unwriteKeep 個樣本框、最多收回 unwriteMax 個），收回的框數寫進 unwritten，
    /// 再把 unwrite 設回 false。
    std::atomic<bool> unwrite{false};
    std::atomic<qint64> unwriteKeep{0};
    std::atomic<qint64> unwriteMax{0};
    std::atomic<qint64> unwritten{0};
};

} // namespace auralis::core
