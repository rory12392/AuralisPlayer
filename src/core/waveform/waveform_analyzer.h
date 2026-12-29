#pragma once

#include <auralis/audio_source.h>
#include <auralis/result.h>

#include <QByteArray>

#include <functional>

namespace auralis::core {

/// 一首的輪廓固定幾個點；每點一個位元組，0–255 是 0 到滿刻度的峰值。
inline constexpr int kWaveformPoints = 1000;
/// 算法的版本，存在快取裡：改了算法或點數就加一，舊的快取會重算。
inline constexpr int kWaveformAlgorithm = 1;

/// 從頭讀完 source，算出整首的音量輪廓（kWaveformPoints 個位元組）。一次只讀一小塊，記憶體用量和
/// 長度無關。多聲道取最大的那個聲道。
/// DSD 不經轉換器，用一小段時間裡 1 的比例當作振幅（粗略：高音會偏低），0 dB 是 50% 調變。
/// cancelled 每約半秒的音訊呼叫一次，可以在裡面停很久（播放中暫緩）；回傳 true 時停下，
/// 結果是空的 QByteArray。解碼期間這條執行緒降為背景優先權（CPU 與磁碟），呼叫 cancelled 時
/// 恢復原本的優先權。
/// 長度不知道或是 0、讀取失敗、實際長度和宣告的差超過 2%（截斷的檔案）時回傳 Error。
/// 執行緒：工作執行緒。
Result<QByteArray> analyzeWaveform(IAudioSource& source, const std::function<bool()>& cancelled);

} // namespace auralis::core
