#pragma once

#include <auralis/audio_processor.h>
#include <auralis_plugin/dsp.h>

#include <QList>
#include <QString>

#include <atomic>
#include <memory>
#include <utility>

namespace auralis {
class PluginRegistry;
} // namespace auralis

namespace auralis::mod::dsp {

/// 外掛處理器在處理器鏈的排序權重：等化器 200 之後；取樣率轉換器本來就接在所有處理器之後。
/// 好幾個時都用這個權重、依名稱的順序註冊（同權重照註冊順序）。
inline constexpr int kPluginProcessorOrder = 300;

/// 這次啟動已載入、有固定框數處理表的 dsp 外掛（T-180，US-25）。
struct ProcessorPlugin {
    QString id;
    QString name;
    QString version;
    bool thirdParty = false;
    const AuralisDspProcessorApi* api = nullptr;
};

/// 處理表能不能用：structSize 至少 AURALIS_DSP_PROCESSOR_API_MIN_SIZE，而且每個函式都有。
/// 欄位不足時整個不用（核心載入時已檢查大小，這裡再擋一次函式是 NULL 的）。
bool usableProcessorApi(const AuralisDspProcessorApi* api);

/// registry 裡有可用固定框數處理表的 dsp 外掛，依名稱排序（同名時依 id）。官方的也算，不排除。
QList<ProcessorPlugin> processorPlugins(const PluginRegistry& registry);

/// 一個外掛處理器的開關與錯誤旗標，由設定（UI 執行緒）、工廠與每首曲目的處理器（解碼執行緒）共用。
/// 只有原子變數：process() 讀寫它不配置、不加鎖。
class PluginProcessorShared {
public:
    explicit PluginProcessorShared(QString name) : m_name(std::move(name)) {}

    const QString& name() const { return m_name; }

    bool enabled() const noexcept { return m_enabled.load(std::memory_order_acquire); }
    /// UI 執行緒：打開時一併清掉上次的錯誤（使用者重新勾選＝再試一次）。
    void setEnabled(bool on) noexcept;

    /// 外掛建立或處理時回錯（解碼執行緒）：記下錯誤碼，之後的樣本直通，直到 UI 關掉開關。
    void markFailed(int code) noexcept;
    bool failed() const noexcept { return m_failed.load(std::memory_order_acquire); }
    /// UI 執行緒：取走還沒處理的錯誤（第一次回 true 與錯誤碼，之後回 false），用來發一次通知。
    bool takeFailure(int& code) noexcept;

private:
    QString m_name;
    std::atomic<bool> m_enabled{false};
    std::atomic<bool> m_failed{false};
    std::atomic<bool> m_reported{false};
    std::atomic<int> m_errorCode{0};
};

/// 外掛的固定框數處理器包成核心的 IProcessor（AC-20-7、AC-25-4）：每首曲目一個實例。
/// - prepare()：釋放舊物件、以這首的格式 create（解碼執行緒，非即時；開關關著也建立，
///   播放中打開時立即作用）。建立失敗而開關開著時記成錯誤（只關掉自己）。
/// - isActive()：建立成功、開關開著、沒有出錯；關著時引擎整數直通（位元完美）。
/// - process()：只轉呼叫外掛，不配置、不加鎖、不 I/O、不呼叫 Qt；剛從關閉變成作用時先 reset 外掛
///   （關著時引擎沒有交樣本，濾波狀態是舊的）。外掛回錯時記錯誤旗標、這個區塊與之後的樣本直通
///   （外掛可能已改了一部分，這一區塊照外掛留下的值）。
/// - 解構：釋放外掛物件；出過錯時在這裡（非即時）讀外掛的 lastError 寫日誌。
class PluginProcessor final : public IProcessor {
public:
    PluginProcessor(const AuralisDspProcessorApi* api,
                    std::shared_ptr<PluginProcessorShared> shared);
    ~PluginProcessor() override;
    PluginProcessor(const PluginProcessor&) = delete;
    PluginProcessor& operator=(const PluginProcessor&) = delete;

    void prepare(const AudioFormat& format) override;
    bool isActive() const noexcept override;
    QString reason() const override;
    void process(double* samples, qint64 frames, int channels) noexcept override;

private:
    void release() noexcept;

    const AuralisDspProcessorApi* m_api;
    std::shared_ptr<PluginProcessorShared> m_shared;
    AuralisDspProcessor* m_processor = nullptr;
    int m_channels = 0;
    /// 上一個區塊有交給外掛處理（解碼執行緒自己用）。
    bool m_wasRunning = false;
    /// 這個實例的外掛物件回過錯（解構時讀 lastError）。
    bool m_failedHere = false;
    /// 外掛物件已建立；isActive() 可能從別的執行緒讀。
    std::atomic<bool> m_ready{false};
};

/// 註冊到 ProcessorChain 的工廠（名稱是外掛名稱，權重 kPluginProcessorOrder）。
class PluginProcessorFactory final : public IProcessorFactory {
public:
    PluginProcessorFactory(const AuralisDspProcessorApi* api,
                           std::shared_ptr<PluginProcessorShared> shared);
    QString name() const override;
    std::unique_ptr<IProcessor> create() override;

private:
    const AuralisDspProcessorApi* m_api;
    std::shared_ptr<PluginProcessorShared> m_shared;
};

} // namespace auralis::mod::dsp
