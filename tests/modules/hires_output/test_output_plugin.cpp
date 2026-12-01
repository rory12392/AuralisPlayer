// OUT 的外掛轉接層（T-136，AC-03-0、AC-20-7）：ABI 2 的 output 函式表包成核心的工廠與後端。
// 前半用程式裡的假函式表逐項比對轉換；後半經外掛管理載入假外掛 DLL，確認 OUT 註冊與失敗隔離。
#include "output_plugin_api.h"

#include "../../core/plugins/plugin_fixtures.h"
#include "modules/module_manager.h"

#include <auralis/rate_converter.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstring>
#include <string>
#include <vector>

using auralis::AudioFormat;
using auralis::IRenderSource;
using auralis::OutputErrorKind;
using auralis::core::CoreServices;
using auralis::core::ModuleManager;
using namespace auralis::mod::out;
using namespace auralis::test;

namespace {

/// 假外掛的狀態：每個測試開始前重設。
struct FakeState {
    std::vector<std::string> calls;
    AuralisResult openResult = AURALIS_OK;
    AuralisResult createFactoryResult = AURALIS_OK;
    AuralisResult playbackResult = AURALIS_OK;
    AuralisAudioFormat requested{};
    AuralisRenderSource source{};
    AuralisOutputFactoryParams params{};
} g_state;

/// 比 ABI 2 第一版大的裝置結構（之後的版本在最後加欄位）：轉接層要照 structSize 走陣列。
struct WideDevice {
    AuralisOutputDevice device;
    uint64_t extra;
};
std::array<WideDevice, 2> g_devices{{
    {{sizeof(WideDevice), "dev-1", "第一台"}, 1},
    {{sizeof(WideDevice), "dev-2", "第二台"}, 2},
}};

int g_factoryObject = 0;
int g_backendObject = 0;

auto* factoryPtr() {
    return reinterpret_cast<AuralisOutputFactory*>(&g_factoryObject);
}
auto* backendPtr() {
    return reinterpret_cast<AuralisOutputBackend*>(&g_backendObject);
}

void AURALIS_CALL fDestroy(AuralisOutputFactory*) {
    g_state.calls.push_back("factory.destroy");
}
const char* AURALIS_CALL fName(AuralisOutputFactory*) {
    return "假輸出";
}
const char* AURALIS_CALL fNote(AuralisOutputFactory*) {
    return "位元完美";
}
AuralisResult AURALIS_CALL fDevices(AuralisOutputFactory*, const AuralisOutputDevice** devices,
                                    uint32_t* count) {
    *devices = &g_devices[0].device;
    *count = static_cast<uint32_t>(g_devices.size());
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL fCreate(AuralisOutputFactory*, const char* id,
                                   AuralisOutputBackend** backend) {
    if (std::strcmp(id, "dev-1") != 0) {
        return AURALIS_ERR_NOT_FOUND;
    }
    *backend = backendPtr();
    return AURALIS_OK;
}
const char* AURALIS_CALL fLastError(AuralisOutputFactory*) {
    return "找不到裝置";
}

void AURALIS_CALL bDestroy(AuralisOutputBackend*) {
    g_state.calls.push_back("backend.destroy");
}
const char* AURALIS_CALL bName(AuralisOutputBackend*) {
    return "假輸出";
}
AuralisResult AURALIS_CALL bOpen(AuralisOutputBackend*, const AuralisAudioFormat* requested,
                                 AuralisAudioFormat* actual) {
    g_state.requested = *requested;
    if (g_state.openResult != AURALIS_OK) {
        return g_state.openResult;
    }
    // 裝置開成 24-in-32（和要求的不同，確認轉接層交回的是 actual）
    *actual = *requested;
    actual->bits = 24;
    actual->container = 32;
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL bStart(AuralisOutputBackend*, const AuralisRenderSource* source) {
    g_state.source = *source;
    return AURALIS_OK;
}
void AURALIS_CALL bStop(AuralisOutputBackend*) {
    g_state.calls.push_back("backend.stop");
}
void AURALIS_CALL bClose(AuralisOutputBackend*) {
    g_state.calls.push_back("backend.close");
}
AuralisResult AURALIS_CALL bPlaybackError(AuralisOutputBackend*, const char** message) {
    *message = "驅動被其他程式接手";
    return g_state.playbackResult;
}
const char* AURALIS_CALL bSignalChange(AuralisOutputBackend*) {
    return "";
}
const char* AURALIS_CALL bLastError(AuralisOutputBackend*) {
    return "裝置不支援 384000 Hz";
}
AuralisResult AURALIS_CALL createFactory(const AuralisOutputFactoryParams* params,
                                         AuralisOutputFactory** factory) {
    g_state.params = *params;
    if (g_state.createFactoryResult != AURALIS_OK) {
        return g_state.createFactoryResult;
    }
    *factory = factoryPtr();
    return AURALIS_OK;
}

const AuralisOutputFactoryApi kFactoryApi{
    sizeof(AuralisOutputFactoryApi), fDestroy, fName, fNote, fDevices, fCreate, fLastError};
const AuralisOutputBackendApi kBackendApi{sizeof(AuralisOutputBackendApi),
                                          bDestroy,
                                          bName,
                                          bOpen,
                                          bStart,
                                          bStop,
                                          bClose,
                                          bPlaybackError,
                                          bSignalChange,
                                          bLastError};
const AuralisOutputPluginApi kApi{sizeof(AuralisOutputPluginApi), AURALIS_OUTPUT_NATIVE_DSD,
                                  createFactory, &kFactoryApi, &kBackendApi};

/// 裝置能力（T-143）：capsOpen 時回報 g_rates，否則像沒開啟的 ASIO 回空的。
std::array<uint32_t, 3> g_rates{44100, 88200, 176400};
bool g_capsOpen = false;
std::vector<uint16_t> g_capsChannels;
uint32_t g_capsStructSize = 0;
/// 原生 DSD 的位元率（T-157）：g_capsDsd 時才填；不填＝舊外掛（不認得這一欄，主程式的結構維持 0）。
std::array<uint32_t, 2> g_dsdRates{2822400, 5644800};
bool g_capsDsd = false;
AuralisResult AURALIS_CALL bDeviceCaps(AuralisOutputBackend*, uint16_t channels,
                                       AuralisDeviceCaps* caps) {
    g_capsChannels.push_back(channels);
    g_capsStructSize = caps->structSize;
    if (g_capsOpen) {
        caps->rates = g_rates.data();
        caps->rateCount = static_cast<uint32_t>(g_rates.size());
        caps->maxBits = 24;
        if (g_capsDsd) {
            caps->dsdRates = g_dsdRates.data();
            caps->dsdRateCount = static_cast<uint32_t>(g_dsdRates.size());
        }
    } else {
        caps->rates = nullptr;
        caps->rateCount = 0;
        caps->maxBits = 0;
    }
    return AURALIS_OK;
}
const AuralisOutputBackendApi kCapsBackendApi{sizeof(AuralisOutputBackendApi),
                                              bDestroy,
                                              bName,
                                              bOpen,
                                              bStart,
                                              bStop,
                                              bClose,
                                              bPlaybackError,
                                              bSignalChange,
                                              bLastError,
                                              bDeviceCaps};
const AuralisOutputPluginApi kCapsApi{sizeof(AuralisOutputPluginApi), 0, createFactory,
                                      &kFactoryApi, &kCapsBackendApi};
/// 舊外掛（ABI 2 第一版）的後端表：structSize 不含 deviceCaps，就算後面的記憶體有東西也不能讀。
AuralisOutputBackendApi oldBackendApi() {
    AuralisOutputBackendApi api = kCapsBackendApi;
    api.structSize = AURALIS_OUTPUT_BACKEND_API_MIN_SIZE;
    return api;
}
const AuralisOutputBackendApi kOldBackendApi = oldBackendApi();
const AuralisOutputPluginApi kOldApi{sizeof(AuralisOutputPluginApi), 0, createFactory, &kFactoryApi,
                                     &kOldBackendApi};

auralis::DeviceCaps capsOf(auralis::IOutputBackend& backend, quint16 channels) {
    auto* source = dynamic_cast<auralis::DeviceCapsSource*>(&backend);
    REQUIRE(source != nullptr);
    return source->deviceCaps(channels);
}

/// 引擎那一邊的來源：每個樣本位元組填 0x5A，回傳要求的框數。
class ToneSource final : public IRenderSource {
public:
    qint64 render(std::byte* dest, qint64 frames) noexcept override {
        std::memset(dest, 0x5A, static_cast<std::size_t>(frames) * 8);
        return frames;
    }
};

AudioFormat pcm96() {
    AudioFormat format;
    format.rate = 96000;
    format.bits = 16;
    format.container = 16;
    format.channels = 2;
    return format;
}

} // namespace

TEST_CASE("AC-03-0：轉接層把外掛的工廠表照原樣轉成輸出路徑（名稱、說明、裝置、原生 DSD）") {
    g_state = {};
    QString noticed;
    auto factory =
        createPluginFactory(kApi, 1234, [&noticed](const QString& text) { noticed = text; });
    REQUIRE(factory);
    CHECK(pluginNativeDsd(kApi));
    CHECK(g_state.params.window == 1234);
    REQUIRE(g_state.params.notice != nullptr);
    g_state.params.notice(g_state.params.noticeContext, "此驅動不支援原生 DSD，已改用 DoP");
    CHECK(noticed == QStringLiteral("此驅動不支援原生 DSD，已改用 DoP"));
    const auto& path = factory.value();
    CHECK(path->name() == QStringLiteral("假輸出"));
    CHECK(path->note() == QStringLiteral("位元完美"));
    const auto devices = path->devices();
    REQUIRE(devices.size() == 2);
    CHECK(devices.at(1).id == QStringLiteral("dev-2"));
    CHECK(devices.at(1).name == QStringLiteral("第二台"));
    auto missing = path->create(QStringLiteral("dev-9"));
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message == QStringLiteral("找不到裝置"));
}

TEST_CASE("AC-03-0：轉接層的後端轉交格式、render 與錯誤種類；後端先於工廠釋放") {
    g_state = {};
    auto factory = createPluginFactory(kApi, 0, {});
    REQUIRE(factory);
    auto created = factory.value()->create(QStringLiteral("dev-1"));
    REQUIRE(created);
    auto backend = std::move(created).value();
    CHECK(backend->name() == QStringLiteral("假輸出"));

    const auto opened = backend->open(pcm96());
    REQUIRE(opened);
    CHECK(g_state.requested.rate == 96000);
    CHECK(g_state.requested.structSize == sizeof(AuralisAudioFormat));
    AudioFormat device = pcm96();
    device.bits = 24;
    device.container = 32;
    CHECK(opened.value() == device);

    ToneSource tone;
    REQUIRE(backend->start(tone));
    // 外掛的即時執行緒拿到的 render 直接寫進引擎的來源
    std::array<unsigned char, 64> buffer{};
    REQUIRE(g_state.source.render != nullptr);
    CHECK(g_state.source.render(g_state.source.context, buffer.data(), 8) == 8);
    CHECK(buffer[63] == 0x5A);
    CHECK_FALSE(backend->playbackError().has_value());
    g_state.playbackResult = AURALIS_ERR_DEVICE_BUSY;
    const auto failure = backend->playbackError();
    REQUIRE(failure.has_value());
    CHECK(failure->kind == OutputErrorKind::DeviceBusy);
    CHECK(failure->error.message == QStringLiteral("驅動被其他程式接手"));

    for (const auto& [code, kind] : std::vector<std::pair<AuralisResult, OutputErrorKind>>{
             {AURALIS_ERR_FORMAT_NOT_SUPPORTED, OutputErrorKind::FormatNotSupported},
             {AURALIS_ERR_DEVICE_LOST, OutputErrorKind::DeviceLost},
             {AURALIS_ERR_EXCEPTION, OutputErrorKind::Other}}) {
        g_state.openResult = code;
        const auto rejected = backend->open(pcm96());
        REQUIRE_FALSE(rejected);
        CHECK(rejected.error().message == QStringLiteral("裝置不支援 384000 Hz"));
        CHECK(backend->lastErrorKind() == kind);
    }
    backend->stop();
    backend->close();
    // 工廠的包裝先放掉，外掛的工廠仍要等後端釋放後才釋放
    factory = auralis::Error{};
    backend.reset();
    CHECK(g_state.calls == std::vector<std::string>{"backend.stop", "backend.close",
                                                    "backend.destroy", "factory.destroy"});
}

TEST_CASE("AC-20-1：轉接後端把外掛回報的裝置能力轉給取樣率轉換器，沒開啟時沿用這個裝置上次的") {
    g_state = {};
    g_capsChannels.clear();
    g_capsOpen = false;
    auto factory = createPluginFactory(kCapsApi, 0, {});
    REQUIRE(factory);
    auto created = factory.value()->create(QStringLiteral("dev-1"));
    REQUIRE(created);
    auto backend = std::move(created).value();

    // 還沒開過：外掛回空的＝不知道
    CHECK(capsOf(*backend, 2) == auralis::DeviceCaps{});
    CHECK(g_capsStructSize == sizeof(AuralisDeviceCaps));

    // 開啟中：取樣率與位元數照外掛回報的
    g_capsOpen = true;
    auralis::DeviceCaps expected;
    expected.rates = {44100, 88200, 176400};
    expected.maxBits = 24;
    CHECK(capsOf(*backend, 2) == expected);

    // 關了之後外掛回空的：同一個裝置、同聲道數記得上次的（換曲不用為了問能力重開）；
    // 沒問過的聲道數仍是不知道
    g_capsOpen = false;
    CHECK(capsOf(*backend, 2) == expected);
    CHECK(capsOf(*backend, 1) == auralis::DeviceCaps{});
    CHECK(g_capsChannels == std::vector<uint16_t>{2, 2, 2, 1});
}

TEST_CASE("AC-28-4：轉接後端把外掛回報的原生 DSD 位元率交給核心；外掛沒填這一欄時是不知道") {
    g_state = {};
    g_capsChannels.clear();
    g_capsOpen = true;
    g_capsDsd = true;
    auto factory = createPluginFactory(kCapsApi, 0, {});
    REQUIRE(factory);
    auto created = factory.value()->create(QStringLiteral("dev-1"));
    REQUIRE(created);
    auto backend = std::move(created).value();

    auralis::DeviceCaps expected;
    expected.rates = {44100, 88200, 176400};
    expected.maxBits = 24;
    expected.dsdRates = {2822400, 5644800};
    CHECK(capsOf(*backend, 2) == expected);
    // 關了之後一樣沿用上次的（含 DSD 位元率）
    g_capsOpen = false;
    CHECK(capsOf(*backend, 2) == expected);

    // 外掛只填 PCM 的能力（不認得 dsdRates 的外掛）：DSD 位元率是空的＝不知道
    g_capsOpen = true;
    g_capsDsd = false;
    expected.dsdRates.clear();
    CHECK(capsOf(*backend, 2) == expected);
    g_capsOpen = false;
}

TEST_CASE("AC-20-0：舊外掛的後端表沒有 deviceCaps（structSize 較小）時轉接層不呼叫，能力是不知道") {
    g_state = {};
    g_capsChannels.clear();
    g_capsOpen = true;
    for (const AuralisOutputPluginApi* api : {&kOldApi, &kApi}) {
        auto factory = createPluginFactory(*api, 0, {});
        REQUIRE(factory);
        auto created = factory.value()->create(QStringLiteral("dev-1"));
        REQUIRE(created);
        CHECK(capsOf(*created.value(), 2) == auralis::DeviceCaps{});
    }
    // kApi 的欄位在但是 NULL：一樣不呼叫
    CHECK(g_capsChannels.empty());
    g_capsOpen = false;
}

TEST_CASE("AC-20-7：外掛建立工廠回傳錯誤碼時轉接層回錯，不留下工廠") {
    g_state = {};
    g_state.createFactoryResult = AURALIS_ERR_FAILED;
    const auto factory = createPluginFactory(kApi, 0, {});
    REQUIRE_FALSE(factory);
    CHECK(factory.error().message.contains(QStringLiteral("-1")));
    CHECK(g_state.calls.empty());
}

TEST_CASE("AC-20-7：經外掛管理載入 ABI 2 假外掛，OUT 註冊它的輸出路徑；建立工廠失敗的只少它自己") {
    PluginFixture fixture(QStringLiteral("out-adapter"));
    for (const char* mode : {"ok", "fnfail"}) {
        const QString id = QStringLiteral("fake-%1").arg(QLatin1String(mode));
        fixture.install(id, QString::fromLatin1(mode),
                        PluginFixture::manifest(id, QStringLiteral("%1.dll").arg(id)));
    }
    CoreServices services;
    auto plugins = fixture.manager();
    plugins.loadAll(services.plugins);
    REQUIRE(services.plugins.loaded(auralis::PluginType::Output).size() == 2);
    ModuleManager manager(services, fixture.settingsPath);
    manager.startAll();
    CHECK(services.outputs.find(QStringLiteral("fake-ok")) != nullptr);
    CHECK(services.outputs.find(QStringLiteral("fake-fnfail")) == nullptr);
    CHECK(services.outputs.find(QStringLiteral("WASAPI 獨占")) != nullptr);
    manager.stopAll();
}
