// 官方升頻外掛的進入點（T-130，US-20）：AuralisUpsampler.dll 只匯出 auralis_plugin_entry2，
// 交出外掛 SDK 的 dsp 能力表（只有取樣率轉換）。演算法是 libsoxr（LGPL-2.1，動態連結 soxr.dll，
// 放在外掛資料夾）。每個函式在外掛邊界內接住例外、轉成錯誤碼。
#include "rate_choice.h"
#include "soxr_converter.h"

#include <auralis_plugin/dsp.h>

#include <memory>
#include <new>

/// 外掛 SDK 的不透明轉換器。
struct AuralisRateConverter {
    std::unique_ptr<auralis::plugin::upsampler::SoxrConverter> impl;
};

namespace auralis::plugin::upsampler {

namespace {

/// create 失敗時沒有物件可以放原因，lastError(NULL) 回這一份（只在非即時執行緒寫）。
thread_local char g_createError[256] = "";

void setCreateError(const char* message) noexcept {
    std::size_t i = 0;
    for (; message[i] != '\0' && i + 1 < sizeof(g_createError); ++i) {
        g_createError[i] = message[i];
    }
    g_createError[i] = '\0';
}

bool validFormat(const AuralisAudioFormat* format) noexcept {
    return format != nullptr && format->structSize >= AURALIS_AUDIO_FORMAT_MIN_SIZE &&
           format->rate > 0 && format->channels > 0 && format->dsdRate == 0;
}

AuralisResult AURALIS_CALL outputFormat(const AuralisAudioFormat* source,
                                        const AuralisDeviceCaps* caps, AuralisAudioFormat* output) {
    try {
        if (source == nullptr || caps == nullptr || output == nullptr ||
            source->structSize < AURALIS_AUDIO_FORMAT_MIN_SIZE ||
            caps->structSize < AURALIS_DEVICE_CAPS_MIN_SIZE ||
            output->structSize < AURALIS_AUDIO_FORMAT_MIN_SIZE ||
            (caps->rateCount > 0 && caps->rates == nullptr)) {
            return AURALIS_ERR_INVALID_ARGUMENT;
        }
        const RateChoice choice =
            chooseOutput(*source, caps->rates, caps->rateCount, caps->maxBits);
        if (!choice.convert) {
            return AURALIS_ERR_UNSUPPORTED;
        }
        const uint32_t size = output->structSize;
        *output = *source;
        output->structSize = size;
        output->rate = choice.rate;
        output->bits = choice.bits;
        output->container = choice.bits > 16 ? 32 : 16;
        output->isFloat = 0;
        output->dsdRate = 0;
        return AURALIS_OK;
    } catch (...) {
        return AURALIS_ERR_EXCEPTION;
    }
}

AuralisResult AURALIS_CALL create(const AuralisAudioFormat* input, const AuralisAudioFormat* output,
                                  AuralisRateConverter** converter) {
    if (converter == nullptr) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    *converter = nullptr;
    try {
        if (!validFormat(input) || !validFormat(output) || input->channels != output->channels ||
            output->rate <= input->rate) {
            setCreateError("輸入或輸出格式不對");
            return AURALIS_ERR_INVALID_ARGUMENT;
        }
        auto impl = std::make_unique<SoxrConverter>(input->rate, output->rate, input->channels);
        if (!impl->ok()) {
            setCreateError(impl->error());
            return AURALIS_ERR_FAILED;
        }
        *converter = new AuralisRateConverter{std::move(impl)};
        return AURALIS_OK;
    } catch (const std::bad_alloc&) {
        setCreateError("記憶體不足");
        return AURALIS_ERR_OUT_OF_MEMORY;
    } catch (...) {
        setCreateError("建立轉換器時發生例外");
        return AURALIS_ERR_EXCEPTION;
    }
}

void AURALIS_CALL destroy(AuralisRateConverter* converter) {
    try {
        delete converter;
    } catch (...) {
        // 解構不丟例外；就算丟了也不讓它穿過外掛邊界
    }
}

bool validResult(const AuralisProcessResult* result) noexcept {
    return result != nullptr && result->structSize >= AURALIS_PROCESS_RESULT_MIN_SIZE;
}

AuralisResult AURALIS_CALL process(AuralisRateConverter* converter, const double* in,
                                   int64_t inFrames, double* out, int64_t outCapacity,
                                   AuralisProcessResult* result) {
    if (converter == nullptr || !validResult(result) || in == nullptr || out == nullptr ||
        inFrames < 0 || outCapacity < 0) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    // SoxrConverter::process 是 noexcept（soxr 是 C，不丟例外），即時路徑不需要 try
    if (!converter->impl->process(in, inFrames, out, outCapacity, result->consumed,
                                  result->produced)) {
        return AURALIS_ERR_FAILED;
    }
    return AURALIS_OK;
}

int64_t AURALIS_CALL latencyFrames(AuralisRateConverter* converter) {
    return converter == nullptr ? 0 : converter->impl->latencyFrames();
}

AuralisResult AURALIS_CALL drain(AuralisRateConverter* converter, double* out, int64_t outCapacity,
                                 AuralisProcessResult* result) {
    if (converter == nullptr || !validResult(result) || out == nullptr || outCapacity < 0) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    result->consumed = 0;
    if (!converter->impl->drain(out, outCapacity, result->produced)) {
        return AURALIS_ERR_FAILED;
    }
    return AURALIS_OK;
}

void AURALIS_CALL reset(AuralisRateConverter* converter) {
    if (converter != nullptr) {
        converter->impl->reset();
    }
}

const char* AURALIS_CALL lastError(AuralisRateConverter* converter) {
    return converter == nullptr ? g_createError : converter->impl->error();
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
    AURALIS_UPSAMPLER_PLUGIN_ID,
    AURALIS_PLUGIN_TYPE_DSP,
    &kDspApi,
};

} // namespace

} // namespace auralis::plugin::upsampler

extern "C" AURALIS_PLUGIN_EXPORT AuralisResult AURALIS_CALL
auralis_plugin_entry2(const AuralisHostApi* host, const AuralisPluginInfo** info) {
    if (info == nullptr) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    if (host == nullptr || host->structSize < AURALIS_HOST_API_MIN_SIZE ||
        host->abiVersion != AURALIS_SDK_ABI_VERSION) {
        return AURALIS_ERR_UNSUPPORTED;
    }
    *info = &auralis::plugin::upsampler::kInfo;
    return AURALIS_OK;
}
