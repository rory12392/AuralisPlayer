// 當掉標記刪不掉時（正被別的程式開著）記得還沒刪、寫警告、之後再刪（T-213，US-25）。
// 沒有再刪的話，下次啟動會把正常結束的外掛誤判成當掉而停用。
#include "plugin_fixtures.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QFileInfo>

using auralis::core::hashPluginFolder;
using auralis::core::PluginCrashGuard;
using auralis::core::pluginFolderDigest;
using auralis::core::PluginMark;
using auralis::core::PluginRegistryImpl;
using auralis::core::PluginStatus;
using namespace auralis::test;

namespace {

const QList<PluginMark> kMarks{{QStringLiteral("third-mark"), QByteArray(64, 'a')}};
const QList<PluginMark> kOther{{QStringLiteral("third-other"), QByteArray(64, 'b')}};

QStringList g_messages;
void collectMessage(QtMsgType, const QMessageLogContext&, const QString& text) {
    g_messages.append(text);
}

/// 執行 action，回傳期間提到 name 的日誌行數。
template <typename Action> qsizetype warningsAbout(const QString& name, Action action) {
    g_messages.clear();
    const QtMessageHandler previous = qInstallMessageHandler(collectMessage);
    action();
    qInstallMessageHandler(previous);
    return g_messages.filter(name).size();
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// 已安裝、使用者確認過的第三方外掛，回傳它的標記。
PluginMark installTrusted(PluginFixture& fixture, const QString& id) {
    fixture.install(id, QStringLiteral("ok"),
                    PluginFixture::manifest(id, QStringLiteral("plug.dll")), false);
    REQUIRE(fixture.trust(id));
    const auto files = hashPluginFolder(fixture.pluginsDir + QLatin1Char('/') + id);
    REQUIRE(files.hasValue());
    return {id, pluginFolderDigest(files.value())};
}

PluginStatus::State stateAfterLoad(auralis::core::PluginManager& manager, const QString& id) {
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    const auto list = manager.list();
    const PluginStatus* status = findStatus(list, id);
    REQUIRE(status != nullptr);
    return status->state;
}

} // namespace

TEST_CASE("AC-25-3：刪初始化標記失敗時寫警告，播放狀態改變或結束前再刪") {
    PluginFixture fixture(QStringLiteral("retry-init"));
    PluginCrashGuard guard(fixture.pluginsDir);
    guard.beginInit(QStringLiteral("start"), kMarks);
    QFile held(guard.initMarkerPath());
    REQUIRE(held.open(QIODevice::ReadOnly));
    CHECK(warningsAbout(QStringLiteral("crash-init.json"), [&] { guard.endInit(); }) == 1);
    CHECK(QFileInfo::exists(guard.initMarkerPath()));
    held.close();
    SECTION("開始播放") {
        guard.setPlaying(kMarks);
    }
    SECTION("停止播放、登出、結束前") {
        guard.setPlaying({});
    }
    CHECK_FALSE(QFileInfo::exists(guard.initMarkerPath()));
}

TEST_CASE("AC-25-3：初始化標記本來就不在時算成功；還在初始化時不會被播放狀態刪掉") {
    PluginFixture fixture(QStringLiteral("retry-init-gone"));
    PluginCrashGuard guard(fixture.pluginsDir);
    guard.beginInit(QStringLiteral("load"), kMarks);
    REQUIRE(QFile::remove(guard.initMarkerPath()));
    CHECK(warningsAbout(QStringLiteral("crash-init.json"), [&] { guard.endInit(); }) == 0);

    // 上一個沒刪掉、又開始新的初始化：這時的標記是有效的，不能刪
    guard.beginInit(QStringLiteral("load"), kMarks);
    {
        QFile held(guard.initMarkerPath());
        REQUIRE(held.open(QIODevice::ReadOnly));
        guard.endInit();
    }
    guard.beginInit(QStringLiteral("start"), kOther);
    guard.setPlaying({});
    CHECK(readFile(guard.initMarkerPath()).contains("third-other"));
    guard.endInit();
    CHECK_FALSE(QFileInfo::exists(guard.initMarkerPath()));
}

TEST_CASE("AC-25-3：啟動時殘留的標記刪不掉，寫警告並在之後再刪") {
    PluginFixture fixture(QStringLiteral("retry-recover"));
    PluginCrashGuard(fixture.pluginsDir).beginInit(QStringLiteral("load"), kMarks);
    PluginCrashGuard(fixture.pluginsDir).setPlaying(kOther);
    PluginCrashGuard guard(fixture.pluginsDir);
    QFile heldInit(guard.initMarkerPath());
    QFile heldPlaying(guard.playingMarkerPath());
    REQUIRE(heldInit.open(QIODevice::ReadOnly));
    REQUIRE(heldPlaying.open(QIODevice::ReadOnly));
    qsizetype recovered = 0;
    CHECK(warningsAbout(QStringLiteral("刪不掉"), [&] { recovered = guard.recover().size(); }) ==
          2);
    CHECK(recovered == 2);
    CHECK(QFileInfo::exists(guard.initMarkerPath()));
    CHECK(QFileInfo::exists(guard.playingMarkerPath()));
    heldInit.close();
    heldPlaying.close();
    SECTION("停止播放、登出、結束前") {
        guard.setPlaying({});
        CHECK_FALSE(QFileInfo::exists(guard.playingMarkerPath()));
    }
    SECTION("開始播放：播放中標記換成這次的外掛，不留著上次的") {
        guard.setPlaying(kMarks);
        const QByteArray marker = readFile(guard.playingMarkerPath());
        CHECK(marker.contains("third-mark"));
        CHECK_FALSE(marker.contains("third-other"));
        guard.setPlaying({});
        CHECK_FALSE(QFileInfo::exists(guard.playingMarkerPath()));
    }
    CHECK_FALSE(QFileInfo::exists(guard.initMarkerPath()));
}

TEST_CASE("AC-25-3：啟動時標記一時刪不掉，正常結束後下次啟動不會再誤停用") {
    PluginFixture fixture(QStringLiteral("retry-next-start"));
    const QString id = QStringLiteral("third-next");
    const PluginMark mark = installTrusted(fixture, id);
    PluginCrashGuard(fixture.pluginsDir).setPlaying({mark});
    {
        auto manager = fixture.manager();
        QFile held(PluginCrashGuard(fixture.pluginsDir).playingMarkerPath());
        REQUIRE(held.open(QIODevice::ReadOnly));
        CHECK(stateAfterLoad(manager, id) == PluginStatus::State::SuspectedCrash);
        held.close();
        // 使用者重新啟用，然後正常結束程式
        REQUIRE(manager.setEnabled(id, true).hasValue());
        manager.modulesStarted();
        manager.setPlaying(false);
    }
    auto next = fixture.manager();
    CHECK(stateAfterLoad(next, id) == PluginStatus::State::Enabled);
}

TEST_CASE("AC-25-3：只觀察時標記照舊不動，也不寫刪不掉的警告") {
    PluginFixture fixture(QStringLiteral("retry-observe"));
    PluginCrashGuard(fixture.pluginsDir).beginInit(QStringLiteral("load"), kMarks);
    PluginCrashGuard(fixture.pluginsDir).setPlaying(kMarks);
    PluginCrashGuard guard(fixture.pluginsDir);
    guard.setObserveOnly();
    CHECK(warningsAbout(QStringLiteral("刪不掉"), [&] {
              guard.recover();
              guard.endInit();
              guard.setPlaying(kMarks);
              guard.setPlaying({});
          }) == 0);
    CHECK(QFileInfo::exists(guard.initMarkerPath()));
    CHECK(QFileInfo::exists(guard.playingMarkerPath()));
}
