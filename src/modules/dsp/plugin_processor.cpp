// dsp 外掛的固定框數處理表 → 核心的 IProcessor（T-180，US-25、AC-20-7、AC-25-4）。
// 只換介面，照 plugin_rate_converter 的寫法；多做的是開關與「出錯只關自己」的原子旗標。
#include "plugin_processor.h"

#include <auralis/plugins.h>

#include <QLoggingCategory>

#include <algorithm>

Q_LOGGING_CATEGORY(lcDspPluginProcessor, "auralis.dsp.processor")

namespace auralis::mod::dsp {

bool usableProcessorApi(const AuralisDspProcessorApi* api) {
    return api != nullptr && api->structSize >= AURALIS_DSP_PROCESSOR_API_MIN_SIZE &&
           api->create != nullptr && api->destroy != nullptr && api->process != nullptr &&
           api->reset != nullptr && api->lastError != nullptr;
}

QList<ProcessorPlugin> processorPlugins(const PluginRegistry& registry) {
    QList<ProcessorPlugin> list;
    for (const LoadedPlugin& plugin : registry.loaded(PluginType::Dsp)) {
        // 能力表的大小核心載入時已檢查；只提供取樣率轉換的（官方升頻外掛）不算
        const auto* dsp = static_cast<const AuralisDspPluginApi*>(plugin.api);
        if (dsp == nullptr || !AURALIS_HAS_FIELD(dsp, AuralisDspPluginApi, processor) ||
            !usableProcessorApi(dsp->processor)) {
            continue;
        }
        list.append({plugin.id, plugin.name, plugin.version, plugin.thirdParty, dsp->processor});
    }
    std::sort(list.begin(), list.end(), [](const ProcessorPlugin& a, const ProcessorPlugin& b) {
        const int byName = QString::localeAwareCompare(a.name, b.name);
        return byName != 0 ? byName < 0 : a.id < b.id;
    });
    return list;
}

void PluginProcessorShared::setEnabled(bool on) noexcept {
    if (on) {
        m_failed.store(false, std::memory_order_release);
        m_reported.store(false, std::memory_order_release);
    }
    m_enabled.store(on, std::memory_order_release);
}

void PluginProcessorShared::markFailed(int code) noexcept {
    m_errorCode.store(code, std::memory_order_relaxed);
    m_failed.store(true, std::memory_order_release);
}

bool PluginProcessorShared::takeFailure(int& code) noexcept {
    if (!m_failed.load(std::memory_order_acquire) ||
        m_reported.exchange(true, std::memory_order_acq_rel)) {
        return false;
    }
    code = m_errorCode.load(std::memory_order_relaxed);
    return true;
}

PluginProcessor::PluginProcessor(const AuralisDspProcessorApi* api,
                                 std::shared_ptr<PluginProcessorShared> shared)
    : m_api(api), m_shared(std::move(shared)) {}

PluginProcessor::~PluginProcessor() {
    if (m_failedHere && m_processor != nullptr) {
        // 非即時（處理器在下一首準備時或停止時解構）：外掛的原因只寫日誌，通知列的文字是固定的
        const char* text = m_api->lastError(m_processor);
        qCWarning(lcDspPluginProcessor).noquote()
            << "外掛處理器「" + m_shared->name() + "」的錯誤原因：" +
                   (text != nullptr ? QString::fromUtf8(text) : QString());
    }
    release();
}

void PluginProcessor::release() noexcept {
    m_ready.store(false, std::memory_order_release);
    if (m_processor != nullptr) {
        m_api->destroy(m_processor);
        m_processor = nullptr;
    }
}

void PluginProcessor::prepare(const AudioFormat& format) {
    release();
    m_wasRunning = false;
    m_failedHere = false;
    m_channels = format.channels;
    if (format.rate == 0 || format.channels == 0 || m_shared->failed()) {
        // 出過錯、使用者還沒重新勾選：不再建立，這首直通
        return;
    }
    AuralisAudioFormat cFormat{};
    cFormat.structSize = sizeof(AuralisAudioFormat);
    cFormat.rate = format.rate;
    // 交給外掛的樣本一律是 64 位元浮點（dsp.h）：rate、channels 照這首，樣本格式寫實際的 double
    cFormat.bits = 64;
    cFormat.container = 64;
    cFormat.channels = format.channels;
    cFormat.isFloat = 1;
    cFormat.dsdRate = 0;
    AuralisDspProcessor* created = nullptr;
    const AuralisResult result = m_api->create(&cFormat, &created);
    if (result != AURALIS_OK || created == nullptr) {
        if (created != nullptr) {
            m_api->destroy(created);
        }
        // 開關關著時不算錯（使用者沒在用）；開著時只關掉自己（AC-25-4）。沒有物件可問 lastError，
        // 只記錯誤碼（不以 NULL 呼叫 lastError）
        qCWarning(lcDspPluginProcessor).noquote()
            << "外掛處理器「" + m_shared->name() + "」建立失敗（錯誤碼 " +
                   QString::number(static_cast<int>(result)) + "），這首不經它";
        if (m_shared->enabled()) {
            m_shared->markFailed(static_cast<int>(result));
        }
        return;
    }
    m_processor = created;
    m_ready.store(true, std::memory_order_release);
}

bool PluginProcessor::isActive() const noexcept {
    return m_ready.load(std::memory_order_acquire) && m_shared->enabled() && !m_shared->failed();
}

QString PluginProcessor::reason() const {
    return m_shared->name();
}

void PluginProcessor::process(double* samples, qint64 frames, int channels) noexcept {
    if (!isActive() || channels != m_channels) {
        m_wasRunning = false;
        return;
    }
    if (!m_wasRunning) {
        // 剛打開（或關過再開）：關著時沒有交樣本，外掛的濾波狀態是舊的
        m_api->reset(m_processor);
        m_wasRunning = true;
    }
    const AuralisResult result = m_api->process(m_processor, samples, frames);
    if (result != AURALIS_OK) {
        m_failedHere = true;
        m_wasRunning = false;
        m_shared->markFailed(static_cast<int>(result));
    }
}

PluginProcessorFactory::PluginProcessorFactory(const AuralisDspProcessorApi* api,
                                               std::shared_ptr<PluginProcessorShared> shared)
    : m_api(api), m_shared(std::move(shared)) {}

QString PluginProcessorFactory::name() const {
    return m_shared->name();
}

std::unique_ptr<IProcessor> PluginProcessorFactory::create() {
    return std::make_unique<PluginProcessor>(m_api, m_shared);
}

} // namespace auralis::mod::dsp
