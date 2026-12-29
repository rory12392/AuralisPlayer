// 第三方外掛的匯入 API：檢視、帶確認的匯入、重新確認、移除時刪確認紀錄（T-176，US-25）。
#include "plugin_fixtures.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QFileInfo>

using auralis::PluginType;
using auralis::core::PluginRegistryImpl;
using auralis::core::PluginStatus;
using auralis::core::PluginTrust;
using auralis::core::readPluginTrust;
using namespace auralis::test;

namespace {

void writeFile(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    file.write(bytes);
}

/// 下載位置的第三方外掛（plugin.json、DLL、標誌、子資料夾的授權檔），回傳 plugin.json 的路徑。
QString downloaded(const PluginFixture& fixture, const QString& id, const QString& mode,
                   QJsonObject json = {}) {
    if (json.isEmpty()) {
        json = PluginFixture::manifest(id, id + QStringLiteral(".dll"));
    }
    const QString folder = fixture.dataDir + QStringLiteral("/download/") + id;
    const QString path = PluginFixture::writeFolder(folder, QJsonDocument(json).toJson(), mode,
                                                    json.value(QStringLiteral("dll")).toString());
    writeFile(folder + QStringLiteral("/logo.svg"), "<svg/>");
    writeFile(folder + QStringLiteral("/licenses/LICENSE.txt"), "MIT");
    writeFile(folder + QStringLiteral("/.git/HEAD"), "不複製");
    return path;
}

PluginTrust trustOf(const PluginFixture& fixture) {
    return readPluginTrust(fixture.pluginsDir + QStringLiteral("/trust.json"));
}

} // namespace

TEST_CASE("AC-25-2：檢視 plugin.json 回傳外掛資料與是不是第三方，不複製任何東西") {
    PluginFixture fixture(QStringLiteral("trust-inspect"));
    const QString path = downloaded(fixture, QStringLiteral("third-look"), QStringLiteral("ok"));
    const auto manager = fixture.manager();
    const auto info = manager.inspectPlugin(path);
    REQUIRE(info.hasValue());
    CHECK(info.value().id == QStringLiteral("third-look"));
    CHECK(info.value().name == QStringLiteral("測試外掛"));
    CHECK(info.value().type == QStringLiteral("output"));
    CHECK(info.value().version == QStringLiteral("0.1.0"));
    CHECK(info.value().abi == static_cast<int>(AURALIS_PLUGIN_ABI_VERSION));
    CHECK(info.value().appAbi == static_cast<int>(AURALIS_PLUGIN_ABI_VERSION));
    CHECK(info.value().folder == QFileInfo(path).absolutePath());
    CHECK_FALSE(info.value().official);
    CHECK(info.value().importable);
    CHECK(info.value().reason.isEmpty());
    CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir));
}

TEST_CASE("AC-25-1：檢視時介面版本不相容、官方 id 檔案不符都不能匯入") {
    PluginFixture fixture(QStringLiteral("trust-inspect-bad"));
    SECTION("介面版本不相容") {
        QJsonObject json =
            PluginFixture::manifest(QStringLiteral("third-abi"), QStringLiteral("third-abi.dll"));
        json.insert(QStringLiteral("abi"), 3);
        const QString path =
            downloaded(fixture, QStringLiteral("third-abi"), QStringLiteral("ok"), json);
        const auto info = fixture.manager().inspectPlugin(path);
        REQUIRE(info.hasValue());
        CHECK(info.value().abi == 3);
        CHECK_FALSE(info.value().importable);
        CHECK(info.value().reason.contains(QStringLiteral("外掛介面版本 3")));
    }
    SECTION("官方 id、檔案不符") {
        fixture.official.push_back({QStringLiteral("fake-off"), QByteArray(64, '0')});
        const QString path = downloaded(fixture, QStringLiteral("fake-off"), QStringLiteral("ok"));
        const auto info = fixture.manager().inspectPlugin(path);
        REQUIRE(info.hasValue());
        CHECK(info.value().official);
        CHECK_FALSE(info.value().importable);
        CHECK(info.value().reason.contains(QStringLiteral("不是這個版本的官方外掛")));
    }
}

TEST_CASE("AC-25-2：第三方外掛匯入沒帶確認時拒絕，什麼都不寫") {
    PluginFixture fixture(QStringLiteral("trust-import-noconfirm"));
    const QString path = downloaded(fixture, QStringLiteral("third-nc"), QStringLiteral("ok"));
    auto manager = fixture.manager();
    const auto result = manager.importPlugin(path);
    REQUIRE_FALSE(result.hasValue());
    CHECK(result.error().message.contains(QStringLiteral("確認")));
    CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir));
}

TEST_CASE("AC-25-2：確認後匯入整個資料夾，確認紀錄是複製進來那份，重新啟動後載入") {
    PluginFixture fixture(QStringLiteral("trust-import"));
    const QString id = QStringLiteral("third-in");
    const QString path = downloaded(fixture, id, QStringLiteral("ok"));
    {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        manager.loadAll(registry);
        const auto result = manager.importPlugin(path, true);
        REQUIRE(result.hasValue());
        CHECK(result.value());
        const auto list = manager.list();
        const PluginStatus* status = findStatus(list, id);
        REQUIRE(status != nullptr);
        CHECK(status->state == PluginStatus::State::NotInstalled);
        CHECK(status->thirdParty);
        const QString staged = fixture.pluginsDir + QStringLiteral("/.staging/") + id;
        CHECK(QFileInfo::exists(staged + QStringLiteral("/licenses/LICENSE.txt")));
        CHECK(QFileInfo::exists(staged + QStringLiteral("/logo.svg")));
        CHECK_FALSE(QFileInfo::exists(staged + QStringLiteral("/.git")));
        const PluginTrust trust = trustOf(fixture);
        REQUIRE(trust.state == PluginTrust::State::Ok);
        const auto copied = auralis::core::hashPluginFolder(staged);
        REQUIRE(copied.hasValue());
        CHECK(trust.plugins.value(id) == copied.value());
        CHECK(trust.plugins.value(id).size() == 4);
    }
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    const auto list = manager.list();
    const PluginStatus* status = findStatus(list, id);
    REQUIRE(status != nullptr);
    CHECK(status->state == PluginStatus::State::Enabled);
    CHECK(status->thirdParty);
    CHECK(registry.loaded(PluginType::Output).size() == 1);
}

TEST_CASE("AC-25-2：檔案已變更的第三方外掛重新確認後，重新啟動時載入") {
    PluginFixture fixture(QStringLiteral("trust-reconfirm"));
    const QString id = QStringLiteral("third-re");
    fixture.install(id, QStringLiteral("ok"), PluginFixture::manifest(id, QStringLiteral("re.dll")),
                    false);
    REQUIRE(fixture.trust(id));
    writeFile(fixture.pluginsDir + QLatin1Char('/') + id + QStringLiteral("/dep.txt"), "新的");
    {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        manager.loadAll(registry);
        REQUIRE(findStatus(manager.list(), id)->state == PluginStatus::State::FileChanged);
        const auto result = manager.reconfirmPlugin(fixture.confirmation(id));
        REQUIRE(result.hasValue());
        CHECK(result.value());
        CHECK(findStatus(manager.list(), id)->pending == PluginStatus::Pending::Enable);
        CHECK(registry.loaded(PluginType::Output).isEmpty());
    }
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    CHECK(findStatus(manager.list(), id)->state == PluginStatus::State::Enabled);
    CHECK(registry.loaded(PluginType::Output).size() == 1);
}

TEST_CASE("AC-25-2：trust.json 損毀時重新確認先另存備份再寫新的") {
    PluginFixture fixture(QStringLiteral("trust-reconfirm-broken"));
    const QString id = QStringLiteral("third-rb");
    fixture.install(id, QStringLiteral("ok"), PluginFixture::manifest(id, QStringLiteral("rb.dll")),
                    false);
    writeFile(fixture.pluginsDir + QStringLiteral("/trust.json"), "{ 壞掉");
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    REQUIRE(manager.reconfirmPlugin(fixture.confirmation(id)).hasValue());
    CHECK(trustOf(fixture).state == PluginTrust::State::Ok);
    CHECK(trustOf(fixture).plugins.contains(id));
    const QStringList backups =
        QDir(fixture.pluginsDir).entryList({QStringLiteral("trust.json.broken-*")}, QDir::Files);
    REQUIRE(backups.size() == 1);
}

TEST_CASE("AC-25-4：官方 id 不能走第三方的匯入與重新確認") {
    PluginFixture fixture(QStringLiteral("trust-official-api"));
    const QString id = QStringLiteral("fake-offapi");
    fixture.official.push_back({id, sha256Hex(fakePluginDll(QStringLiteral("ok")))});
    // 資料夾裡是別的 DLL：帶了「使用者已確認」也照官方雜湊拒絕
    const QString path = downloaded(fixture, id, QStringLiteral("error"));
    auto manager = fixture.manager();
    const auto imported = manager.importPlugin(path, true);
    REQUIRE_FALSE(imported.hasValue());
    CHECK(imported.error().message.contains(QStringLiteral("不是這個版本的官方外掛")));
    fixture.install(id, QStringLiteral("error"),
                    PluginFixture::manifest(id, QStringLiteral("offapi.dll")), false);
    CHECK_FALSE(manager.reconfirmPlugin(fixture.confirmation(id)).hasValue());
    CHECK(trustOf(fixture).state == PluginTrust::State::Missing);
}

TEST_CASE("AC-25-2：重新確認沒有安裝的外掛時回錯") {
    PluginFixture fixture(QStringLiteral("trust-reconfirm-none"));
    auto manager = fixture.manager();
    const QByteArray digest(64, 'a');
    CHECK_FALSE(manager.reconfirmPlugin({QStringLiteral("nothing"), digest}).hasValue());
    CHECK_FALSE(manager.reconfirmPlugin({QStringLiteral(".."), digest}).hasValue());
}

TEST_CASE("AC-25-2：移除第三方外掛時 trust.json 那一筆一起刪") {
    PluginFixture fixture(QStringLiteral("trust-remove"));
    const QString kept = QStringLiteral("third-kept");
    fixture.install(kept, QStringLiteral("ok"),
                    PluginFixture::manifest(kept, QStringLiteral("kept.dll")), false);
    REQUIRE(fixture.trust(kept));
    QString id;
    SECTION("剛匯入、還沒安裝") {
        id = QStringLiteral("third-staged");
        auto manager = fixture.manager();
        REQUIRE(
            manager.importPlugin(downloaded(fixture, id, QStringLiteral("ok")), true).hasValue());
    }
    SECTION("已安裝") {
        id = QStringLiteral("third-installed");
        fixture.install(id, QStringLiteral("ok"),
                        PluginFixture::manifest(id, QStringLiteral("inst.dll")), false);
        REQUIRE(fixture.trust(id));
    }
    REQUIRE(trustOf(fixture).plugins.contains(id));
    auto manager = fixture.manager();
    const auto result = manager.remove(id);
    REQUIRE(result.hasValue());
    const PluginTrust trust = trustOf(fixture);
    CHECK(trust.state == PluginTrust::State::Ok);
    CHECK_FALSE(trust.plugins.contains(id));
    CHECK(trust.plugins.contains(kept));
}
