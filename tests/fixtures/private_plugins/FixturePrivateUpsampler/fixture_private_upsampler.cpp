// 測試用的假研究用外掛（T-131）：最小的 dsp 取樣率轉換外掛，只驗證研究用外掛的建置掛點與載入，
// 不是升頻演算法。把每個樣本框重複一次（取樣率 ×2，零階保持），延遲 0、曲尾沒有剩下的樣本。
// 只用外掛 SDK 的 C 契約（ABI 2）；沒有會丟例外的呼叫（配置用 nothrow），例外不會穿過外掛邊界。
#include <auralis_plugin/dsp.h>

#include <new>

/// 外掛 SDK 的不透明轉換器。
struct AuralisRateConverter {
    uint16_t channels = 0;
};

namespace {

constexpr uint32_t kFactor = 2;

bool validFormat(const AuralisAudioFormat* format) noexcept {
    return format != nullptr && format->structSize >= AURALIS_AUDIO_FORMAT_MIN_SIZE &&
           format->rate > 0 && format->channels > 0 && format->dsdRate == 0;
}

AuralisResult AURALIS_CALL outputFormat(const AuralisAudioFormat* source,
                                        const AuralisDeviceCaps* caps, AuralisAudioFormat* output) {
    if (!validFormat(source) || caps == nullptr || output == nullptr ||
        caps->structSize < AURALIS_DEVICE_CAPS_MIN_SIZE ||
        output->structSize < AURALIS_AUDIO_FORMAT_MIN_SIZE ||
        (caps->rateCount > 0 && caps->rates == nullptr)) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    const uint32_t target = source->rate * kFactor;
    bool supported = false;
    for (uint32_t i = 0; i < caps->rateCount; ++i) {
        supported = supported || caps->rates[i] == target;
    }
    if (!supported) {
        return AURALIS_ERR_UNSUPPORTED;
    }
    const uint32_t size = output->structSize;
    *output = *source;
    output->structSize = size;
    output->rate = target;
    output->bits = 24;
    output->container = 32;
    output->isFloat = 0;
    return AURALIS_OK;
}

AuralisResult AURALIS_CALL create(const AuralisAudioFormat* input, const AuralisAudioFormat* output,
                                  AuralisRateConverter** converter) {
    if (converter == nullptr) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    *converter = nullptr;
    if (!validFormat(input) || !validFormat(output) || input->channels != output->channels ||
        output->rate != input->rate * kFactor) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    *converter = new (std::nothrow) AuralisRateConverter{input->channels};
    return *converter == nullptr ? AURALIS_ERR_OUT_OF_MEMORY : AURALIS_OK;
}

void AURALIS_CALL destroy(AuralisRateConverter* converter) {
    delete converter;
}

AuralisResult AURALIS_CALL process(AuralisRateConverter* converter, const double* in,
                                   int64_t inFrames, double* out, int64_t outCapacity,
                                   AuralisProcessResult* result) {
    if (converter == nullptr || result == nullptr ||
        result->structSize < AURALIS_PROCESS_RESULT_MIN_SIZE || in == nullptr || out == nullptr ||
        inFrames < 0 || outCapacity < 0) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    const int64_t frames = inFrames < outCapacity / kFactor ? inFrames : outCapacity / kFactor;
    const int64_t channels = converter->channels;
    for (int64_t frame = 0; frame < frames; ++frame) {
        for (int64_t copy = 0; copy < kFactor; ++copy) {
            for (int64_t ch = 0; ch < channels; ++ch) {
                out[(frame * kFactor + copy) * channels + ch] = in[frame * channels + ch];
            }
        }
    }
    result->consumed = frames;
    result->produced = frames * kFactor;
    return AURALIS_OK;
}

int64_t AURALIS_CALL latencyFrames(AuralisRateConverter*) {
    return 0;
}

AuralisResult AURALIS_CALL drain(AuralisRateConverter* converter, double* out, int64_t outCapacity,
                                 AuralisProcessResult* result) {
    if (converter == nullptr || result == nullptr ||
        result->structSize < AURALIS_PROCESS_RESULT_MIN_SIZE || out == nullptr || outCapacity < 0) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    result->consumed = 0;
    result->produced = 0;
    return AURALIS_OK;
}

void AURALIS_CALL reset(AuralisRateConverter*) {}

const char* AURALIS_CALL lastError(AuralisRateConverter*) {
    return "";
}

constexpr AuralisRateConverterApi kRateConverterApi = {
    sizeof(AuralisRateConverterApi),
    outputFormat,
    create,
    destroy,
    process,
    latencyFrames,
    drain,
    reset,
    lastError,
};

constexpr AuralisDspPluginApi kDspApi = {
    sizeof(AuralisDspPluginApi),
    0,
    nullptr,
    &kRateConverterApi,
};

constexpr AuralisPluginInfo kInfo = {
    sizeof(AuralisPluginInfo),
    AURALIS_SDK_ABI_VERSION,
    AURALIS_PRIVATE_PLUGIN_ID,
    AURALIS_PLUGIN_TYPE_DSP,
    &kDspApi,
};

} // namespace

extern "C" AURALIS_PLUGIN_EXPORT AuralisResult AURALIS_CALL
auralis_plugin_entry2(const AuralisHostApi* host, const AuralisPluginInfo** info) {
    if (info == nullptr) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    if (host == nullptr || host->structSize < AURALIS_HOST_API_MIN_SIZE ||
        host->abiVersion != AURALIS_SDK_ABI_VERSION) {
        return AURALIS_ERR_UNSUPPORTED;
    }
    *info = &kInfo;
    return AURALIS_OK;
}
