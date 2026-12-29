#pragma once

#include <auralis/audio_format.h>
#include <auralis/dsd.h>
#include <auralis/result.h>

#include <QList>
#include <QString>

#include <optional>

namespace auralis {

/// 輸出裝置的能力：取樣率轉換器決定輸出格式時用（US-20 AC-20-1）。值型別。
struct DeviceCaps {
    /// 裝置在獨占或 ASIO 下接受的 PCM 取樣率（Hz），由小到大；空的表示不知道
    /// （例：共享模式），轉換器這時不轉換。
    QList<quint32> rates;
    /// 裝置能收的最大有效位元數（16、24、32）：rates 列的每個取樣率都收的（交集），轉換器挑哪個
    /// 取樣率都開得了；0 表示不知道。以轉換後的格式仍開不了時，引擎這首退回原取樣率。
    quint16 maxBits = 0;
    /// 裝置收得下的 DSD 位元率（Hz，例：DSD128 是 5644800），由小到大；空的表示不知道或不收
    /// （M-09，給 PCM 轉 DSD 的轉換器）。輸出後端的 deviceCaps() 回報原生 DSD 收的；引擎交給轉換器
    /// 之前換成「經目前的 DSD 包裝器收得下的」：DoP 看包成的 PCM 取樣率在不在 rates 裡，原生 DSD
    /// 看後端回報的這一欄，包裝器是「轉 PCM」或沒有包裝器時是空的。
    QList<quint32> dsdRates;

    friend bool operator==(const DeviceCaps&, const DeviceCaps&) = default;
};

/// 輸出後端可以另外實作的介面：回報裝置能力。沒有實作的後端視為不知道（DeviceCaps 是空的），
/// 有轉換器時也照原取樣率播。
/// 執行緒：非即時執行緒（開裝置前、預開下一首時；解碼執行緒或開始播放的背景執行緒），可以問系統。
class DeviceCapsSource {
public:
    virtual ~DeviceCapsSource() = default;
    /// channels 聲道時裝置的能力（不初始化、不發聲）。
    virtual DeviceCaps deviceCaps(quint16 channels) = 0;
};

/// 正在播的曲目有沒有經取樣率轉換器（給輸出面板與設定頁的狀態行，PlaybackService::rateConversion）。
/// 值型別。
struct RateConversionStatus {
    enum class State {
        /// 沒有轉換器（升頻關閉），或沒有在播。
        Off,
        /// 這首經轉換器：sourceRate → outputRate。
        Converting,
        /// 有轉換器但這首不轉換：裝置與上限允許的最高同族取樣率不高於來源（轉換器給的格式不高於
        /// 來源，或不給格式而裝置沒有更高的同族取樣率），或裝置能力不明（deviceRates 是空的，
        /// 例：共享模式）。這次播放中以轉換後的格式開不了裝置而退回原取樣率時也是這個狀態。
        NotHigher,
        /// 有轉換器但這首是 DSD（DoP、原生 DSD、DSD 轉 PCM 都不經轉換器，AC-20-5）；
        /// 開了重新調變而這首不符合條件、直通時也是這個狀態。
        Dsd,
        /// 這首 PCM 經轉換器調變成 DSD（PCM 轉 DSD，US-28）：sourceRate → outputRate（DSD
        /// 位元率），
        /// 以 DoP 或原生 DSD 送出。
        ToDsd,
        /// 有轉換器但這首不轉換：轉換器不給輸出格式（outputFormat 回空，例：外掛回 UNSUPPORTED）
        /// 而裝置有比來源高的同族取樣率，或給了不採用的格式（聲道不同、DSD 排法不對、超過核心
        /// DSD 速率上限；T-197）。上限取樣率核心不知道：外掛因使用者的上限而不轉換時也是這個
        /// 狀態，畫面依 deviceRates 與上限再判斷要寫哪一種原因。
        Unsupported,
        /// 這首 DSD 重新調變（US-31）：sourceRate（DSD）→ intermediateRate（PCM）→ outputRate
        /// （更高的 DSD 位元率），以 DoP 或原生 DSD 送出。
        DsdRemodulated,
    };
    State state = State::Off;
    /// 來源取樣率（Hz）；DSD 是 DSD 取樣率。
    quint32 sourceRate = 0;
    /// 實際送到裝置的取樣率（Hz；DoP 是 DSD 率 ÷ 16，原生 DSD 是 DSD 取樣率）；
    /// ToDsd 時是轉換器輸出的 DSD 位元率（例：DSD128 是 5644800），不管經 DoP 或原生 DSD。
    quint32 outputRate = 0;
    /// 決定時用的裝置取樣率（NotHigher、Unsupported 時算「<目標> kHz」用）；Off、Dsd 時是空的。
    QList<quint32> deviceRates;
    /// DsdRemodulated 時中間 PCM 的取樣率（Hz，例：352800）；其他狀態是 0。
    quint32 intermediateRate = 0;

    friend bool operator==(const RateConversionStatus&, const RateConversionStatus&) = default;
};

/// process() 與 drain() 的結果：用掉的輸入框數、寫出的輸出框數與錯誤碼。值型別。
struct RateConvertResult {
    qint64 consumed = 0;
    qint64 produced = 0;
    /// 0 成功；負值是錯誤碼（和外掛 SDK 的 AuralisResult 同一組值），原因讀 lastError()。
    int error = 0;
};

/// 取樣率轉換器（升頻，US-20）。由 DSP 模組把作用中的 dsp 外掛包成這個介面，
/// 交給 ProcessorChain::setRateConverter；函式和外掛 SDK 的 AuralisRateConverterApi 一一對應
/// （prepare 對應 create：換一組輸入／輸出格式時釋放舊的、建立新的）。
/// 處理順序：處理器（ReplayGain 100 → 等化器 200）→ 轉換器 → 音量（AC-21-7）。
/// DSD（DoP、原生 DSD、DSD 轉 PCM）不經轉換器（AC-20-5）；例外是 DSD 重新調變（US-31）：
/// acceptsDsdSource() 為 true 時，引擎先把 DSD 轉成浮點 PCM 再交給轉換器。
/// 樣本一律是交錯的 64 位元浮點，滿刻度 ±1.0。
/// 執行緒：同一個物件同一時間只有一條執行緒呼叫。outputFormat()、prepare()、lastError() 在
/// 非即時執行緒（可以配置）；process()、drain()、reset()、latencyFrames() 在解碼執行緒，
/// 不配置記憶體、不加鎖、不 I/O、不丟例外（Architecture §8）。
class RateConverter {
public:
    virtual ~RateConverter() = default;

    /// 給日誌看的名稱。
    virtual QString name() const = 0;
    /// 來源格式 source 在裝置 caps 上要轉成的輸出格式（最高同族取樣率、不超過使用者的上限）。
    /// 這首不轉換（目標不高於來源、裝置能力不明）時回傳 std::nullopt，引擎照原取樣率播。
    /// 也可以回 DSD 格式（PCM 轉 DSD：rate 0、dsdRate 取 caps.dsdRates 裡的、bits 1、container
    /// 32）， 這時 process()／drain() 的 out 是 DSD 框（<auralis/dsd.h> 的排法，位元組寫在 out
    /// 指的記憶體， 框數單位是 DSD 框）；引擎在轉換器之後接 DsdSink
    /// 送出，音量移到轉換器之前。dsdRate 不在 caps.dsdRates
    /// 裡時引擎不自動降速，這首照裝置不支援跳過（AC-02-2）。
    virtual std::optional<AudioFormat> outputFormat(const AudioFormat& source,
                                                    const DeviceCaps& caps) = 0;
    /// 準備 input → output 的轉換（output 是 outputFormat() 給的）；之前的濾波狀態丟掉。
    virtual Result<bool> prepare(const AudioFormat& input, const AudioFormat& output) = 0;
    /// 從 in（inFrames 框）轉出最多 outCapacity 框到 out；沒用完的輸入引擎下次再送。
    virtual RateConvertResult process(const double* in, qint64 inFrames, double* out,
                                      qint64 outCapacity) noexcept = 0;
    /// 轉換器的延遲（輸出框數），引擎據此對齊播放位置。
    virtual qint64 latencyFrames() const noexcept = 0;
    /// 推出濾波器裡剩下的樣本（曲尾、換格式前）：寫出最多 outCapacity 框，consumed 為 0；
    /// 引擎重複呼叫到 produced 為 0。
    virtual RateConvertResult drain(double* out, qint64 outCapacity) noexcept = 0;
    /// 清掉濾波狀態（跳轉時）。
    virtual void reset() noexcept = 0;
    /// 最近一次失敗的原因（給日誌與通知列），沒有時是空字串。
    virtual QString lastError() const = 0;

    /// 收不收 DSD 曲目（重新調變成更高的 DSD，US-31）。false 時引擎不問下面的函式、
    /// 不為 DSD 問裝置能力，DSD 照原本的輸出方式原封不動送出。固定值，任何執行緒都可以讀。
    virtual bool acceptsDsdSource() const noexcept { return false; }
    /// DSD 來源 dsd 在裝置 caps 上要先轉成哪種浮點 PCM 再交給 prepare()、process()；
    /// 引擎接著以這個格式問 outputFormat()，回的 DSD 速率高於來源才採用。
    /// 這首直通時回 std::nullopt。非即時執行緒（和 outputFormat() 相同）。
    virtual std::optional<AudioFormat> pcmForDsdSource(const DsdFormat& dsd,
                                                       const DeviceCaps& caps) {
        (void)dsd;
        (void)caps;
        return std::nullopt;
    }
};

} // namespace auralis
