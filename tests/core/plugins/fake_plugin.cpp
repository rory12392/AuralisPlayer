// 測試用的假外掛 DLL：同一份原始碼依 FAKE_PLUGIN_MODE 建成幾個行為不同的 DLL（T-103）。
// T-136 起是 ABI 2，只用外掛 SDK 的 C 契約。
//   ok        正確的 output 外掛：工廠名稱是外掛 id、沒有裝置
//   throw     進入點丟出例外（違反契約，主程式的 SEH 保護接住）
//   null      進入點回傳 AURALIS_OK 但沒有交出資訊
//   error     進入點回傳錯誤碼 AURALIS_ERR_FAILED
//   abi       交出的 ABI 版本和主程式不同
//   abi1      ABI 1 的外掛：只匯出舊的進入點 auralis_plugin_entry（被呼叫就讓測試程式結束）
//   small     資訊結構的 structSize 比 ABI 2 第一版小
//   smallapi  output 能力表的 structSize 比 ABI 2 第一版小
//   fnfail    進入點正常，建立工廠（createFactory）回傳錯誤碼（函式回錯）
//   dsp       正確的 dsp 外掛（T-127），兩種處理都沒提供
//   crashinit 進入點裡直接結束行程（當掉偵測，T-177）：SEH 接不到，下次啟動要停用它
//   crashplay 正確的 output 外掛，有一個裝置「當掉測試」：開始播放約 1 秒後在外掛自己的
//             音訊執行緒裡（呼叫過 render 之後）直接結束行程（T-177，給里程碑在主程式上實測）
//   crashstart 和 crashplay 同一個裝置，在後端的 start() 裡直接結束行程（T-216）：
//             標記要在這之前寫好
//   holdplay  和 crashplay 同一個裝置，但不當掉：一直取音訊到停止為止（登出、一次性模式，T-204）
//   dllsearch 進入點用檔名載入 auralis_search_probe.dll，載得到就回錯誤碼（DLL 搜尋位置，T-204）
#include <auralis_plugin/dsp.h>
#include <auralis_plugin/output.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>

#include <windows.h>

#if FAKE_PLUGIN_ABI1
// ABI 1 的進入點（沒有參數、交出 C++ 物件）。主程式要不呼叫它就拒載，被呼叫就是錯。
extern "C" __declspec(dllexport) const void* auralis_plugin_entry() {
    std::abort();
}
#else

namespace {

constexpr const char* kMode = FAKE_PLUGIN_MODE;

bool mode(const char* name) {
    return std::strcmp(kMode, name) == 0;
}

[[noreturn]] void failEntry() {
    throw std::runtime_error("假外掛初始化失敗");
}

/// 模擬外掛讓程式當掉：直接結束行程，結束碼 3，不跳錯誤對話框。
/// 不用「關掉錯誤報告的 abort」：它會先停掉其他執行緒再跑各 DLL 的收尾，收尾等鎖時行程不會結束，
/// 測試就卡住。一般的 abort 不跑收尾，但會經過 Windows 錯誤報告。
[[noreturn]] void crashNow() {
    TerminateProcess(GetCurrentProcess(), 3);
}

/// 有裝置、可以播放的模式。
bool playable() {
    return mode("crashplay") || mode("crashstart") || mode("holdplay");
}

/// crashplay、crashstart、holdplay 的裝置（只有一個）。
const AuralisOutputDevice kCrashDevice{sizeof(AuralisOutputDevice), "crash", "當掉測試"};
/// crashplay、crashstart、holdplay 的後端（只有一個，靜態物件）。
struct FakeBackend {
    int unused;
} g_backend;
/// render 的目的緩衝區：最多 8 聲道、64 位元、64 框。
double g_renderBuffer[64 * 8];
/// holdplay 的音訊執行緒與停止旗標。
std::thread g_holdThread;
std::atomic<bool> g_holdStop{false};

// 工廠只有一個（靜態物件），沒有裝置；後端永遠建不出來
struct FakeFactory {
    int unused;
} g_factory;

void AURALIS_CALL factoryDestroy(AuralisOutputFactory*) {}
const char* AURALIS_CALL factoryName(AuralisOutputFactory*) {
    return FAKE_PLUGIN_ID;
}
const char* AURALIS_CALL factoryNote(AuralisOutputFactory*) {
    return "";
}
AuralisResult AURALIS_CALL factoryDevices(AuralisOutputFactory*,
                                          const AuralisOutputDevice** devices, uint32_t* count) {
    if (playable()) {
        *devices = &kCrashDevice;
        *count = 1;
        return AURALIS_OK;
    }
    *devices = nullptr;
    *count = 0;
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL factoryCreate(AuralisOutputFactory*, const char* deviceId,
                                         AuralisOutputBackend** backend) {
    if (playable() && deviceId != nullptr && std::strcmp(deviceId, kCrashDevice.id) == 0) {
        *backend = reinterpret_cast<AuralisOutputBackend*>(&g_backend);
        return AURALIS_OK;
    }
    return AURALIS_ERR_NOT_FOUND;
}
const char* AURALIS_CALL factoryLastError(AuralisOutputFactory*) {
    return "假外掛沒有裝置";
}

void AURALIS_CALL backendDestroy(AuralisOutputBackend*) {}
const char* AURALIS_CALL backendName(AuralisOutputBackend*) {
    return FAKE_PLUGIN_ID;
}
AuralisResult AURALIS_CALL backendOpen(AuralisOutputBackend*, const AuralisAudioFormat* requested,
                                       AuralisAudioFormat* actual) {
    if (playable() && requested != nullptr && actual != nullptr && requested->dsdRate == 0 &&
        requested->channels <= 8) {
        const uint32_t size = actual->structSize;
        *actual = *requested;
        actual->structSize = size;
        return AURALIS_OK;
    }
    return AURALIS_ERR_BAD_STATE;
}
AuralisResult AURALIS_CALL backendStart(AuralisOutputBackend*, const AuralisRenderSource* source) {
    if (!playable() || source == nullptr) {
        return AURALIS_ERR_BAD_STATE;
    }
    if (mode("holdplay")) {
        const AuralisRenderSource held = *source;
        g_holdStop = false;
        g_holdThread = std::thread([held] {
            while (!g_holdStop) {
                held.render(held.context, g_renderBuffer, 64);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
        });
        return AURALIS_OK;
    }
    if (mode("crashstart")) {
        crashNow();
    }
    // 播放狀態先變成播放中，之後才在「音訊執行緒」裡當掉
    const AuralisRenderSource copy = *source;
    std::thread([copy] {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        copy.render(copy.context, g_renderBuffer, 64);
        crashNow();
    }).detach();
    return AURALIS_OK;
}
/// 停止與關閉都用這個；沒有在播放時什麼都不做。
void AURALIS_CALL backendStop(AuralisOutputBackend*) {
    g_holdStop = true;
    if (g_holdThread.joinable()) {
        g_holdThread.join();
    }
}
AuralisResult AURALIS_CALL backendPlaybackError(AuralisOutputBackend*, const char**) {
    return AURALIS_OK;
}
const char* AURALIS_CALL backendText(AuralisOutputBackend*) {
    return "";
}

AuralisResult AURALIS_CALL createFactory(const AuralisOutputFactoryParams*,
                                         AuralisOutputFactory** factory) {
    if (mode("fnfail")) {
        return AURALIS_ERR_FAILED;
    }
    *factory = reinterpret_cast<AuralisOutputFactory*>(&g_factory);
    return AURALIS_OK;
}

const AuralisOutputFactoryApi kFactoryApi{sizeof(AuralisOutputFactoryApi),
                                          factoryDestroy,
                                          factoryName,
                                          factoryNote,
                                          factoryDevices,
                                          factoryCreate,
                                          factoryLastError};
const AuralisOutputBackendApi kBackendApi{sizeof(AuralisOutputBackendApi),
                                          backendDestroy,
                                          backendName,
                                          backendOpen,
                                          backendStart,
                                          backendStop,
                                          backendStop,
                                          backendPlaybackError,
                                          backendText,
                                          backendText};

AuralisOutputPluginApi g_outputApi{sizeof(AuralisOutputPluginApi), 0, createFactory, &kFactoryApi,
                                   &kBackendApi};
const AuralisDspPluginApi kDspApi{sizeof(AuralisDspPluginApi), 0, nullptr, nullptr};

AuralisPluginInfo g_info{sizeof(AuralisPluginInfo), AURALIS_SDK_ABI_VERSION, FAKE_PLUGIN_ID,
                         AURALIS_PLUGIN_TYPE_OUTPUT, &g_outputApi};

} // namespace

extern "C" AURALIS_PLUGIN_EXPORT AuralisResult AURALIS_CALL
auralis_plugin_entry2(const AuralisHostApi* host, const AuralisPluginInfo** info) {
    if (host == nullptr || host->structSize < AURALIS_HOST_API_MIN_SIZE) {
        return AURALIS_ERR_UNSUPPORTED;
    }
    if (mode("throw")) {
        failEntry();
    }
    if (mode("crashinit")) {
        crashNow();
    }
    if (mode("dllsearch") && LoadLibraryW(L"auralis_search_probe.dll") != nullptr) {
        return AURALIS_ERR_FAILED;
    }
    if (mode("null")) {
        *info = nullptr;
        return AURALIS_OK;
    }
    if (mode("error")) {
        return AURALIS_ERR_FAILED;
    }
    if (mode("abi")) {
        g_info.abiVersion = AURALIS_SDK_ABI_VERSION + 98;
    }
    if (mode("small")) {
        g_info.structSize = static_cast<uint32_t>(offsetof(AuralisPluginInfo, capability));
    }
    if (mode("smallapi")) {
        g_outputApi.structSize =
            static_cast<uint32_t>(offsetof(AuralisOutputPluginApi, backendApi));
    }
    if (mode("dsp")) {
        g_info.type = AURALIS_PLUGIN_TYPE_DSP;
        g_info.capability = &kDspApi;
    }
    *info = &g_info;
    return AURALIS_OK;
}
#endif
