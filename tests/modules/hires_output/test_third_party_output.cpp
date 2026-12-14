// OUT 接手第三方輸出外掛（T-179，US-25 AC-25-1、AC-25-2、AC-25-4）：轉接層把第三方的工廠標成
// 第三方、用外掛自己的名稱；名稱不蓋掉核心與官方的路徑；函式表缺欄位、建立工廠回錯、回呼回錯都只
// 影響它自己。前半用程式裡的假函式表，後半經外掛管理載入假外掛 DLL。
#include "output_plugin_api.h"

#include "../../core/plugins/plugin_fixtures.h"
#include "modules/module_manager.h"

#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <string>
#include <vector>

using auralis::AudioFormat;
using auralis::OutputErrorKind;
using auralis::core::CoreServices;
using auralis::core::ModuleManager;
using namespace auralis::mod::out;
using namespace auralis::test;

namespace {

/// 假外掛的狀態：每個測試開始前重設。
struct FakeState {
    std::vector<std::string> calls;
    bool createFactoryCalled = false;
    AuralisResult createFactoryResult = AURALIS_OK;
    /// createFactory 回錯時仍交出工廠（違反契約）。
    bool handOutOnFailure = false;
    AuralisResult openResult = AURALIS_OK;
} g_state;

int g_factoryObject = 0;
int g_backendObject = 0;

void AURALIS_CALL fDestroy(AuralisOutputFactory*) {
    g_state.calls.push_back("factory.destroy");
}
const char* AURALIS_CALL fName(AuralisOutputFactory*) {
    return "工廠表的名稱";
}
const char* AURALIS_CALL fNote(AuralisOutputFactory*) {
    return "";
}
AuralisResult AURALIS_CALL fDevices(AuralisOutputFactory*, const AuralisOutputDevice**,
                                    uint32_t* count) {
    *count = 0;
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL fCreate(AuralisOutputFactory*, const char* id,
                                   AuralisOutputBackend** backend) {
    if (std::strcmp(id, "dev-1") != 0) {
        return AURALIS_ERR_NOT_FOUND;
    }
    *backend = reinterpret_cast<AuralisOutputBackend*>(&g_backendObject);
    return AURALIS_OK;
}
const char* AURALIS_CALL fLastError(AuralisOutputFactory*) {
    return "找不到裝置";
}
void AURALIS_CALL bDestroy(AuralisOutputBackend*) {}
const char* AURALIS_CALL bText(AuralisOutputBackend*) {
    return "";
}
AuralisResult AURALIS_CALL bOpen(AuralisOutputBackend*, const AuralisAudioFormat*,
                                 AuralisAudioFormat*) {
    return g_state.openResult;
}
AuralisResult AURALIS_CALL bStart(AuralisOutputBackend*, const AuralisRenderSource*) {
    return AURALIS_OK;
}
void AURALIS_CALL bVoid(AuralisOutputBackend*) {}
AuralisResult AURALIS_CALL bPlaybackError(AuralisOutputBackend*, const char**) {
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL createFactory(const AuralisOutputFactoryParams*,
                                         AuralisOutputFactory** factory) {
    g_state.createFactoryCalled = true;
    if (g_state.createFactoryResult != AURALIS_OK && !g_state.handOutOnFailure) {
        return g_state.createFactoryResult;
    }
    *factory = reinterpret_cast<AuralisOutputFactory*>(&g_factoryObject);
    return g_state.createFactoryResult;
}

const AuralisOutputFactoryApi kFactoryApi{
    sizeof(AuralisOutputFactoryApi), fDestroy, fName, fNote, fDevices, fCreate, fLastError};
const AuralisOutputBackendApi kBackendApi{sizeof(AuralisOutputBackendApi),
                                          bDestroy,
                                          bText,
                                          bOpen,
                                          bStart,
                                          bVoid,
                                          bVoid,
                                          bPlaybackError,
                                          bText,
                                          bText};
const AuralisOutputPluginApi kApi{sizeof(AuralisOutputPluginApi), 0, createFactory, &kFactoryApi,
                                  &kBackendApi};

PluginOrigin thirdParty(const char* name) {
    return {true, QString::fromUtf8(name)};
}

} // namespace

TEST_CASE("AC-25-2：第三方外掛的輸出路徑標成第三方、用外掛自己的名稱；官方的照工廠表、不是第三方") {
    g_state = {};
    auto third = createPluginFactory(kApi, 0, {}, thirdParty("某某輸出"));
    REQUIRE(third);
    CHECK(third.value()->thirdParty());
    CHECK(third.value()->name() == QStringLiteral("某某輸出"));
    // 外掛沒回報說明時是空的（核心畫面寫「第三方輸出」，T-178）
    CHECK(third.value()->note().isEmpty());
    auto official = createPluginFactory(kApi, 0, {});
    REQUIRE(official);
    CHECK_FALSE(official.value()->thirdParty());
    CHECK(official.value()->name() == QStringLiteral("工廠表的名稱"));
}

TEST_CASE("AC-25-2：第三方輸出路徑和核心、官方或先註冊的同名（不分大小寫）時加 id 區分") {
    const QStringList taken{QStringLiteral("WASAPI 獨占"), QStringLiteral("WASAPI 共享"),
                            QStringLiteral("ASIO")};
    CHECK(thirdPartyPathName(QStringLiteral("某某輸出"), QStringLiteral("x"), taken) ==
          QStringLiteral("某某輸出"));
    CHECK(thirdPartyPathName(QStringLiteral("asio"), QStringLiteral("my-asio"), taken) ==
          QStringLiteral("asio（my-asio）"));
    CHECK(thirdPartyPathName(QStringLiteral("WASAPI 獨占"), QStringLiteral("w"), taken) ==
          QStringLiteral("WASAPI 獨占（w）"));
    // 沒有名稱時用 id
    CHECK(thirdPartyPathName(QStringLiteral("  "), QStringLiteral("only-id"), taken) ==
          QStringLiteral("only-id"));
}

TEST_CASE("AC-25-4：建立工廠回錯卻交出工廠時轉接層先釋放它再回錯（不洩漏）") {
    g_state = {};
    g_state.createFactoryResult = AURALIS_ERR_FAILED;
    g_state.handOutOnFailure = true;
    REQUIRE_FALSE(createPluginFactory(kApi, 0, {}, thirdParty("某某輸出")));
    CHECK(g_state.calls == std::vector<std::string>{"factory.destroy"});
}

TEST_CASE("AC-25-4：第三方外掛的必要函式表欄位是 NULL 時轉接層回錯，不呼叫外掛") {
    g_state = {};
    AuralisOutputFactoryApi missingName = kFactoryApi;
    missingName.name = nullptr;
    const AuralisOutputPluginApi factoryHole{sizeof(AuralisOutputPluginApi), 0, createFactory,
                                             &missingName, &kBackendApi};
    CHECK_FALSE(createPluginFactory(factoryHole, 0, {}, thirdParty("缺欄位")));
    AuralisOutputBackendApi missingOpen = kBackendApi;
    missingOpen.open = nullptr;
    const AuralisOutputPluginApi backendHole{sizeof(AuralisOutputPluginApi), 0, createFactory,
                                             &kFactoryApi, &missingOpen};
    CHECK_FALSE(createPluginFactory(backendHole, 0, {}, thirdParty("缺欄位")));
    const AuralisOutputPluginApi noCreate{sizeof(AuralisOutputPluginApi), 0, nullptr, &kFactoryApi,
                                          &kBackendApi};
    CHECK_FALSE(createPluginFactory(noCreate, 0, {}, thirdParty("缺欄位")));
    CHECK_FALSE(g_state.createFactoryCalled);
    CHECK(g_state.calls.empty());
    // 選用的 deviceCaps 是 NULL（kBackendApi 沒有填）不算缺，舊外掛照常可用
    CHECK(createPluginFactory(kApi, 0, {}, thirdParty("完整")));
}

TEST_CASE("AC-25-4：第三方外掛的回呼回錯只影響它自己的輸出路徑") {
    g_state = {};
    auto third = createPluginFactory(kApi, 0, {}, thirdParty("某某輸出"));
    REQUIRE(third);
    auto missing = third.value()->create(QStringLiteral("dev-9"));
    REQUIRE_FALSE(missing);
    CHECK(missing.error().message == QStringLiteral("找不到裝置"));
    CHECK(missing.error().call.contains(QStringLiteral("某某輸出")));
    g_state.openResult = AURALIS_ERR_DEVICE_BUSY;
    auto backend = third.value()->create(QStringLiteral("dev-1"));
    REQUIRE(backend);
    CHECK_FALSE(backend.value()->open(AudioFormat{}));
    CHECK(backend.value()->lastErrorKind() == OutputErrorKind::DeviceBusy);
}

TEST_CASE(
    "AC-25-1、AC-25-4：經外掛管理載入第三方輸出外掛，不蓋掉核心與官方路徑；建立失敗的只少它自己") {
    PluginFixture fixture(QStringLiteral("out-third-party"));
    // 官方：工廠名稱是 DLL 裡的 id「fake-ok」
    fixture.install(
        QStringLiteral("fake-ok"), QStringLiteral("ok"),
        PluginFixture::manifest(QStringLiteral("fake-ok"), QStringLiteral("fake-ok.dll")));
    // 第三方三個：和官方同名、和 WASAPI 獨占同名、建立工廠失敗
    struct ThirdParty {
        const char* id;
        const char* mode;
        const char* name;
    };
    for (const ThirdParty& item :
         {ThirdParty{"tp-same", "ok", "fake-ok"}, ThirdParty{"tp-wasapi", "ok", "WASAPI 獨占"},
          ThirdParty{"tp-fail", "fnfail", "壞掉的輸出"}}) {
        const QString id = QString::fromLatin1(item.id);
        QJsonObject json = PluginFixture::manifest(id, id + QStringLiteral(".dll"));
        json.insert(QStringLiteral("name"), QString::fromUtf8(item.name));
        fixture.install(id, QString::fromLatin1(item.mode), json, false);
        REQUIRE(fixture.trust(id));
    }
    CoreServices services;
    auto plugins = fixture.manager();
    plugins.loadAll(services.plugins);
    REQUIRE(services.plugins.loaded(auralis::PluginType::Output).size() == 4);
    ModuleManager manager(services, fixture.settingsPath);
    manager.startAll();
    const auto official = services.outputs.find(QStringLiteral("fake-ok"));
    REQUIRE(official != nullptr);
    CHECK_FALSE(official->thirdParty());
    const auto same = services.outputs.find(QStringLiteral("fake-ok（tp-same）"));
    REQUIRE(same != nullptr);
    CHECK(same->thirdParty());
    const auto wasapi = services.outputs.find(QStringLiteral("WASAPI 獨占"));
    REQUIRE(wasapi != nullptr);
    CHECK_FALSE(wasapi->thirdParty());
    const auto renamed = services.outputs.find(QStringLiteral("WASAPI 獨占（tp-wasapi）"));
    REQUIRE(renamed != nullptr);
    CHECK(renamed->thirdParty());
    CHECK(services.outputs.find(QStringLiteral("壞掉的輸出")) == nullptr);
    CHECK(services.outputs.find(QStringLiteral("WASAPI 共享")) != nullptr);
    CHECK(services.outputs.factories().size() == 5);
    manager.stopAll();
}
