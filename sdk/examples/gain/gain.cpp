// SPDX-License-Identifier: GPL-3.0-only
// AuralisPlayer 外掛 SDK 範例：固定增益的處理器外掛（音量減半，約 -6 dB）。
//
// 只用 sdk/include/ 的 C 契約，不連結主程式的任何東西。示範：
// - 進入點檢查主程式的服務表，不認得就回 AURALIS_ERR_UNSUPPORTED。
// - 非即時的函式（create）在自己裡面接住所有例外，轉成錯誤碼回傳，例外不穿過邊界。
// - 即時路徑的函式（process、reset）不配置記憶體、不加鎖、不 I/O、不丟例外。
#include <auralis_plugin/dsp.h>

#include <atomic>
#include <memory>
#include <new>

// 處理器物件：主程式只拿到不透明指標，由 destroy 釋放。
struct AuralisDspProcessor {
    uint16_t channels = 0;
};

namespace {

constexpr double kGain = 0.5;

// 外掛層級最後一次失敗的原因（create 失敗時還沒有物件）。只指向靜態字串，讀寫都不配置；
// create 與 lastError 可能在不同的非即時執行緒，所以用原子變數。
std::atomic<const char*> g_lastError{""};

AuralisResult AURALIS_CALL gainCreate(const AuralisAudioFormat* format,
                                      AuralisDspProcessor** processor) {
    try {
        if (format == nullptr || processor == nullptr ||
            format->structSize < AURALIS_AUDIO_FORMAT_MIN_SIZE || format->channels == 0) {
            g_lastError = "音訊格式不正確";
            return AURALIS_ERR_INVALID_ARGUMENT;
        }
        // 需要的記憶體在這裡（非即時）配置好；process 只用它
        auto created = std::make_unique<AuralisDspProcessor>();
        created->channels = format->channels;
        *processor = created.release();
        g_lastError = "";
        return AURALIS_OK;
    } catch (const std::bad_alloc&) {
        g_lastError = "記憶體不足";
        return AURALIS_ERR_OUT_OF_MEMORY;
    } catch (...) {
        g_lastError = "建立處理器時發生例外";
        return AURALIS_ERR_EXCEPTION;
    }
}

void AURALIS_CALL gainDestroy(AuralisDspProcessor* processor) {
    // unique_ptr 的解構不丟例外；processor 是 NULL 時什麼都不做
    std::unique_ptr<AuralisDspProcessor> owned(processor);
}

// 解碼執行緒：原地乘上固定增益。只讀寫主程式給的緩衝。
AuralisResult AURALIS_CALL gainProcess(AuralisDspProcessor* processor, double* samples,
                                       int64_t frames) noexcept {
    if (processor == nullptr || frames < 0 || (samples == nullptr && frames > 0)) {
        return AURALIS_ERR_INVALID_ARGUMENT;
    }
    const int64_t count = frames * processor->channels;
    for (int64_t i = 0; i < count; ++i) {
        samples[i] *= kGain;
    }
    return AURALIS_OK;
}

// 固定增益沒有濾波狀態，不用清。
void AURALIS_CALL gainReset(AuralisDspProcessor*) noexcept {}

// 也接受 NULL（create 失敗、還沒有物件時）：回傳外掛層級的最後一個錯誤。
const char* AURALIS_CALL gainLastError(AuralisDspProcessor*) {
    return g_lastError.load();
}

const AuralisDspProcessorApi kProcessor = {sizeof(AuralisDspProcessorApi), gainCreate, gainDestroy,
                                           gainProcess, gainReset, gainLastError};
const AuralisDspPluginApi kDsp = {sizeof(AuralisDspPluginApi), 0, &kProcessor, nullptr};
// id 與 type 要和 plugin.json 相同
const AuralisPluginInfo kInfo = {sizeof(AuralisPluginInfo), AURALIS_SDK_ABI_VERSION, "ExampleGain",
                                 AURALIS_PLUGIN_TYPE_DSP, &kDsp};

} // namespace

extern "C" AURALIS_PLUGIN_EXPORT AuralisResult AURALIS_CALL
auralis_plugin_entry2(const AuralisHostApi* host, const AuralisPluginInfo** info) {
    if (host == nullptr || info == nullptr || host->structSize < AURALIS_HOST_API_MIN_SIZE ||
        host->abiVersion != AURALIS_SDK_ABI_VERSION) {
        return AURALIS_ERR_UNSUPPORTED;
    }
    *info = &kInfo;
    return AURALIS_OK;
}
