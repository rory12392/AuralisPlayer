// 外掛 SDK 範例（sdk/examples/gain）的載入測試（T-182，US-25 AC-25-5）：建好的範例外掛照作者文件
// 走第三方匯入（檢視、帶確認匯入），重新建立外掛管理載入，再用它的函式表處理一段樣本。
#include "plugins/plugin_manager.h"
#include "plugins/plugin_registry_impl.h"

#include <auralis_plugin/dsp.h>

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <cmath>
#include <string>
#include <vector>

using auralis::PluginType;
using auralis::core::PluginManager;
using auralis::core::PluginRegistryImpl;
using auralis::core::PluginStatus;

namespace {

const QString kId = QStringLiteral("ExampleGain");
// 第三方外掛最早能用的主程式版本（範例 plugin.json 的 appVersion.min）
const QString kAppVersion = QStringLiteral("1.4.0");

/// 一個測試用的資料夾，和作者交給使用者的外掛資料夾（DLL 與 plugin.json）。
struct ExampleFixture {
    QString dataDir;
    QString settingsPath;
    QString pluginsDir;
    QString manifestPath;

    explicit ExampleFixture(const QString& name) {
        dataDir = QStringLiteral(AURALIS_TEST_TMP "/sdk-example/%1").arg(name);
        QDir(dataDir).removeRecursively();
        QDir().mkpath(dataDir);
        settingsPath = dataDir + QStringLiteral("/settings.ini");
        pluginsDir = dataDir + QStringLiteral("/plugins");
        manifestPath = copyExample(dataDir + QStringLiteral("/download/") + kId);
    }

    /// 把建置出來的範例（只拿要發佈的兩個檔）複製到 folder，回傳 plugin.json 的路徑。
    static QString copyExample(const QString& folder) {
        QDir().mkpath(folder);
        const QString built = QStringLiteral(AURALIS_SDK_EXAMPLE_DIR);
        for (const QString& file : {QStringLiteral("plugin.json"), QStringLiteral("ExampleGain.dll")}) {
            REQUIRE(QFile::copy(built + QLatin1Char('/') + file, folder + QLatin1Char('/') + file));
        }
        return folder + QStringLiteral("/plugin.json");
    }

    /// 模擬一次程式啟動：沒有官方外掛、沒有內建外掛。
    PluginManager manager() const { return PluginManager(dataDir, settingsPath, kAppVersion, {}); }
};

const PluginStatus* findStatus(const QList<PluginStatus>& list) {
    for (const auto& status : list) {
        if (status.id == kId) {
            return &status;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("AC-25-5：範例處理器外掛確認匯入、重新啟動後載入，處理樣本後音量減半") {
    ExampleFixture fixture(QStringLiteral("import"));
    {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        manager.loadAll(registry);
        const auto info = manager.inspectPlugin(fixture.manifestPath);
        REQUIRE(info.hasValue());
        CHECK(info.value().id == kId);
        CHECK(info.value().type == QStringLiteral("dsp"));
        CHECK_FALSE(info.value().official);
        CHECK(info.value().importable);
        const auto imported = manager.importPlugin(fixture.manifestPath, true);
        REQUIRE(imported.hasValue());
        CHECK(imported.value());
    }

    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    const auto list = manager.list();
    const PluginStatus* status = findStatus(list);
    REQUIRE(status != nullptr);
    CHECK(status->state == PluginStatus::State::Enabled);
    CHECK(status->thirdParty);
    const auto loaded = registry.loaded(PluginType::Dsp);
    REQUIRE(loaded.size() == 1);
    CHECK(loaded.first().id == kId);
    CHECK(loaded.first().thirdParty);

    const auto* dsp = static_cast<const AuralisDspPluginApi*>(loaded.first().api);
    REQUIRE(dsp != nullptr);
    CHECK(dsp->rateConverter == nullptr);
    const AuralisDspProcessorApi* api = dsp->processor;
    REQUIRE(api != nullptr);
    REQUIRE(api->structSize >= AURALIS_DSP_PROCESSOR_API_MIN_SIZE);

    AuralisAudioFormat format{};
    format.structSize = sizeof(AuralisAudioFormat);
    format.rate = 48000;
    format.bits = 64;
    format.container = 64;
    format.channels = 2;
    format.isFloat = 1;
    AuralisDspProcessor* processor = nullptr;
    REQUIRE(api->create(&format, &processor) == AURALIS_OK);
    REQUIRE(processor != nullptr);
    CHECK(std::string(api->lastError(processor)).empty());

    constexpr int64_t kFrames = 480;
    std::vector<double> samples(static_cast<size_t>(kFrames) * format.channels);
    for (size_t i = 0; i < samples.size(); ++i) {
        samples[i] = 0.9 * std::sin(0.01 * static_cast<double>(i));
    }
    const std::vector<double> input = samples;
    REQUIRE(api->process(processor, samples.data(), kFrames) == AURALIS_OK);
    for (size_t i = 0; i < samples.size(); ++i) {
        CHECK(samples[i] == input[i] * 0.5);
    }
    api->reset(processor);
    api->destroy(processor);
}

TEST_CASE("AC-25-2：範例外掛沒有確認時不安裝、不載入") {
    SECTION("匯入沒帶確認時拒絕，什麼都不寫") {
        ExampleFixture fixture(QStringLiteral("no-confirm"));
        auto manager = fixture.manager();
        const auto result = manager.importPlugin(fixture.manifestPath);
        REQUIRE_FALSE(result.hasValue());
        CHECK(result.error().message.contains(QStringLiteral("確認")));
        CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir));
    }
    SECTION("直接放進外掛資料夾、沒有確認紀錄時是「檔案已變更」，不執行它") {
        ExampleFixture fixture(QStringLiteral("no-trust"));
        ExampleFixture::copyExample(fixture.pluginsDir + QLatin1Char('/') + kId);
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        manager.loadAll(registry);
        const auto list = manager.list();
        const PluginStatus* status = findStatus(list);
        REQUIRE(status != nullptr);
        CHECK(status->state == PluginStatus::State::FileChanged);
        CHECK(status->thirdParty);
        CHECK(registry.loaded(PluginType::Dsp).isEmpty());
    }
}
