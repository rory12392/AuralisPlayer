#pragma once

#include <auralis/dsd.h>
#include <auralis/rate_converter.h>

#include <optional>

namespace auralis::mod::dsp {

/// DSD 重新調變的第一步要把 dsd 轉成哪種 PCM（US-31，AC-31-1）：從 352.8 kHz（48 kHz 家族 384 kHz）
/// 起由低到高，用浮點 PCM 問 converter 的 outputFormat，第一個回 DSD、高於來源而且是整數倍、
/// 裝置又收得下的就採用。
/// 取低的先問：濾波器的通帶只到 20 kHz，更高的 PCM 取樣率只多運算、不多內容。都不行時 nullopt。
std::optional<AudioFormat> remodulationPcm(RateConverter& converter, const DsdFormat& dsd,
                                           const DeviceCaps& caps);

/// converter 能不能把 DSD 解出來的 PCM 調變成更高的 DSD；決定設定頁有沒有這個開關（AC-31-4）。
/// 用假想的裝置（常見的 PCM 取樣率與 DSD64–DSD512）問 DSD64、DSD128、DSD256 來源，
/// 不看真的裝置。
bool canRemodulate(RateConverter& converter);

} // namespace auralis::mod::dsp
