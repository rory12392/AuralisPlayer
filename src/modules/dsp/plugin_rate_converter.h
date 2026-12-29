#pragma once

#include <auralis/rate_converter.h>
#include <auralis_plugin/dsp.h>

#include <QList>
#include <QString>

namespace auralis::mod::dsp {

/// 裝置取樣率裡不高於 maxRate 的（順序不變）。使用者的上限由主程式這一側處理：ABI 2 的
/// outputFormat 沒有上限參數，外掛只在交給它的清單裡取最高的同族取樣率。
QList<quint32> ratesUpTo(const QList<quint32>& rates, quint32 maxRate);

/// 作用中的 dsp 外掛的取樣率轉換表包成核心的 RateConverter（AC-20-0、AC-20-1）：
/// 函式一一轉呼叫，outputFormat 先把高於上限的裝置取樣率濾掉。上限固定在這個物件裡，
/// 改上限時換一個新的包裝交給處理器鏈（核心從目前位置重開）。
/// 執行緒：照 RateConverter 的規則；process、drain、reset、latencyFrames 只轉呼叫，不配置。
class PluginRateConverter final : public RateConverter {
public:
    /// api 是外掛的靜態表（外掛 DLL 到程式結束都不卸載）。
    /// remodulateDsd：使用者開了「DSD 重新調變」（US-31），DSD 曲目也交給這個外掛。
    PluginRateConverter(const AuralisRateConverterApi* api, QString name, quint32 maxRate,
                        bool remodulateDsd = false);
    ~PluginRateConverter() override;
    PluginRateConverter(const PluginRateConverter&) = delete;
    PluginRateConverter& operator=(const PluginRateConverter&) = delete;

    QString name() const override { return m_name; }
    std::optional<AudioFormat> outputFormat(const AudioFormat& source,
                                            const DeviceCaps& caps) override;
    Result<bool> prepare(const AudioFormat& input, const AudioFormat& output) override;
    RateConvertResult process(const double* in, qint64 inFrames, double* out,
                              qint64 outCapacity) noexcept override;
    qint64 latencyFrames() const noexcept override;
    RateConvertResult drain(double* out, qint64 outCapacity) noexcept override;
    void reset() noexcept override;
    QString lastError() const override;
    bool acceptsDsdSource() const noexcept override { return m_remodulateDsd; }
    std::optional<AudioFormat> pcmForDsdSource(const DsdFormat& dsd,
                                               const DeviceCaps& caps) override;

    quint32 maxRate() const { return m_maxRate; }

private:
    void release() noexcept;

    const AuralisRateConverterApi* m_api;
    QString m_name;
    quint32 m_maxRate;
    bool m_remodulateDsd;
    AuralisRateConverter* m_converter = nullptr;
    /// prepare 失敗的原因（那時沒有轉換器物件可以問）。
    QString m_prepareError;
};

} // namespace auralis::mod::dsp
