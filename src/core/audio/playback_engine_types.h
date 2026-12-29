#pragma once

#include "audio/playback_engine_status.h"

#include <auralis/audio_source.h>
#include <auralis/rate_converter.h>

#include <chrono>

// 播放引擎的值型別與常數。PlaybackEngine 以 using 保留類別裡的名稱，其他程式照用
// PlaybackEngine::Position 等，不直接用這裡的名字。

namespace auralis::core {

/// 解碼執行緒一次處理的樣本框數。
inline constexpr qint64 kChunkFrames = 4096;
/// 緩衝滿（或等裝置送完）時解碼執行緒的等待間隔。
inline constexpr auto kFullWait = std::chrono::milliseconds(2);
/// 重做緩衝（音量、處理器設定改變）時留下不重做的長度（毫秒）：要夠解碼執行緒把音源移回去、
/// 解出第一個區塊。裝置緩衝很大時留得更多（redoBuffer()）。
inline constexpr int kRedoKeepMs = 100;
/// 事件驅動的裝置有兩個緩衝：重做時要留的、關裝置前要補的靜音都至少這麼多個。
inline constexpr qint64 kDeviceBuffers = 2;
/// 兩次重做之間至少隔多久：拖曳滑桿時不會每個中間值都把音源移回去一次。
inline constexpr auto kRedoInterval = std::chrono::milliseconds(50);
/// 處理器參與時，接續處從舊資料交叉淡化到重做的資料的長度（毫秒）。
inline constexpr int kRedoFadeMs = 20;
/// 處理器參與時，接續處之前先空跑處理器的長度（毫秒）：處理器的濾波歷史停在緩衝尾端
/// （約一個解碼超前的長度之後），先用接續處之前的訊號把它帶回來，重做的資料開頭才沒有暫態。
inline constexpr int kRedoPrerollMs = 50;

/// 正在聽到的曲目與位置（PlaybackEngine::Position）。
struct PlaybackEnginePosition {
    /// EngineTrack::token（用 play(source, backend) 開始的那首是 0）。
    quint64 token = 0;
    /// 這首（區段）已經送進裝置的樣本框數，單位是輸出格式（status().outputFormat）的樣本框。
    qint64 frames = 0;
    /// 這首已經全部送出，正要重開裝置接下一首（格式不同）；換過去之後變回 false。
    bool ended = false;
};

/// 一首曲目從緩衝的哪個位置開始（以這次開啟裝置以來寫進緩衝的樣本框計）。
struct PlaybackEngineTrackMark {
    quint64 token = 0;
    qint64 start = 0;
    /// 解碼端換到這首當時的狀態：聽到這首時才拿來回報（PlaybackEngine::status）。
    PlaybackEngineStatus status;
    /// 這首已經解碼完，處理器換成下一首的：作用中的處理器改取換掉當時留在 status.processors 的。
    /// false 時（正在解碼）即時問處理器，設定改變立刻跟上。
    bool decoded = false;
};

/// 一首曲目要用什麼格式開裝置、要不要經轉換器。
struct PlaybackEngineOutputPlan {
    AudioFormat output;
    bool convert = false;
    RateConversionStatus::State state = RateConversionStatus::State::Off;
    /// DSD 重新調變時交給轉換器的浮點 PCM（output 是調變出來的 DSD）；其他情況是空的。
    AudioFormat pcm;
};

/// 啟動後端前的預填（play()、換格式重開）：預填中解到曲尾、要 drain 轉換器時停在 EndReached，
/// drain 與換曲交給解碼執行緒（後端還沒在送，延遲比緩衝長時 drain 會一直等空間，T-149）。
enum class PlaybackEnginePrefill { Off, Filling, EndReached };

} // namespace auralis::core
