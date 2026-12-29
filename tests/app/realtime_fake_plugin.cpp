// 播放負載量測用的假輸出外掛（AC-32-7）：照實際時間的節奏向主程式取音訊然後丟掉，不碰真的裝置、
// 不出聲音。只收 PCM，所以 DSD 會以 DoP 送來（DSD128 是 352.8 kHz）。
// 和真的裝置一樣有自己的音訊執行緒與緩衝：取資料晚了就一次補上，主程式來不及準備時算它的欠載。
#include <auralis_plugin/output.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include <windows.h>

#include <avrt.h>

namespace {

constexpr const char* kId = "FakeRealtime";
constexpr std::chrono::milliseconds kPeriod{10};

const AuralisOutputDevice kDevice{sizeof(AuralisOutputDevice), "fake", "假的即時裝置"};

// 工廠與後端各只有一個（靜態物件）
struct Fake {
    AuralisAudioFormat format{};
    std::vector<unsigned char> buffer;
    int64_t bufferFrames = 0;
    std::thread thread;
    std::atomic<bool> stop{false};
} g_fake;

void run(AuralisRenderSource source) {
    DWORD taskIndex = 0;
    const HANDLE task = AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex);
    const auto started = std::chrono::steady_clock::now();
    int64_t done = 0;
    while (!g_fake.stop) {
        std::this_thread::sleep_for(kPeriod);
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - started;
        const auto due = static_cast<int64_t>(elapsed.count() * g_fake.format.rate);
        while (done < due && !g_fake.stop) {
            const int64_t frames =
                due - done < g_fake.bufferFrames ? due - done : g_fake.bufferFrames;
            source.render(source.context, g_fake.buffer.data(), frames);
            done += frames;
        }
    }
    if (task != nullptr) {
        AvRevertMmThreadCharacteristics(task);
    }
}

void AURALIS_CALL factoryDestroy(AuralisOutputFactory*) {}
const char* AURALIS_CALL factoryName(AuralisOutputFactory*) {
    return kId;
}
const char* AURALIS_CALL factoryText(AuralisOutputFactory*) {
    return "";
}
AuralisResult AURALIS_CALL factoryDevices(AuralisOutputFactory*,
                                          const AuralisOutputDevice** devices, uint32_t* count) {
    *devices = &kDevice;
    *count = 1;
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL factoryCreate(AuralisOutputFactory*, const char*,
                                         AuralisOutputBackend** backend) {
    *backend = reinterpret_cast<AuralisOutputBackend*>(&g_fake);
    return AURALIS_OK;
}

void AURALIS_CALL backendStop(AuralisOutputBackend*) {
    g_fake.stop = true;
    if (g_fake.thread.joinable()) {
        g_fake.thread.join();
    }
}
const char* AURALIS_CALL backendName(AuralisOutputBackend*) {
    return kId;
}
const char* AURALIS_CALL backendText(AuralisOutputBackend*) {
    return "";
}
AuralisResult AURALIS_CALL backendOpen(AuralisOutputBackend*, const AuralisAudioFormat* requested,
                                       AuralisAudioFormat* actual) {
    if (requested->dsdRate != 0 || requested->rate == 0) {
        return AURALIS_ERR_FORMAT_NOT_SUPPORTED;
    }
    g_fake.format = *requested;
    g_fake.bufferFrames = requested->rate / 50;
    g_fake.buffer.resize(static_cast<size_t>(g_fake.bufferFrames) * requested->channels *
                         (requested->container / 8));
    const uint32_t size = actual->structSize;
    *actual = *requested;
    actual->structSize = size;
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL backendStart(AuralisOutputBackend*, const AuralisRenderSource* source) {
    g_fake.stop = false;
    g_fake.thread = std::thread(run, *source);
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL backendPlaybackError(AuralisOutputBackend*, const char**) {
    return AURALIS_OK;
}

AuralisResult AURALIS_CALL createFactory(const AuralisOutputFactoryParams*,
                                         AuralisOutputFactory** factory) {
    *factory = reinterpret_cast<AuralisOutputFactory*>(&g_fake);
    return AURALIS_OK;
}

const AuralisOutputFactoryApi kFactoryApi{sizeof(AuralisOutputFactoryApi),
                                          factoryDestroy,
                                          factoryName,
                                          factoryText,
                                          factoryDevices,
                                          factoryCreate,
                                          factoryText};
const AuralisOutputBackendApi kBackendApi{sizeof(AuralisOutputBackendApi),
                                          backendStop,
                                          backendName,
                                          backendOpen,
                                          backendStart,
                                          backendStop,
                                          backendStop,
                                          backendPlaybackError,
                                          backendText,
                                          backendText};
const AuralisOutputPluginApi kOutputApi{sizeof(AuralisOutputPluginApi), 0, createFactory,
                                        &kFactoryApi, &kBackendApi};
const AuralisPluginInfo kInfo{sizeof(AuralisPluginInfo), AURALIS_SDK_ABI_VERSION, kId,
                              AURALIS_PLUGIN_TYPE_OUTPUT, &kOutputApi};

} // namespace

extern "C" AURALIS_PLUGIN_EXPORT AuralisResult AURALIS_CALL
auralis_plugin_entry2(const AuralisHostApi*, const AuralisPluginInfo** info) {
    *info = &kInfo;
    return AURALIS_OK;
}
