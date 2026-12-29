#pragma once

#include "dsd_decimator.h"

#include <auralis/dsd.h>

namespace auralis::mod::out {

/// 轉 PCM 包裝器（AC-04-5）：把 DSD 位元流用 FIR 低通濾波後抽取成 PCM，給收不了 DoP 與原生 DSD 的
/// 輸出用。交給後端的格式是整數 PCM、24 位元左對齊在 32 位元容器（和 DoP 相同的排列），
/// 取樣率預設 176.4 kHz（`OUT/dsdPcmRate`，由建構時給）。
///
/// 濾波與抽取在 DsdDecimator（重新調變的第一步也用它），這裡只量化成 24 位元，
/// 超出 24 位元範圍時限幅。
///
/// 改變訊號，所以 reason() 是「DSD 轉 PCM」。執行緒：全部在核心的解碼執行緒呼叫
/// （open 與 convert 不同時）；convert 不配置記憶體、不丟例外。
class PcmConvertSink final : public DsdSink {
public:
    /// 預設輸出取樣率（AC-04-5）。
    static constexpr quint32 kDefaultRate = 176400;

    /// outputRate：輸出取樣率；DSD 取樣率要是它的 8 的倍數倍，否則 open() 回錯誤。
    explicit PcmConvertSink(quint32 outputRate = kDefaultRate);

    QString name() const override;
    Result<AudioFormat> open(const DsdFormat& format) override;
    /// 每聲道每 (DSD 取樣率 ÷ 輸出取樣率 ÷ 8) 個位元組產生一個輸出樣本框；不足一個的留到下一次。
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override;
    qint64 convert(const std::byte* dsd, qint64 dsdFrames, std::byte* out) noexcept override;
    QString reason() const override;

    /// 目前的濾波器長度（DSD 位元數，open() 之後才有；給測試與日誌）。
    int taps() const noexcept;

private:
    quint32 m_outputRate;
    DsdDecimator m_decimator;
};

} // namespace auralis::mod::out
