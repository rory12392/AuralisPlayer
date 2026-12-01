#pragma once

// 升頻的測試共用（T-134）：假的 dsp 升頻外掛（C 函式表）、假的處理器鏈、通知列與導覽。
// 假外掛照官方外掛的規則選輸出格式：caps 裡來源 2 的次方倍中最高的，沒有就不轉換。

#include "upsample_controller.h"

#include <auralis/audio_processor.h>
#include <auralis/navigator.h>
#include <auralis/notifier.h>
#include <auralis_plugin/dsp.h>

#include <QString>
#include <QVariantMap>

#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <vector>

/// 假外掛的轉換器物件（外掛自己定義的不透明型別）。
struct AuralisRateConverter {
    uint32_t inRate = 0;
    uint32_t outRate = 0;
    uint16_t channels = 0;
};

namespace auralis::test::dsp {

/// 假外掛的紀錄與故障開關（每個測試開頭 reset）。
struct FakeUpsamplerState {
    std::vector<uint32_t> lastRates;
    int creates = 0;
    int destroys = 0;
    int resets = 0;
    int processes = 0;
    bool failCreate = false;
    bool failProcess = false;

    void reset() { *this = FakeUpsamplerState{}; }
};

inline FakeUpsamplerState& fakeUpsampler() {
    static FakeUpsamplerState state;
    return state;
}

namespace fake_detail {

inline AuralisResult AURALIS_CALL outputFormat(const AuralisAudioFormat* source,
                                               const AuralisDeviceCaps* caps,
                                               AuralisAudioFormat* output) {
    auto& state = fakeUpsampler();
    state.lastRates.assign(caps->rates, caps->rates + caps->rateCount);
    uint32_t best = 0;
    for (uint32_t i = 0; i < caps->rateCount; ++i) {
        const uint32_t rate = caps->rates[i];
        if (source->dsdRate == 0 && source->rate > 0 && rate > source->rate &&
            rate % source->rate == 0) {
            const uint32_t ratio = rate / source->rate;
            if ((ratio & (ratio - 1)) == 0) {
                best = std::max(best, rate);
            }
        }
    }
    if (best == 0) {
        return AURALIS_ERR_UNSUPPORTED;
    }
    *output = *source;
    output->structSize = sizeof(AuralisAudioFormat);
    output->rate = best;
    output->bits = 24;
    output->container = 32;
    output->isFloat = 0;
    return AURALIS_OK;
}

inline AuralisResult AURALIS_CALL create(const AuralisAudioFormat* input,
                                         const AuralisAudioFormat* output,
                                         AuralisRateConverter** converter) {
    auto& state = fakeUpsampler();
    if (state.failCreate) {
        return AURALIS_ERR_FAILED;
    }
    ++state.creates;
    // 外掛的物件跨過 C 邊界交出去，由 destroy 收回
    *converter = std::make_unique<AuralisRateConverter>(
                     AuralisRateConverter{input->rate, output->rate, input->channels})
                     .release();
    return AURALIS_OK;
}

inline void AURALIS_CALL destroy(AuralisRateConverter* converter) {
    ++fakeUpsampler().destroys;
    std::unique_ptr<AuralisRateConverter> owned(converter);
}

inline AuralisResult AURALIS_CALL process(AuralisRateConverter* converter, const double*,
                                          int64_t inFrames, double* out, int64_t outCapacity,
                                          AuralisProcessResult* result) {
    auto& state = fakeUpsampler();
    ++state.processes;
    if (state.failProcess) {
        return AURALIS_ERR_FAILED;
    }
    const int64_t ratio = converter->outRate / converter->inRate;
    const int64_t used = std::min(inFrames, outCapacity / ratio);
    std::memset(out, 0,
                static_cast<std::size_t>(used * ratio * converter->channels) * sizeof(double));
    result->consumed = used;
    result->produced = used * ratio;
    return AURALIS_OK;
}

inline int64_t AURALIS_CALL latencyFrames(AuralisRateConverter*) {
    return 64;
}

inline AuralisResult AURALIS_CALL drain(AuralisRateConverter*, double*, int64_t,
                                        AuralisProcessResult* result) {
    result->consumed = 0;
    result->produced = 0;
    return AURALIS_OK;
}

inline void AURALIS_CALL resetConverter(AuralisRateConverter*) {
    ++fakeUpsampler().resets;
}

inline const char* AURALIS_CALL lastError(AuralisRateConverter* converter) {
    if (converter == nullptr) {
        return fakeUpsampler().failCreate ? "假外掛：建立失敗" : "";
    }
    return fakeUpsampler().failProcess ? "假外掛：處理失敗" : "";
}

} // namespace fake_detail

inline const AuralisRateConverterApi* fakeUpsamplerApi() {
    static const AuralisRateConverterApi api{sizeof(AuralisRateConverterApi),
                                             fake_detail::outputFormat,
                                             fake_detail::create,
                                             fake_detail::destroy,
                                             fake_detail::process,
                                             fake_detail::latencyFrames,
                                             fake_detail::drain,
                                             fake_detail::resetConverter,
                                             fake_detail::lastError};
    return &api;
}

/// 官方 id 的假外掛（名稱照官方外掛）。
inline mod::dsp::UpsamplePlugin officialPlugin() {
    return {QStringLiteral("AuralisUpsampler"), QStringLiteral("升頻（libsoxr）"),
            fakeUpsamplerApi()};
}

/// 研究用的假外掛（和官方用同一張假表，id 與名稱不同）。
inline mod::dsp::UpsamplePlugin researchPlugin() {
    return {QStringLiteral("ResearchUpsampler"), QStringLiteral("研究用升頻"), fakeUpsamplerApi()};
}

/// 記下交給處理器鏈的轉換器與重做請求。
class FakeProcessorChain final : public ProcessorChain {
public:
    using ProcessorChain::add;
    void add(std::shared_ptr<IProcessorFactory>, int) override {}
    void setRateConverter(std::shared_ptr<RateConverter> converter) override {
        ++converterCalls;
        current = std::move(converter);
    }
    void requestRedo() noexcept override { ++redoRequests; }

    int converterCalls = 0;
    int redoRequests = 0;
    std::shared_ptr<RateConverter> current;
};

class FakeNotifier final : public Notifier {
public:
    void notify(const QString& text, Kind kind, const QString& actionText,
                std::function<void()> action) override {
        lastText = text;
        lastKind = kind;
        lastAction = actionText;
        lastCallback = std::move(action);
        ++count;
    }

    QString lastText;
    Kind lastKind = Kind::Info;
    QString lastAction;
    std::function<void()> lastCallback;
    int count = 0;
};

class FakeNavigator final : public Navigator {
public:
    bool open(const QString& pageId, const QVariantMap& params) override {
        lastPage = pageId;
        lastParams = params;
        return true;
    }
    bool back() override { return false; }
    QString currentPage() const override { return lastPage; }

    QString lastPage;
    QVariantMap lastParams;
};

} // namespace auralis::test::dsp
