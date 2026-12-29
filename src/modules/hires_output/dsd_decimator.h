#pragma once

#include <auralis/dsd.h>

#include <cstdint>
#include <vector>

namespace auralis::mod::out {

/// DSD 位元流 → PCM 的低通與抽取，算出來是 double（滿刻度 ±1.0，不量化、不限幅）。
/// 「轉 PCM」包裝器（PcmConvertSink，量化成 24 位元）與重新調變的第一步（DsdFloatConverter）共用。
///
/// 濾波器自己設計，不借用外部係數：Kaiser 窗的 sinc 低通，通帶到 20 kHz、阻帶從 60 kHz 起、
/// 阻帶衰減 100 dB 的設計值（實際 ≥ 98 dB），截止頻率（−6 dB）40 kHz；長度依 DSD 取樣率在 open()
/// 時算（DSD64 456、DSD128 912、DSD256 1816 個位元），係數總和正規化成 1。DSD 位元 1 → +1、0 → −1，
/// 增益 0 dB（DSD 滿調變對到 PCM 滿刻度）。
///
/// 因為輸入只有 ±1，每 8 個係數依位元組的 256 種值事先加好（查表），每個輸出樣本只做
/// 「濾波器長度 ÷ 8」次查表與加法。濾波歷史在 open() 時填滿 DSD 靜音碼 0x69，所以靜音一開始就是
/// 穩態輸出（接近 0），曲目從靜音開始時不會有濾波器暖機的暫態。
///
/// 執行緒：同一時間只有一條；open() 可以配置，process() 不配置記憶體、不丟例外。
class DsdDecimator {
public:
    /// 準備 format → outputRate，歷史重設成靜音碼。DSD 取樣率要是 outputRate 的 8 的倍數倍。
    Result<bool> open(const DsdFormat& format, quint32 outputRate);

    /// 每聲道每 (DSD 取樣率 ÷ 輸出取樣率 ÷ 8) 個位元組產生一個輸出樣本框；不足一個的留到下一次。
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept;

    /// 轉換 dsdFrames 個 DSD 樣本框（<auralis/dsd.h> 的排法）；每個輸出樣本依聲道交錯的順序
    /// 呼叫 emitSample(double)。回傳輸出的樣本框數。
    template <typename Emit>
    qint64 process(const std::byte* dsd, qint64 dsdFrames, Emit&& emitSample) noexcept {
        const auto groups = static_cast<std::size_t>(m_groups);
        qint64 produced = 0;
        for (qint64 frame = 0; frame < dsdFrames; ++frame) {
            const auto* in = reinterpret_cast<const std::uint8_t*>(dsd + frame * m_channels * 4);
            for (int k = 0; k < 4; ++k) {
                m_write = m_write + 1 == m_groups ? 0 : m_write + 1;
                for (int channel = 0; channel < m_channels; ++channel) {
                    std::uint8_t* history =
                        m_history.data() + static_cast<std::size_t>(channel) * 2 * groups;
                    const std::uint8_t value = in[channel * 4 + k];
                    history[m_write] = value;
                    history[static_cast<std::size_t>(m_write) + groups] = value;
                }
                if (++m_pending < m_bytesPerOutput) {
                    continue;
                }
                m_pending = 0;
                for (int channel = 0; channel < m_channels; ++channel) {
                    emitSample(filterOutput(m_history.data() +
                                            static_cast<std::size_t>(channel) * 2 * groups +
                                            static_cast<std::size_t>(m_write) + groups));
                }
                ++produced;
            }
        }
        return produced;
    }

    /// 目前的濾波器長度（DSD 位元數，open() 之後才有）。
    int taps() const noexcept { return m_groups * 8; }

private:
    double filterOutput(const std::uint8_t* newest) const noexcept;

    int m_channels = 0;
    /// 每個輸出樣本用掉每聲道幾個 DSD 位元組。
    int m_bytesPerOutput = 0;
    /// 濾波器長度 ÷ 8（一組 8 個係數對一個位元組）。
    int m_groups = 0;
    /// m_groups × 256：第 g 組（g = 0 是最新的位元組）對每種位元組值的部分和。
    std::vector<double> m_table;
    /// 每聲道 2 × m_groups 個位元組：同一個位元組寫在 i 與 i + m_groups，
    /// 所以讀最近的 m_groups 個位元組時在記憶體裡連續。
    std::vector<std::uint8_t> m_history;
    int m_write = 0;
    int m_pending = 0;
};

/// 重新調變用的 DSD → 浮點 PCM（US-31）：同一個濾波器，直接交出 double，不量化。
class DsdFloatConverter final : public DsdToPcm {
public:
    Result<bool> open(const DsdFormat& format, quint32 pcmRate) override;
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override;
    qint64 convert(const std::byte* dsd, qint64 dsdFrames, double* out) noexcept override;

private:
    DsdDecimator m_decimator;
};

} // namespace auralis::mod::out
