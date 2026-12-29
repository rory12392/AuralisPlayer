#pragma once

#include <auralis/rate_converter.h>
#include <auralis/services.h>

#include <optional>

namespace auralis::mod::dsp {

/// 目前播放的曲目「進等化器」的情況（給畫面標示略過的段與 DSD 直通）。
struct EqInput {
    /// 進等化器的 PCM 取樣率；DSD 直通時是 0。
    int rate = 0;
    /// DoP 或原生 DSD 直通中：等化器不作用（AC-21-7）。
    bool dsdPassthrough = false;

    friend bool operator==(const EqInput&, const EqInput&) = default;
};

/// 從核心公開的輸出狀態判斷。沒有在播（backend 空字串）時回傳 nullopt，呼叫端保留上一次的值
/// （暫停時裝置關了也保留，停止時由呼叫端清空）。
/// - PCM 曲目：來源取樣率（升頻在等化器之後，不影響）。
/// - DSD 轉 PCM（輸出狀態的原因有「DSD 轉 PCM」，和進階輸出模組的判斷相同）：包裝器轉出的取樣率，
///   也就是裝置格式（DSD 曲目不升頻）。
/// - DSD 重新調變（US-31）：等化器接在中間的 PCM，用它的取樣率（AC-31-3）。
/// - 其他 DoP、原生 DSD：直通，沒有取樣率。
/// 服務先通知輸出狀態、再通知轉換狀態，呼叫端兩者改變時都要重算。
std::optional<EqInput> eqInputFromStatus(const OutputStatus& status,
                                         const RateConversionStatus& conversion);

} // namespace auralis::mod::dsp
