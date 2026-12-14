#pragma once

// 外掛處理器的測試共用（T-180）：假的 dsp 固定框數處理器（C 函式表，增益 0.5，
// 照範例外掛 ExampleGain）、假的已載入外掛清單、記下註冊的處理器鏈。照 upsample_test_helpers.h。

#include "plugin_processor.h"

#include <auralis/audio_processor.h>
#include <auralis/plugins.h>
#include <auralis_plugin/dsp.h>

#include <QList>
#include <QString>

#include <memory>
#include <utility>
#include <vector>

/// 假外掛的處理器物件（外掛自己定義的不透明型別）。
struct AuralisDspProcessor {
    uint32_t rate = 0;
    uint16_t channels = 0;
};

namespace auralis::test::dsp {

/// 假處理器的紀錄與故障開關（每個測試開頭 reset）。
struct FakeProcessorState {
    int creates = 0;
    int destroys = 0;
    int resets = 0;
    int processes = 0;
    uint32_t lastRate = 0;
    uint16_t lastChannels = 0;
    int lastErrorCalls = 0;
    /// 收到 NULL 的 lastError 呼叫（主程式不該這樣問）。
    int lastErrorNullCalls = 0;
    bool failCreate = false;
    bool failProcess = false;

    void reset() { *this = FakeProcessorState{}; }
};

inline FakeProcessorState& fakeProcessor() {
    static FakeProcessorState state;
    return state;
}

namespace fake_processor_detail {

inline AuralisResult AURALIS_CALL create(const AuralisAudioFormat* format,
                                         AuralisDspProcessor** processor) {
    auto& state = fakeProcessor();
    state.lastRate = format->rate;
    state.lastChannels = format->channels;
    if (state.failCreate) {
        return AURALIS_ERR_FAILED;
    }
    ++state.creates;
    // 外掛的物件跨過 C 邊界交出去，由 destroy 收回
    *processor =
        std::make_unique<AuralisDspProcessor>(AuralisDspProcessor{format->rate, format->channels})
            .release();
    return AURALIS_OK;
}

inline void AURALIS_CALL destroy(AuralisDspProcessor* processor) {
    ++fakeProcessor().destroys;
    std::unique_ptr<AuralisDspProcessor> owned(processor);
}

inline AuralisResult AURALIS_CALL process(AuralisDspProcessor* processor, double* samples,
                                          int64_t frames) {
    auto& state = fakeProcessor();
    ++state.processes;
    if (state.failProcess) {
        return AURALIS_ERR_FAILED;
    }
    const int64_t count = frames * processor->channels;
    for (int64_t i = 0; i < count; ++i) {
        samples[i] *= 0.5;
    }
    return AURALIS_OK;
}

inline void AURALIS_CALL resetProcessor(AuralisDspProcessor*) {
    ++fakeProcessor().resets;
}

inline const char* AURALIS_CALL lastError(AuralisDspProcessor* processor) {
    auto& state = fakeProcessor();
    ++state.lastErrorCalls;
    if (processor == nullptr) {
        ++state.lastErrorNullCalls;
    }
    return state.failProcess ? "假處理器：處理失敗" : "";
}

} // namespace fake_processor_detail

inline const AuralisDspProcessorApi* fakeProcessorApi() {
    static const AuralisDspProcessorApi api{
        sizeof(AuralisDspProcessorApi),        fake_processor_detail::create,
        fake_processor_detail::destroy,        fake_processor_detail::process,
        fake_processor_detail::resetProcessor, fake_processor_detail::lastError};
    return &api;
}

/// 欄位不足的表（structSize 小於 MIN_SIZE）：整個不用。
inline const AuralisDspProcessorApi* shortProcessorApi() {
    static const AuralisDspProcessorApi api = [] {
        AuralisDspProcessorApi table = *fakeProcessorApi();
        table.structSize = AURALIS_DSP_PROCESSOR_API_MIN_SIZE - 1;
        return table;
    }();
    return &api;
}

/// 大小夠但少一個函式（process 是 NULL）的表：也不用。
inline const AuralisDspProcessorApi* missingProcessApi() {
    static const AuralisDspProcessorApi api = [] {
        AuralisDspProcessorApi table = *fakeProcessorApi();
        table.process = nullptr;
        return table;
    }();
    return &api;
}

/// 一個 dsp 外掛的能力表（外掛的靜態資料；測試裡跟著 FakeDspPlugins 活著）。
inline std::unique_ptr<AuralisDspPluginApi> dspTable(const AuralisDspProcessorApi* processor,
                                                     const AuralisRateConverterApi* converter) {
    auto table = std::make_unique<AuralisDspPluginApi>();
    table->structSize = sizeof(AuralisDspPluginApi);
    table->processor = processor;
    table->rateConverter = converter;
    return table;
}

/// 假的已載入外掛清單：loaded(Dsp) 照加入的順序回（核心是依 id 排序）。
class FakeDspPlugins final : public PluginRegistry {
public:
    void addDsp(const QString& id, const QString& name, const AuralisDspProcessorApi* processor,
                const AuralisRateConverterApi* converter = nullptr, bool thirdParty = true) {
        m_tables.push_back(dspTable(processor, converter));
        LoadedPlugin plugin;
        plugin.id = id;
        plugin.name = name;
        plugin.version = QStringLiteral("0.1.0");
        plugin.type = PluginType::Dsp;
        plugin.api = m_tables.back().get();
        plugin.thirdParty = thirdParty;
        m_loaded.append(plugin);
    }

    QList<LoadedPlugin> loaded(PluginType type) const override {
        return type == PluginType::Dsp ? m_loaded : QList<LoadedPlugin>{};
    }
    PluginState status(const QString&) const override { return PluginState::Enabled; }

private:
    std::vector<std::unique_ptr<AuralisDspPluginApi>> m_tables;
    QList<LoadedPlugin> m_loaded;
};

/// 第三方的假處理器外掛。
inline mod::dsp::ProcessorPlugin gainPlugin(const QString& id = QStringLiteral("ExampleGain"),
                                            const QString& name = QStringLiteral("範例增益")) {
    return {id, name, QStringLiteral("0.1.0"), true, fakeProcessorApi()};
}

/// 記下註冊的處理器工廠與權重、重做請求。
class RecordingProcessorChain final : public ProcessorChain {
public:
    using ProcessorChain::add;
    void add(std::shared_ptr<IProcessorFactory> factory, int order) override {
        added.push_back({std::move(factory), order});
    }
    void setRateConverter(std::shared_ptr<RateConverter>) override {}
    void requestRedo() noexcept override { ++redoRequests; }

    struct Added {
        std::shared_ptr<IProcessorFactory> factory;
        int order = 0;
    };
    std::vector<Added> added;
    int redoRequests = 0;
};

} // namespace auralis::test::dsp
