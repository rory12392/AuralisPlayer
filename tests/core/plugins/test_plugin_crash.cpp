// 第三方外掛的當掉偵測（初始化、播放中）、PluginRegistry::status 與第三方旗標（T-177，US-25）。
// 程式真的當掉的情況（子行程）在 check_crash_init.py；這裡直接放殘留的標記驗下次啟動的處理。
#include "plugin_fixtures.h"

#include <auralis/audio_output.h>

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QFileInfo>

using auralis::PluginState;
using auralis::PluginType;
using auralis::core::PluginCrashGuard;
using auralis::core::PluginCrashKind;
using auralis::core::PluginRegistryImpl;
using auralis::core::PluginStatus;
using namespace auralis::test;

namespace {

/// 已安裝、使用者確認過的第三方外掛（不是官方 id）。
QString installTrusted(PluginFixture& fixture, const QString& id, const QString& mode) {
    fixture.install(id, mode, PluginFixture::manifest(id, id + QStringLiteral(".dll")), false);
    REQUIRE(fixture.trust(id));
    return fixture.pluginsDir + QLatin1Char('/') + id;
}

/// 外掛資料夾現在的雜湊（標記裡用的）。
QByteArray digestOf(const QString& folder) {
    const auto files = auralis::core::hashPluginFolder(folder);
    REQUIRE(files.hasValue());
    return auralis::core::pluginFolderDigest(files.value());
}

PluginStatus statusAfterLoad(auralis::core::PluginManager& manager, const QString& id,
                             PluginRegistryImpl& registry) {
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

} // namespace

TEST_CASE("AC-25-3：初始化時程式結束（殘留的載入標記），下次啟動停用那個第三方外掛") {
    PluginFixture fixture(QStringLiteral("crash-init"));
    const QString id = QStringLiteral("third-init");
    const QString folder = installTrusted(fixture, id, QStringLiteral("ok"));
    // 上一次執行在載入這個外掛時結束：標記寫了、沒有刪
    PluginCrashGuard(fixture.pluginsDir)
        .beginInit(QStringLiteral("load"), {{id, digestOf(folder)}});

    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    const PluginStatus status = statusAfterLoad(manager, id, registry);
    CHECK(status.state == PluginStatus::State::InitFailed);
    CHECK(auralis::core::toString(status.state) == QStringLiteral("initFailed"));
    CHECK(status.reason.contains(QStringLiteral("沒有完成初始化")));
    CHECK(registry.loaded(PluginType::Output).isEmpty());
    CHECK(registry.status(id) == PluginState::InitFailed);
    const auto notices = manager.newlyAutoDisabled();
    REQUIRE(notices.size() == 1);
    CHECK(notices.front().id == id);
    CHECK(notices.front().name == QStringLiteral("測試外掛"));
    CHECK(notices.front().kind == PluginCrashKind::InitFailed);
    const PluginCrashGuard paths(fixture.pluginsDir);
    CHECK_FALSE(QFileInfo::exists(paths.initMarkerPath()));
    CHECK(QFileInfo::exists(paths.recordPath()));

    // 再啟動一次：仍然停用，但不是這次新停用的（不再通知）
    auto again = fixture.manager();
    PluginRegistryImpl registry2;
    CHECK(statusAfterLoad(again, id, registry2).state == PluginStatus::State::InitFailed);
    CHECK(again.newlyAutoDisabled().isEmpty());
}

TEST_CASE("AC-25-3：模組啟動完之前程式結束（建立物件時）也算初始化失敗") {
    PluginFixture fixture(QStringLiteral("crash-start"));
    const QString id = QStringLiteral("third-start");
    installTrusted(fixture, id, QStringLiteral("ok"));
    const PluginCrashGuard paths(fixture.pluginsDir);
    {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::Enabled);
        // 載入完到模組啟動完之間標記都在；沒有呼叫 modulesStarted 就像程式在這段時間結束
        CHECK(QFileInfo::exists(paths.initMarkerPath()));
    }
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::InitFailed);
}

TEST_CASE("AC-25-3：模組啟動完就刪掉初始化標記，下次照常載入") {
    PluginFixture fixture(QStringLiteral("crash-start-ok"));
    const QString id = QStringLiteral("third-started");
    installTrusted(fixture, id, QStringLiteral("ok"));
    {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        manager.loadAll(registry);
        manager.modulesStarted();
        CHECK_FALSE(QFileInfo::exists(PluginCrashGuard(fixture.pluginsDir).initMarkerPath()));
    }
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::Enabled);
    CHECK(manager.newlyAutoDisabled().isEmpty());
}

TEST_CASE("AC-25-3：播放中程式異常結束，下次啟動把當時的第三方外掛標為疑似造成當掉") {
    PluginFixture fixture(QStringLiteral("crash-playing"));
    const QString id = QStringLiteral("third-playing");
    installTrusted(fixture, id, QStringLiteral("ok"));
    const PluginCrashGuard paths(fixture.pluginsDir);
    {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        manager.loadAll(registry);
        manager.modulesStarted();
        manager.setPlaying(true);
        CHECK(QFileInfo::exists(paths.playingMarkerPath()));
        // 沒有 setPlaying(false)：程式在播放中結束
    }
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    const PluginStatus status = statusAfterLoad(manager, id, registry);
    CHECK(status.state == PluginStatus::State::SuspectedCrash);
    CHECK(auralis::core::toString(status.state) == QStringLiteral("suspectedCrash"));
    CHECK(status.reason.contains(QStringLiteral("播放中異常結束")));
    CHECK(registry.status(id) == PluginState::SuspectedCrash);
    CHECK(registry.loaded(PluginType::Output).isEmpty());
    REQUIRE(manager.newlyAutoDisabled().size() == 1);
    CHECK(manager.newlyAutoDisabled().front().kind == PluginCrashKind::SuspectedCrash);
    CHECK_FALSE(QFileInfo::exists(paths.playingMarkerPath()));
}

TEST_CASE("AC-25-3：停止、暫停或正常結束時刪掉播放中標記，下次照常載入") {
    PluginFixture fixture(QStringLiteral("crash-stopped"));
    const QString id = QStringLiteral("third-stopped");
    installTrusted(fixture, id, QStringLiteral("ok"));
    const PluginCrashGuard paths(fixture.pluginsDir);
    {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        manager.loadAll(registry);
        manager.modulesStarted();
        manager.setPlaying(true);
        manager.setPlaying(false);
        CHECK_FALSE(QFileInfo::exists(paths.playingMarkerPath()));
        manager.setPlaying(true);
        CHECK(QFileInfo::exists(paths.playingMarkerPath()));
        manager.setPlaying(false);
    }
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::Enabled);
}

TEST_CASE("AC-25-3：官方外掛不寫標記、不受殘留標記影響") {
    PluginFixture fixture(QStringLiteral("crash-official"));
    const QString id = QStringLiteral("fake-ok");
    fixture.install(id, QStringLiteral("ok"),
                    PluginFixture::manifest(id, QStringLiteral("fake_plugin_ok.dll")));
    const PluginCrashGuard paths(fixture.pluginsDir);
    // 就算標記裡有官方 id（不會發生），官方外掛也不看自動停用
    PluginCrashGuard(fixture.pluginsDir)
        .beginInit(QStringLiteral("load"), {{id, QByteArray(64, 'a')}});
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::Enabled);
    REQUIRE(registry.loaded(PluginType::Output).size() == 1);
    CHECK_FALSE(registry.loaded(PluginType::Output).front().thirdParty);
    CHECK_FALSE(QFileInfo::exists(paths.initMarkerPath()));
    manager.modulesStarted();
    manager.setPlaying(true);
    CHECK_FALSE(QFileInfo::exists(paths.playingMarkerPath()));
    CHECK_FALSE(QFileInfo::exists(paths.initMarkerPath()));
}

TEST_CASE("AC-25-3：外掛換了檔案（雜湊不同）不沿用自動停用") {
    PluginFixture fixture(QStringLiteral("crash-changed"));
    const QString id = QStringLiteral("third-changed");
    const QString folder = installTrusted(fixture, id, QStringLiteral("ok"));
    PluginCrashGuard(fixture.pluginsDir)
        .beginInit(QStringLiteral("load"), {{id, digestOf(folder)}});
    {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::InitFailed);
    }
    // 作者出了新版：檔案變了，使用者重新確認
    writeFile(folder + QStringLiteral("/readme.txt"), "新版");
    REQUIRE(fixture.trust(id));
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::Enabled);
    CHECK_FALSE(QFileInfo::exists(PluginCrashGuard(fixture.pluginsDir).recordPath()));
}

TEST_CASE("AC-25-3：手動重新啟用清掉自動停用，重新啟動後載入") {
    PluginFixture fixture(QStringLiteral("crash-reenable"));
    const QString id = QStringLiteral("third-reenable");
    const QString folder = installTrusted(fixture, id, QStringLiteral("ok"));
    PluginCrashGuard(fixture.pluginsDir)
        .beginInit(QStringLiteral("load"), {{id, digestOf(folder)}});
    {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::InitFailed);
        REQUIRE(manager.setEnabled(id, true).hasValue());
        const auto list = manager.list();
        CHECK(findStatus(list, id)->pending == PluginStatus::Pending::Enable);
    }
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::Enabled);
}

TEST_CASE("AC-25-3：標記或紀錄損毀時當成沒有，不當掉") {
    PluginFixture fixture(QStringLiteral("crash-broken"));
    const QString id = QStringLiteral("third-broken");
    installTrusted(fixture, id, QStringLiteral("ok"));
    const PluginCrashGuard paths(fixture.pluginsDir);
    writeFile(paths.initMarkerPath(), "{ 不是 JSON");
    writeFile(paths.playingMarkerPath(),
              R"({"version":1,"session":"x","plugins":[{"id":"third-broken","hash":"短"}]})");
    writeFile(paths.recordPath(), "\xff\xfe");
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::Enabled);
    CHECK(manager.newlyAutoDisabled().isEmpty());
    CHECK_FALSE(QFileInfo::exists(paths.playingMarkerPath()));
}

TEST_CASE("AC-25-4：第三方進入點丟例外只停用它自己，不留標記、不自動停用") {
    PluginFixture fixture(QStringLiteral("crash-throw"));
    const QString id = QStringLiteral("third-throw");
    installTrusted(fixture, id, QStringLiteral("throw"));
    installTrusted(fixture, QStringLiteral("third-fine"), QStringLiteral("ok"));
    for (int run = 0; run < 2; ++run) {
        auto manager = fixture.manager();
        PluginRegistryImpl registry;
        CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::LoadFailed);
        CHECK(registry.status(id) == PluginState::Broken);
        CHECK(registry.status(QStringLiteral("third-fine")) == PluginState::Enabled);
        REQUIRE(registry.loaded(PluginType::Output).size() == 1);
        CHECK(registry.loaded(PluginType::Output).front().thirdParty);
        manager.modulesStarted();
        CHECK_FALSE(QFileInfo::exists(PluginCrashGuard(fixture.pluginsDir).initMarkerPath()));
    }
}

TEST_CASE("AC-25-4：官方 id 的雜湊驗證不變（確認紀錄繞不過）") {
    PluginFixture fixture(QStringLiteral("crash-official-hash"));
    const QString id = QStringLiteral("Official");
    fixture.install(id, QStringLiteral("ok"),
                    PluginFixture::manifest(id, id + QStringLiteral(".dll")), false);
    fixture.official.push_back({id, QByteArray(64, '0')});
    REQUIRE(fixture.trust(id));
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    CHECK(statusAfterLoad(manager, id, registry).state == PluginStatus::State::FileMismatch);
    CHECK(registry.status(id) == PluginState::Broken);
}

TEST_CASE("T-177：PluginRegistry::status 回每個外掛在這次執行的狀態") {
    PluginFixture fixture(QStringLiteral("crash-status"));
    fixture.install(QStringLiteral("fake-abi"), QStringLiteral("abi"),
                    PluginFixture::manifest(QStringLiteral("fake-abi"), QStringLiteral("a.dll")));
    fixture.install(QStringLiteral("fake-off"), QStringLiteral("ok"),
                    PluginFixture::manifest(QStringLiteral("fake-off"), QStringLiteral("o.dll")));
    QJsonObject decoder =
        PluginFixture::manifest(QStringLiteral("fake-dec"), QStringLiteral("d.dll"));
    decoder.insert(QStringLiteral("type"), QStringLiteral("decoder"));
    fixture.install(QStringLiteral("fake-dec"), QStringLiteral("ok"), decoder);
    fixture.install(QStringLiteral("third-new"), QStringLiteral("ok"),
                    PluginFixture::manifest(QStringLiteral("third-new"), QStringLiteral("n.dll")),
                    false);
    REQUIRE(fixture.manager().setEnabled(QStringLiteral("fake-off"), false).hasValue());
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    CHECK(registry.status(QStringLiteral("fake-abi")) == PluginState::VersionMismatch);
    CHECK(registry.status(QStringLiteral("fake-off")) == PluginState::UserDisabled);
    CHECK(registry.status(QStringLiteral("fake-dec")) == PluginState::Unsupported);
    CHECK(registry.status(QStringLiteral("third-new")) == PluginState::FileChanged);
    CHECK(registry.status(QStringLiteral("nobody")) == PluginState::NotInstalled);
}

TEST_CASE("T-177：輸出路徑預設不是第三方") {
    struct Factory final : auralis::IOutputBackendFactory {
        QString name() const override { return QStringLiteral("x"); }
        QList<auralis::OutputDevice> devices() override { return {}; }
        auralis::Result<std::unique_ptr<auralis::IOutputBackend>> create(const QString&) override {
            return auralis::Error{QStringLiteral("沒有"), 0, QStringLiteral("create")};
        }
    };
    const Factory factory;
    CHECK_FALSE(factory.thirdParty());
}
