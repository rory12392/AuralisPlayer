// 外掛的啟動加固（T-204，US-25）：工作階段結束、只觀察模式、DLL 檔名的大小寫、標誌圖。
// 主程式真的播放、收登出訊息、同時跑一次性模式的部分在 check_*.py。
#include "plugin_fixtures.h"
#include "process_guard.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QFileInfo>

using auralis::core::PluginCrashGuard;
using auralis::core::PluginRegistryImpl;
using auralis::core::PluginStatus;
using namespace auralis::test;

namespace {

/// 已安裝的第三方外掛（ok 模式，還沒確認），dll 是 plugin.json 寫的檔名。
QString installThirdParty(PluginFixture& fixture, const QString& id, QJsonObject json = {}) {
    if (json.isEmpty()) {
        json = PluginFixture::manifest(id, id + QStringLiteral(".dll"));
    }
    fixture.install(id, QStringLiteral("ok"), json, false);
    return fixture.pluginsDir + QLatin1Char('/') + id;
}

PluginStatus load(auralis::core::PluginManager& manager, const QString& id) {
    PluginRegistryImpl registry;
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

} // namespace

TEST_CASE("P-132：工作階段真的結束時刪掉播放中標記，之後不再寫") {
    PluginFixture fixture(QStringLiteral("startup-session"));
    const QString id = QStringLiteral("third-session");
    installThirdParty(fixture, id);
    REQUIRE(fixture.trust(id));
    const PluginCrashGuard paths(fixture.pluginsDir);
    {
        auto manager = fixture.manager();
        REQUIRE(load(manager, id).state == PluginStatus::State::Enabled);
        manager.modulesStarted();
        manager.setPlaying(true);
        REQUIRE(QFileInfo::exists(paths.playingMarkerPath()));

        auralis::app::SessionEndFilter filter([&manager] { manager.sessionEnding(); });
        const auto send = [&filter](UINT message, WPARAM wParam) {
            MSG msg{};
            msg.message = message;
            msg.wParam = wParam;
            CHECK_FALSE(filter.nativeEventFilter("windows_generic_MSG", &msg, nullptr));
        };
        // 問能不能結束、登出被取消：標記照舊
        send(WM_QUERYENDSESSION, 0);
        send(WM_ENDSESSION, FALSE);
        CHECK(QFileInfo::exists(paths.playingMarkerPath()));
        send(WM_ENDSESSION, TRUE);
        CHECK_FALSE(QFileInfo::exists(paths.playingMarkerPath()));
        // 結束前又換到下一首：不再寫標記
        manager.setPlaying(true);
        CHECK_FALSE(QFileInfo::exists(paths.playingMarkerPath()));
    }
    auto manager = fixture.manager();
    CHECK(load(manager, id).state == PluginStatus::State::Enabled);
    CHECK(manager.newlyAutoDisabled().isEmpty());
}

TEST_CASE("P-134：plugin.json 的 DLL 檔名和實際只差大小寫時照常載入") {
    PluginFixture fixture(QStringLiteral("startup-case"));
    const QString id = QStringLiteral("third-case");
    const QString folder =
        installThirdParty(fixture, id, PluginFixture::manifest(id, QStringLiteral("Third.dll")));
    // 實際檔名是 Third.dll，plugin.json 改寫成 THIRD.DLL
    writeFile(folder + QStringLiteral("/plugin.json"),
              QJsonDocument(PluginFixture::manifest(id, QStringLiteral("THIRD.DLL"))).toJson());
    REQUIRE(fixture.trust(id));
    // 確認紀錄的鍵照實際檔名保存
    const QByteArray record = readFile(fixture.pluginsDir + QStringLiteral("/trust.json"));
    CHECK(record.contains("\"Third.dll\""));
    {
        auto manager = fixture.manager();
        const PluginStatus status = load(manager, id);
        INFO(status.reason.toStdString());
        CHECK(status.state == PluginStatus::State::Enabled);
        manager.modulesStarted();
    }
    CHECK(readFile(fixture.pluginsDir + QStringLiteral("/trust.json")) == record);
}

TEST_CASE("P-135：只觀察時不收標記、不套用待辦、不寫也不刪標記，照舊讀自動停用") {
    PluginFixture fixture(QStringLiteral("startup-observe"));
    const QString id = QStringLiteral("third-main");
    const QString blocked = QStringLiteral("third-blocked");
    installThirdParty(fixture, id);
    REQUIRE(fixture.trust(id));
    const QString blockedFolder = installThirdParty(fixture, blocked);
    REQUIRE(fixture.trust(blocked));
    const auto files = auralis::core::hashPluginFolder(blockedFolder);
    REQUIRE(files.hasValue());
    // third-blocked 之前已經自動停用
    PluginCrashGuard(fixture.pluginsDir)
        .beginInit(QStringLiteral("load"),
                   {{blocked, auralis::core::pluginFolderDigest(files.value())}});

    auto primary = fixture.manager();
    REQUIRE(load(primary, id).state == PluginStatus::State::Enabled);
    const PluginCrashGuard paths(fixture.pluginsDir);
    // 主程式播放中（這裡連初始化標記都還在）
    primary.setPlaying(true);
    const QByteArray playing = readFile(paths.playingMarkerPath());
    const QByteArray init = readFile(paths.initMarkerPath());
    const QByteArray record = readFile(paths.recordPath());
    REQUIRE_FALSE(playing.isEmpty());
    REQUIRE_FALSE(init.isEmpty());
    REQUIRE(record.contains("third-blocked"));
    // 主程式裡按了移除（沒有載入過的外掛，DLL 刪得掉）與匯入，等重新啟動才生效
    const QString removedFolder = installThirdParty(fixture, QStringLiteral("third-old"));
    const QString waiting = fixture.pluginsDir + QStringLiteral("/.staging/third-new");
    PluginFixture::writeFolder(
        waiting,
        QJsonDocument(PluginFixture::manifest(QStringLiteral("third-new"), QStringLiteral("n.dll")))
            .toJson(),
        QStringLiteral("ok"), QStringLiteral("n.dll"));
    REQUIRE(primary.remove(QStringLiteral("third-old")).hasValue());

    {
        auto observer = fixture.manager();
        observer.setObserveOnly();
        PluginRegistryImpl registry;
        observer.loadAll(registry);
        const auto list = observer.list();
        CHECK(findStatus(list, id)->state == PluginStatus::State::Enabled);
        CHECK(findStatus(list, blocked)->state == PluginStatus::State::InitFailed);
        CHECK(observer.newlyAutoDisabled().isEmpty());
        observer.modulesStarted();
        observer.setPlaying(true);
        observer.setPlaying(false);
        observer.sessionEnding();
    }
    CHECK(readFile(paths.playingMarkerPath()) == playing);
    CHECK(readFile(paths.initMarkerPath()) == init);
    CHECK(readFile(paths.recordPath()) == record);
    CHECK(QFileInfo::exists(waiting));
    CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir + QStringLiteral("/third-new")));
    CHECK(QFileInfo::exists(removedFolder));

    // 不是只觀察時照舊收標記、套用待辦
    auto next = fixture.manager();
    PluginRegistryImpl registry;
    next.loadAll(registry);
    CHECK_FALSE(QFileInfo::exists(paths.playingMarkerPath()));
    CHECK(QFileInfo::exists(fixture.pluginsDir + QStringLiteral("/third-new")));
    CHECK_FALSE(QFileInfo::exists(removedFolder));
}

TEST_CASE("P-143：第三方外掛通過確認後才給標誌圖") {
    PluginFixture fixture(QStringLiteral("startup-logo"));
    const QString id = QStringLiteral("third-logo");
    QJsonObject json = PluginFixture::manifest(id, id + QStringLiteral(".dll"));
    json.insert(QStringLiteral("logo"),
                QJsonObject{{QStringLiteral("dark"), QStringLiteral("dark.png")},
                            {QStringLiteral("light"), QStringLiteral("light.png")}});
    const QString folder = installThirdParty(fixture, id, json);
    writeFile(folder + QStringLiteral("/dark.png"), "圖一");
    writeFile(folder + QStringLiteral("/light.png"), "圖二");
    const auto logos = [&fixture, &id] {
        auto manager = fixture.manager();
        const PluginStatus status = load(manager, id);
        manager.modulesStarted();
        return std::pair{status.state, QStringList{QFileInfo(status.logoDark).fileName(),
                                                   QFileInfo(status.logoLight).fileName()}};
    };
    const QStringList none{QString(), QString()};
    const QStringList both{QStringLiteral("dark.png"), QStringLiteral("light.png")};
    // 還沒確認
    CHECK(logos() == std::pair{PluginStatus::State::FileChanged, none});
    REQUIRE(fixture.trust(id));
    CHECK(logos() == std::pair{PluginStatus::State::Enabled, both});
    // 使用者停用的已確認外掛照樣有
    REQUIRE(fixture.manager().setEnabled(id, false).hasValue());
    CHECK(logos() == std::pair{PluginStatus::State::Disabled, both});
    // 確認後圖檔被換掉
    writeFile(folder + QStringLiteral("/dark.png"), "換過的圖");
    CHECK(logos() == std::pair{PluginStatus::State::FileChanged, none});
}
