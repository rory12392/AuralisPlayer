// 第三方外掛的信任層：載入時的確認紀錄、官方 id 優先、相容性（T-176，US-25）。
#include "plugin_fixtures.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QFileInfo>

using auralis::PluginType;
using auralis::core::PluginRegistryImpl;
using auralis::core::PluginStatus;
using namespace auralis::test;

namespace {

PluginStatus loadOne(const PluginFixture& fixture, const QString& id,
                     PluginRegistryImpl& registry) {
    auto manager = fixture.manager();
    manager.loadAll(registry);
    const auto list = manager.list();
    const PluginStatus* status = findStatus(list, id);
    REQUIRE(status != nullptr);
    return *status;
}

void writeFile(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(bytes);
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// 已安裝的第三方外掛（不是官方 id），帶一個說明檔與子資料夾裡的授權檔。
QString installThirdParty(PluginFixture& fixture, const QString& id, const QString& mode,
                          QJsonObject json = {}) {
    if (json.isEmpty()) {
        json = PluginFixture::manifest(id, id + QStringLiteral(".dll"));
    }
    fixture.install(id, mode, json, false);
    const QString folder = fixture.pluginsDir + QLatin1Char('/') + id;
    writeFile(folder + QStringLiteral("/readme.txt"), "說明");
    QDir().mkpath(folder + QStringLiteral("/licenses"));
    writeFile(folder + QStringLiteral("/licenses/LICENSE.txt"), "MIT");
    return folder;
}

} // namespace

TEST_CASE("AC-25-2：確認過的第三方外掛載入，清單標示第三方") {
    PluginFixture fixture(QStringLiteral("trust-ok"));
    installThirdParty(fixture, QStringLiteral("third-ok"), QStringLiteral("ok"));
    REQUIRE(fixture.trust(QStringLiteral("third-ok")));
    PluginRegistryImpl registry;
    const PluginStatus status = loadOne(fixture, QStringLiteral("third-ok"), registry);
    CHECK(status.state == PluginStatus::State::Enabled);
    CHECK(status.thirdParty);
    CHECK_FALSE(status.builtin);
    REQUIRE(registry.loaded(PluginType::Output).size() == 1);
    CHECK(registry.loaded(PluginType::Output).front().id == QStringLiteral("third-ok"));
}

TEST_CASE("AC-25-2：沒有確認紀錄的第三方外掛不載入（檔案已變更）") {
    PluginFixture fixture(QStringLiteral("trust-none"));
    installThirdParty(fixture, QStringLiteral("third-none"), QStringLiteral("ok"));
    PluginRegistryImpl registry;
    const PluginStatus status = loadOne(fixture, QStringLiteral("third-none"), registry);
    CHECK(status.state == PluginStatus::State::FileChanged);
    CHECK(auralis::core::toString(status.state) == QStringLiteral("fileChanged"));
    CHECK(status.thirdParty);
    CHECK(status.reason.contains(QStringLiteral("還沒有確認")));
    CHECK(registry.loaded(PluginType::Output).isEmpty());
}

TEST_CASE("AC-25-2：確認後資料夾任一檔案改動、新增或刪除時是檔案已變更，不載入") {
    PluginFixture fixture(QStringLiteral("trust-changed"));
    const QString id = QStringLiteral("third-changed");
    const QString folder = installThirdParty(fixture, id, QStringLiteral("ok"));
    REQUIRE(fixture.trust(id));
    QString expected;
    SECTION("DLL 換成別的") {
        QFile::remove(folder + QStringLiteral("/third-changed.dll"));
        QFile::copy(fakePluginDll(QStringLiteral("error")),
                    folder + QStringLiteral("/third-changed.dll"));
        expected = QStringLiteral("third-changed.dll 的內容變了");
    }
    SECTION("plugin.json 改了") {
        writeFile(folder + QStringLiteral("/plugin.json"),
                  readFile(folder + QStringLiteral("/plugin.json")) + "\n");
        expected = QStringLiteral("plugin.json 的內容變了");
    }
    SECTION("新增相依 DLL") {
        QFile::copy(fakePluginDll(QStringLiteral("ok")), folder + QStringLiteral("/dep.dll"));
        expected = QStringLiteral("新增了 dep.dll");
    }
    SECTION("子資料夾新增檔案") {
        writeFile(folder + QStringLiteral("/licenses/other.txt"), "x");
        expected = QStringLiteral("新增了 licenses/other.txt");
    }
    SECTION("刪除檔案") {
        QFile::remove(folder + QStringLiteral("/licenses/LICENSE.txt"));
        expected = QStringLiteral("少了 licenses/LICENSE.txt");
    }
    PluginRegistryImpl registry;
    const PluginStatus status = loadOne(fixture, id, registry);
    CHECK(status.state == PluginStatus::State::FileChanged);
    CHECK(status.reason.contains(expected));
    CHECK(registry.loaded(PluginType::Output).isEmpty());
}

TEST_CASE("AC-25-2：. 開頭的資料夾不在確認範圍，改了照樣載入") {
    PluginFixture fixture(QStringLiteral("trust-dot"));
    const QString id = QStringLiteral("third-dot");
    const QString folder = installThirdParty(fixture, id, QStringLiteral("ok"));
    REQUIRE(fixture.trust(id));
    // . 開頭的檔案（不在資料夾裡的）從 T-207 起算在確認範圍內，見 test_plugin_confirm.cpp
    QDir().mkpath(folder + QStringLiteral("/.cache"));
    writeFile(folder + QStringLiteral("/.cache/.settings"), "使用者設定");
    writeFile(folder + QStringLiteral("/.cache/a.bin"), "x");
    PluginRegistryImpl registry;
    CHECK(loadOne(fixture, id, registry).state == PluginStatus::State::Enabled);
}

TEST_CASE("AC-25-4：官方 id 一律比對官方雜湊，手寫的 trust.json 繞不過") {
    PluginFixture fixture(QStringLiteral("trust-official"));
    const QString id = QStringLiteral("fake-official");
    // 官方雜湊是 ok 的 DLL，資料夾裡放的是別的 DLL，再替它寫一份「確認紀錄」
    fixture.official.push_back({id, sha256Hex(fakePluginDll(QStringLiteral("ok")))});
    fixture.install(id, QStringLiteral("error"),
                    PluginFixture::manifest(id, QStringLiteral("official.dll")), false);
    REQUIRE(fixture.trust(id));
    PluginRegistryImpl registry;
    const PluginStatus status = loadOne(fixture, id, registry);
    CHECK(status.state == PluginStatus::State::FileMismatch);
    CHECK_FALSE(status.thirdParty);
    CHECK(registry.loaded(PluginType::Output).isEmpty());
}

TEST_CASE("AC-25-1：介面版本不相容時狀態帶外掛與程式的介面版本") {
    PluginFixture fixture(QStringLiteral("trust-abi"));
    SECTION("plugin.json 的 abi 不同（不碰 DLL，也不看確認紀錄）") {
        const QString id = QStringLiteral("third-abi3");
        QJsonObject json = PluginFixture::manifest(id, QStringLiteral("abi3.dll"));
        json.insert(QStringLiteral("abi"), 3);
        installThirdParty(fixture, id, QStringLiteral("ok"), json);
        PluginRegistryImpl registry;
        const PluginStatus status = loadOne(fixture, id, registry);
        CHECK(status.state == PluginStatus::State::VersionMismatch);
        CHECK(auralis::core::isAbiIncompatible(status));
        CHECK(status.pluginAbi == 3);
        CHECK(status.appAbi == static_cast<int>(AURALIS_PLUGIN_ABI_VERSION));
        CHECK(status.thirdParty);
    }
    SECTION("進入點交出的 abi 不同") {
        const QString id = QStringLiteral("third-abi");
        installThirdParty(fixture, id, QStringLiteral("abi"));
        REQUIRE(fixture.trust(id));
        PluginRegistryImpl registry;
        const PluginStatus status = loadOne(fixture, id, registry);
        CHECK(status.state == PluginStatus::State::VersionMismatch);
        CHECK(status.pluginAbi == static_cast<int>(AURALIS_SDK_ABI_VERSION) + 98);
        CHECK(status.appAbi == static_cast<int>(AURALIS_PLUGIN_ABI_VERSION));
        CHECK(registry.loaded(PluginType::Output).isEmpty());
    }
    SECTION("結構太小不算介面版本不相容") {
        const QString id = QStringLiteral("third-small");
        installThirdParty(fixture, id, QStringLiteral("small"));
        REQUIRE(fixture.trust(id));
        PluginRegistryImpl registry;
        const PluginStatus status = loadOne(fixture, id, registry);
        CHECK(status.state == PluginStatus::State::VersionMismatch);
        CHECK_FALSE(auralis::core::isAbiIncompatible(status));
    }
}

TEST_CASE("D-246：appVersion.max 對第三方不擋、對官方照擋；min 兩邊都擋") {
    PluginFixture fixture(QStringLiteral("trust-appversion"));
    const auto withApp = [](const QString& id, const char* min, const char* max) {
        QJsonObject json = PluginFixture::manifest(id, id + QStringLiteral(".dll"));
        json.insert(QStringLiteral("appVersion"),
                    QJsonObject{{QStringLiteral("min"), QString::fromLatin1(min)},
                                {QStringLiteral("max"), QString::fromLatin1(max)}});
        return json;
    };
    installThirdParty(fixture, QStringLiteral("third-oldmax"), QStringLiteral("ok"),
                      withApp(QStringLiteral("third-oldmax"), "0.0.1", "0.0.9"));
    REQUIRE(fixture.trust(QStringLiteral("third-oldmax")));
    installThirdParty(fixture, QStringLiteral("third-newmin"), QStringLiteral("ok"),
                      withApp(QStringLiteral("third-newmin"), "9.0.0", "9.0.0"));
    REQUIRE(fixture.trust(QStringLiteral("third-newmin")));
    fixture.install(QStringLiteral("fake-oldmax"), QStringLiteral("ok"),
                    withApp(QStringLiteral("fake-oldmax"), "0.0.1", "0.0.9"));
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    const auto list = manager.list();
    CHECK(findStatus(list, QStringLiteral("third-oldmax"))->state == PluginStatus::State::Enabled);
    const PluginStatus* newMin = findStatus(list, QStringLiteral("third-newmin"));
    CHECK(newMin->state == PluginStatus::State::VersionMismatch);
    CHECK(newMin->reason.contains(QStringLiteral("9.0.0")));
    const PluginStatus* official = findStatus(list, QStringLiteral("fake-oldmax"));
    CHECK(official->state == PluginStatus::State::VersionMismatch);
    CHECK_FALSE(official->thirdParty);
    CHECK(official->pluginAbi == 0);
}

TEST_CASE("AC-25-2：trust.json 損毀時所有第三方都當成未確認，不當掉、不覆寫") {
    PluginFixture fixture(QStringLiteral("trust-broken"));
    installThirdParty(fixture, QStringLiteral("third-broken"), QStringLiteral("ok"));
    REQUIRE(fixture.trust(QStringLiteral("third-broken")));
    const QString trustPath = fixture.pluginsDir + QStringLiteral("/trust.json");
    QByteArray broken;
    SECTION("不是 JSON") {
        broken = "{ 壞掉";
    }
    SECTION("雜湊格式錯") {
        broken = R"({"version":1,"plugins":{"third-broken":{"files":{"a.dll":"xyz"}}}})";
    }
    SECTION("路徑跳出資料夾") {
        broken = R"({"version":1,"plugins":{"third-broken":{"files":{"../a.dll":")" +
                 QByteArray(64, 'a') + R"("}}}})";
    }
    writeFile(trustPath, broken);
    PluginRegistryImpl registry;
    const PluginStatus status = loadOne(fixture, QStringLiteral("third-broken"), registry);
    CHECK(status.state == PluginStatus::State::FileChanged);
    CHECK(status.reason.contains(QStringLiteral("讀不到或格式錯誤")));
    CHECK(registry.loaded(PluginType::Output).isEmpty());
    CHECK(readFile(trustPath) == broken);
}

TEST_CASE("AC-25-4：第三方外掛進入點丟例外或回錯只影響它自己") {
    PluginFixture fixture(QStringLiteral("trust-isolation"));
    for (const char* mode : {"throw", "error", "null", "ok"}) {
        const QString id = QStringLiteral("third-%1").arg(QLatin1String(mode));
        installThirdParty(fixture, id, QString::fromLatin1(mode));
        REQUIRE(fixture.trust(id));
    }
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    const auto list = manager.list();
    for (const char* mode : {"throw", "error", "null"}) {
        const PluginStatus* status =
            findStatus(list, QStringLiteral("third-%1").arg(QLatin1String(mode)));
        REQUIRE(status != nullptr);
        CHECK(status->state == PluginStatus::State::LoadFailed);
    }
    CHECK(findStatus(list, QStringLiteral("third-ok"))->state == PluginStatus::State::Enabled);
    REQUIRE(registry.loaded(PluginType::Output).size() == 1);
}
