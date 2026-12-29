// 移除外掛不跟進連結、官方 id 不分大小寫（T-188，AC-25-1、AC-25-2；不修改使用者的音樂檔）。
// 連結只建在測試暫存資料夾裡，另一邊也在同一個暫存資料夾裡（外掛資料夾外面），不指到使用者的資料夾。
// junction 不需要權限；符號連結建不起來時那一項 SKIP。
#include "library_fixtures.h"
#include "plugin_fixtures.h"

#include "platform/remove_tree.h"

#include <catch2/catch_test_macros.hpp>

#include <QFileInfo>
#include <QSettings>

#include <windows.h>

using auralis::PluginType;
using auralis::core::moveNoFollow;
using auralis::core::PluginRegistryImpl;
using auralis::core::PluginStatus;
using auralis::core::removeTreeNoFollow;
using namespace auralis::test;

namespace {

/// 外掛資料夾外面的資料夾（代表使用者的音樂資料夾），連結都指到這裡。
struct Outside {
    QString path;

    explicit Outside(const QString& name)
        : path(QDir::toNativeSeparators(
              QStringLiteral(AURALIS_TEST_TMP "/plugins/%1-outside").arg(name))) {
        writeBytes(path + QStringLiteral("\\keep.txt"), "留著");
        writeBytes(path + QStringLiteral("\\sub\\keep2.txt"), "留著");
    }

    bool intact() const {
        return QFileInfo::exists(path + QStringLiteral("\\keep.txt")) &&
               QFileInfo::exists(path + QStringLiteral("\\sub\\keep2.txt"));
    }
};

QString native(const QString& path) {
    return QDir::toNativeSeparators(path);
}

/// 已安裝、已確認的第三方外掛；回傳它的資料夾。
QString installThirdParty(PluginFixture& fixture, const QString& id) {
    fixture.install(id, QStringLiteral("ok"),
                    PluginFixture::manifest(id, id + QStringLiteral(".dll")), false);
    REQUIRE(fixture.trust(id));
    return fixture.pluginsDir + QLatin1Char('/') + id;
}

/// 移除後重新啟動（loadAll 先套用上次的待辦）。
void removeAndRestart(PluginFixture& fixture, const QString& id) {
    auto manager = fixture.manager();
    REQUIRE(manager.remove(id).hasValue());
    PluginRegistryImpl registry;
    auto restarted = fixture.manager();
    restarted.loadAll(registry);
}

QStringList pendingRemove(const PluginFixture& fixture) {
    return QSettings(fixture.settingsPath, QSettings::IniFormat)
        .value(QStringLiteral("plugins/pendingRemove"))
        .toStringList();
}

} // namespace

TEST_CASE("AC-25-2：移除外掛時資料夾裡的 junction 只刪連結，另一邊的檔案都還在") {
    PluginFixture fixture(QStringLiteral("remove-junction"));
    const Outside outside(QStringLiteral("remove-junction"));
    const QString folder = installThirdParty(fixture, QStringLiteral("third-link"));
    // . 開頭的子資料夾不在確認範圍，外掛執行期可以在這裡放連結；深一層的也一樣
    makeJunction(native(folder + QStringLiteral("/.cache")), outside.path);
    makeJunction(native(folder + QStringLiteral("/.data/deep/link")), outside.path);
    removeAndRestart(fixture, QStringLiteral("third-link"));
    CHECK(outside.intact());
    CHECK_FALSE(QFileInfo::exists(folder));
    CHECK(pendingRemove(fixture).isEmpty());
}

TEST_CASE("AC-25-2：外掛資料夾本身是 junction 時移除只刪連結") {
    PluginFixture fixture(QStringLiteral("remove-root-junction"));
    const Outside outside(QStringLiteral("remove-root-junction"));
    const QString folder = fixture.pluginsDir + QStringLiteral("/third-root");
    makeJunction(native(folder), outside.path);
    removeAndRestart(fixture, QStringLiteral("third-root"));
    CHECK(outside.intact());
    CHECK_FALSE(QFileInfo::exists(folder));
}

TEST_CASE("AC-25-2：更新外掛時換下來的舊版裡有 junction，刪舊版只刪連結") {
    PluginFixture fixture(QStringLiteral("remove-old-junction"));
    const Outside outside(QStringLiteral("remove-old-junction"));
    const QString id = QStringLiteral("third-old");
    const QString folder = installThirdParty(fixture, id);
    makeJunction(native(folder + QStringLiteral("/.cache")), outside.path);
    // 新版從下載位置匯入：重新啟動時舊版改名成 .old-<id>、新版換上、再刪舊版
    const QString download = fixture.dataDir + QStringLiteral("/download/") + id;
    const QString path = PluginFixture::writeFolder(
        download, QJsonDocument(PluginFixture::manifest(id, id + QStringLiteral(".dll"))).toJson(),
        QStringLiteral("ok"), id + QStringLiteral(".dll"));
    auto manager = fixture.manager();
    REQUIRE(manager.importPlugin(path, true).hasValue());
    PluginRegistryImpl registry;
    auto restarted = fixture.manager();
    restarted.loadAll(registry);
    CHECK(outside.intact());
    CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir + QStringLiteral("/.old-") + id));
    CHECK_FALSE(QFileInfo::exists(folder + QStringLiteral("/.cache")));
}

TEST_CASE("AC-25-2：匯入前清掉的暫存資料夾裡有 junction，只刪連結") {
    PluginFixture fixture(QStringLiteral("remove-temp-junction"));
    const Outside outside(QStringLiteral("remove-temp-junction"));
    const QString id = QStringLiteral("third-temp");
    // 上次匯入寫到一半留下的 <id>.tmp
    makeJunction(native(fixture.pluginsDir + QStringLiteral("/.staging/") + id +
                        QStringLiteral(".tmp/.cache")),
                 outside.path);
    const QString path = PluginFixture::writeFolder(
        fixture.dataDir + QStringLiteral("/download/") + id,
        QJsonDocument(PluginFixture::manifest(id, id + QStringLiteral(".dll"))).toJson(),
        QStringLiteral("ok"), id + QStringLiteral(".dll"));
    auto manager = fixture.manager();
    REQUIRE(manager.importPlugin(path, true).hasValue());
    CHECK(outside.intact());
}

TEST_CASE("AC-25-2：移除外掛時資料夾裡的符號連結只刪連結") {
    PluginFixture fixture(QStringLiteral("remove-symlink"));
    const Outside outside(QStringLiteral("remove-symlink"));
    const QString folder = installThirdParty(fixture, QStringLiteral("third-sym"));
    if (!makeSymlink(native(folder + QStringLiteral("/.cache/dir")), outside.path, true)) {
        SKIP("沒有建立符號連結的權限（要開發人員模式或系統管理員）");
    }
    REQUIRE(makeSymlink(native(folder + QStringLiteral("/.cache/file.txt")),
                        outside.path + QStringLiteral("\\keep.txt"), false));
    removeAndRestart(fixture, QStringLiteral("third-sym"));
    CHECK(outside.intact());
    CHECK_FALSE(QFileInfo::exists(folder));
}

TEST_CASE("AC-25-2：不跟進連結的刪除也刪唯讀檔，不存在算成功，空路徑不刪") {
    PluginFixture fixture(QStringLiteral("remove-tree-basic"));
    const QString folder = native(fixture.dataDir + QStringLiteral("/tree"));
    writeBytes(folder + QStringLiteral("\\a\\b\\readonly.txt"), "x");
    writeBytes(folder + QStringLiteral("\\.hidden.txt"), "x");
    REQUIRE(
        SetFileAttributesW((folder + QStringLiteral("\\a\\b\\readonly.txt")).toStdWString().c_str(),
                           FILE_ATTRIBUTE_READONLY));
    REQUIRE(SetFileAttributesW((folder + QStringLiteral("\\a")).toStdWString().c_str(),
                               FILE_ATTRIBUTE_READONLY));
    CHECK(removeTreeNoFollow(fixture.dataDir, folder));
    CHECK_FALSE(QFileInfo::exists(folder));
    CHECK(removeTreeNoFollow(fixture.dataDir, folder));
    CHECK(removeTreeNoFollow(fixture.dataDir, folder + QStringLiteral("\\沒有\\這層")));
    CHECK_FALSE(removeTreeNoFollow(fixture.dataDir, QString()));
    CHECK_FALSE(removeTreeNoFollow(fixture.dataDir, fixture.dataDir));
    CHECK_FALSE(removeTreeNoFollow(fixture.dataDir, fixture.dataDir + QStringLiteral("/..")));
    CHECK(QFileInfo::exists(fixture.dataDir));
}

TEST_CASE("AC-25-2：起點和要刪的東西之間有一層是 junction 時不刪") {
    PluginFixture fixture(QStringLiteral("remove-tree-middle"));
    const Outside outside(QStringLiteral("remove-tree-middle"));
    const QString middle = native(fixture.dataDir + QStringLiteral("/middle"));
    makeJunction(middle, outside.path);
    CHECK_FALSE(removeTreeNoFollow(fixture.dataDir, middle + QStringLiteral("\\sub")));
    CHECK_FALSE(removeTreeNoFollow(fixture.dataDir, middle + QStringLiteral("\\keep.txt")));
    CHECK(outside.intact());
    // 連結本身照樣刪得掉（只刪連結）
    CHECK(removeTreeNoFollow(fixture.dataDir, middle));
    CHECK_FALSE(QFileInfo::exists(middle));
    CHECK(outside.intact());
}

TEST_CASE("AC-25-2：不跟進連結的改名：中間層或來源是連結、目標已存在時不做") {
    PluginFixture fixture(QStringLiteral("move-tree"));
    const Outside outside(QStringLiteral("move-tree"));
    const QString staging = native(fixture.dataDir + QStringLiteral("/plugins/.staging"));
    const QString plugins = native(fixture.dataDir + QStringLiteral("/plugins"));
    writeBytes(staging + QStringLiteral("\\good\\plugin.json"), "{}");
    CHECK(moveNoFollow(fixture.dataDir, staging + QStringLiteral("\\good"),
                       plugins + QStringLiteral("\\good")));
    CHECK(QFileInfo::exists(plugins + QStringLiteral("\\good\\plugin.json")));
    writeBytes(staging + QStringLiteral("\\good\\plugin.json"), "{}");
    CHECK_FALSE(moveNoFollow(fixture.dataDir, staging + QStringLiteral("\\good"),
                             plugins + QStringLiteral("\\good")));
    makeJunction(staging + QStringLiteral("\\link"), outside.path);
    CHECK_FALSE(moveNoFollow(fixture.dataDir, staging + QStringLiteral("\\link"),
                             plugins + QStringLiteral("\\link")));
    // .staging 本身換成連結：另一邊的子資料夾不能被搬進 plugins
    REQUIRE(removeTreeNoFollow(fixture.dataDir, staging));
    makeJunction(staging, outside.path);
    CHECK_FALSE(moveNoFollow(fixture.dataDir, staging + QStringLiteral("\\sub"),
                             plugins + QStringLiteral("\\sub")));
    CHECK(outside.intact());
    CHECK_FALSE(QFileInfo::exists(plugins + QStringLiteral("\\sub")));
}

TEST_CASE("AC-25-2：.staging 是 junction 時移除與匯入都不碰另一邊") {
    PluginFixture fixture(QStringLiteral("remove-staging-junction"));
    const Outside outside(QStringLiteral("remove-staging-junction"));
    QDir().mkpath(fixture.pluginsDir);
    makeJunction(native(fixture.pluginsDir + QStringLiteral("/.staging")), outside.path);
    // 另一邊的子資料夾 sub 在清單上看起來像「待安裝」的外掛
    auto manager = fixture.manager();
    CHECK(manager.remove(QStringLiteral("sub")).hasValue());
    QSettings(fixture.settingsPath, QSettings::IniFormat)
        .setValue(QStringLiteral("plugins/pendingRemove"), QStringList{QStringLiteral("sub")});
    const QString id = QStringLiteral("third-into");
    const QString path = PluginFixture::writeFolder(
        fixture.dataDir + QStringLiteral("/download/") + id,
        QJsonDocument(PluginFixture::manifest(id, id + QStringLiteral(".dll"))).toJson(),
        QStringLiteral("ok"), id + QStringLiteral(".dll"));
    const auto imported = manager.importPlugin(path, true);
    REQUIRE_FALSE(imported.hasValue());
    CHECK(imported.error().message.contains(QStringLiteral("捷徑連結")));
    PluginRegistryImpl registry;
    auto restarted = fixture.manager();
    restarted.loadAll(registry);
    CHECK(outside.intact());
    CHECK_FALSE(
        QFileInfo::exists(outside.path + QStringLiteral("\\") + id + QStringLiteral(".tmp")));
    CHECK(pendingRemove(fixture) == QStringList{QStringLiteral("sub")});
}

TEST_CASE("AC-25-2：plugins 本身是 junction 時不套用移除") {
    PluginFixture fixture(QStringLiteral("remove-plugins-junction"));
    const Outside outside(QStringLiteral("remove-plugins-junction"));
    makeJunction(native(fixture.pluginsDir), outside.path);
    auto manager = fixture.manager();
    REQUIRE(manager.remove(QStringLiteral("sub")).hasValue());
    PluginRegistryImpl registry;
    auto restarted = fixture.manager();
    restarted.loadAll(registry);
    CHECK(outside.intact());
    CHECK(pendingRemove(fixture) == QStringList{QStringLiteral("sub")});
}

TEST_CASE("AC-25-1：官方 id 只差大小寫的外掛不能匯入，也不當成第三方") {
    PluginFixture fixture(QStringLiteral("official-case-import"));
    fixture.official.push_back(
        {QStringLiteral("AuralisAsio"), sha256Hex(fakePluginDll(QStringLiteral("ok")))});
    // 連 DLL 都和官方的一樣：只差大小寫的 id 不管檔案對不對都拒絕
    for (const QString id : {QStringLiteral("auralisasio"), QStringLiteral("AURALISASIO")}) {
        INFO(id.toStdString());
        const QString path = PluginFixture::writeFolder(
            fixture.dataDir + QStringLiteral("/download/") + id,
            QJsonDocument(PluginFixture::manifest(id, QStringLiteral("variant.dll"))).toJson(),
            QStringLiteral("ok"), QStringLiteral("variant.dll"));
        auto manager = fixture.manager();
        const auto info = manager.inspectPlugin(path);
        REQUIRE(info.hasValue());
        CHECK(info.value().official);
        CHECK_FALSE(info.value().importable);
        CHECK(info.value().reason.contains(QStringLiteral("只差大小寫")));
        const auto imported = manager.importPlugin(path, true);
        REQUIRE_FALSE(imported.hasValue());
        CHECK(imported.error().message == info.value().reason);
        CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir));
    }
}

TEST_CASE("AC-25-1：手寫確認紀錄的官方 id 大小寫變體不載入、DLL 不執行、不能重新確認") {
    PluginFixture fixture(QStringLiteral("official-case-load"));
    fixture.official.push_back(
        {QStringLiteral("AuralisAsio"), sha256Hex(fakePluginDll(QStringLiteral("ok")))});
    const QString id = QStringLiteral("auralisasio");
    fixture.install(id, QStringLiteral("ok"),
                    PluginFixture::manifest(id, QStringLiteral("case-variant.dll")), false);
    REQUIRE(fixture.trust(id));
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    const QList<PluginStatus> list = manager.list();
    const PluginStatus* status = findStatus(list, id);
    REQUIRE(status != nullptr);
    CHECK(status->state != PluginStatus::State::Enabled);
    CHECK(status->reason.contains(QStringLiteral("只差大小寫")));
    CHECK(registry.loaded(PluginType::Output).isEmpty());
    CHECK(GetModuleHandleW(L"case-variant.dll") == nullptr);
    const auto reconfirmed = manager.reconfirmPlugin(fixture.confirmation(id));
    REQUIRE_FALSE(reconfirmed.hasValue());
    CHECK(reconfirmed.error().message.contains(QStringLiteral("只差大小寫")));
}

TEST_CASE("AC-25-1：舊版留下的官方 id 大小寫變體待安裝，不會換掉使用者匯入的官方外掛") {
    PluginFixture fixture(QStringLiteral("official-case-apply"));
    const QString official = QStringLiteral("AuralisAsio");
    fixture.install(official, QStringLiteral("ok"),
                    PluginFixture::manifest(official, QStringLiteral("AuralisAsio.dll")));
    const QString staged = fixture.pluginsDir + QStringLiteral("/.staging/auralisasio");
    PluginFixture::writeFolder(staged,
                               QJsonDocument(PluginFixture::manifest(QStringLiteral("auralisasio"),
                                                                     QStringLiteral("variant.dll")))
                                   .toJson(),
                               QStringLiteral("fnfail"), QStringLiteral("variant.dll"));
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    CHECK_FALSE(QFileInfo::exists(staged));
    const auto manifest = auralis::core::readPluginManifest(
        fixture.pluginsDir + QLatin1Char('/') + official + QStringLiteral("/plugin.json"));
    REQUIRE(manifest.hasValue());
    CHECK(manifest.value().id == official);
    const QList<PluginStatus> list = manager.list();
    const PluginStatus* status = findStatus(list, official);
    REQUIRE(status != nullptr);
    CHECK(status->state == PluginStatus::State::Enabled);
}
