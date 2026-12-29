// 核心登記到指令面板的指令（S-23「指令」，T-240）：四種都真的有作用。輸出清單與播放服務是假的，
// 音樂庫是測試暫存的資料庫與空的資料夾。
#include "fake_outputs.h"
#include "fake_playback_service.h"
#include "library/migrator.h"
#include "modules/core_services.h"
#include "palette/core_commands.h"
#include "shell/library_controller.h"
#include "shell/output_controller.h"
#include "theme/theme_controller.h"

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QTest>

using namespace auralis;

namespace {

struct Fixture {
    QString settings = QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/t-240-commands.ini");
    core::CoreServices services;
    test::FakePlaybackService playback;
    test::FakeOutputs outputs;
    ui::OutputController output{playback, nullptr, outputs.hooks()};
    ui::LibraryController library{services.libraryManager, services.library, &services.dialogs,
                                  &services.notifier};
    ui::ThemeController theme{settings, nullptr, [] {
                                  return false;
                              }};

    Fixture() {
        ui::registerCoreCommands(services.ui, services.navigator, services.notifier, output,
                                 library, theme);
        output.refreshDevices();
        output.waitForDevices();
    }
    const core::CommandRegistry& commands() const { return services.ui.commands(); }
    QStringList titles(const QString& prefix) const {
        QStringList list;
        for (const auto& info : commands().list()) {
            if (info.id.startsWith(prefix)) {
                list.append(info.title);
            }
        }
        return list;
    }
    QList<UiCommandOption> outputOptions() {
        QList<UiCommandOption> options;
        REQUIRE(commands().requestOptions(QStringLiteral("output/device"),
                                          [&](const auto& reply) { options = reply; }));
        output.waitForDevices();
        // 之後的更新也會回到 options，先換掉監聽才能離開
        const auto copy = options;
        REQUIRE(commands().requestOptions(QStringLiteral("output/device"), [](const auto&) {}));
        output.waitForDevices();
        return copy;
    }
};

} // namespace

TEST_CASE("AC-37-3：「輸出裝置…」的第二層是輸出面板的裝置清單，選了立即切換") {
    Fixture f;
    const QString id = QStringLiteral("output/device");
    auto options = f.outputOptions();
    REQUIRE(options.size() == 3);
    CHECK(options.at(0).title == QStringLiteral("Spring 3"));
    CHECK(options.at(0).description == QStringLiteral("WASAPI 獨占 · 位元完美"));
    CHECK(options.at(0).current);
    // 同名的裝置在不同路徑，id 不能相同
    CHECK(options.at(2).title == QStringLiteral("Spring 3"));
    CHECK(options.at(2).id != options.at(0).id);

    CHECK(f.commands().choose(id, options.at(2).id));
    CHECK(f.outputs.selected == QStringList{QStringLiteral("sh1")});
    CHECK(f.commands().value(id) == QStringLiteral("Spring 3"));
    CHECK(f.outputOptions().at(2).current);

    SECTION("清單順序變了，選的還是同一個裝置") {
        f.outputs.options.move(1, 0);
        f.output.refreshDevices();
        f.output.waitForDevices();
        CHECK(f.commands().choose(id, options.at(1).id));
        CHECK(f.outputs.selected.constLast() == QStringLiteral("ex2"));
    }
    SECTION("被佔用：不切換，用通知說原因") {
        f.outputs.busy.insert(QStringLiteral("ex2"));
        CHECK(f.commands().choose(id, options.at(1).id));
        CHECK(f.outputs.current.deviceId == QStringLiteral("sh1"));
        const QVariantMap notice = f.services.notifier.property("current").toMap();
        CHECK(notice.value(QStringLiteral("text")).toString() ==
              QStringLiteral("沒有切換到「喇叭」：裝置被其他程式使用中"));
        CHECK(notice.value(QStringLiteral("kind")).toString() == QStringLiteral("error"));
    }
    SECTION("裝置已經拔掉") {
        f.outputs.options.removeAt(1);
        f.output.refreshDevices();
        f.output.waitForDevices();
        CHECK(f.commands().choose(id, options.at(1).id));
        CHECK(f.outputs.selected.size() == 1);
        const QVariantMap notice = f.services.notifier.property("current").toMap();
        CHECK(notice.value(QStringLiteral("text")).toString() ==
              QStringLiteral("這個輸出裝置已經不在"));
    }
}

TEST_CASE("AC-37-3：「外觀：…」改的是設定頁同一個主題設定") {
    Fixture f;
    CHECK(f.titles(QStringLiteral("appearance/")) == QStringList{QStringLiteral("外觀：深色"),
                                                                 QStringLiteral("外觀：淺色"),
                                                                 QStringLiteral("外觀：跟隨系統")});
    for (const QString& mode :
         {QStringLiteral("void"), QStringLiteral("paper"), QStringLiteral("system")}) {
        const QString id = QStringLiteral("appearance/") + mode;
        CHECK(f.commands().run(id));
        CHECK(f.theme.mode() == mode);
        CHECK(f.commands().value(id) == QStringLiteral("目前"));
    }
    CHECK(f.commands().value(QStringLiteral("appearance/void")).isEmpty());
}

TEST_CASE("AC-37-3：「開啟設定：<分區名>」和設定頁同一份清單，模組晚登記的分區也有") {
    Fixture f;
    f.services.ui.addPage({QStringLiteral("settings"), QStringLiteral("設定"),
                           QUrl(QStringLiteral("qrc:/x.qml")), 0});
    CHECK(f.titles(QStringLiteral("settings/")) ==
          QStringList{QStringLiteral("開啟設定：音樂資料夾"), QStringLiteral("開啟設定：輸出"),
                      QStringLiteral("開啟設定：播放"), QStringLiteral("開啟設定：外掛"),
                      QStringLiteral("開啟設定：外觀"), QStringLiteral("開啟設定：關於")});
    f.services.ui.addSettingsSection(
        {QStringLiteral("lyrics"), QStringLiteral("歌詞"), QUrl(QStringLiteral("qrc:/y.qml")), 10});
    CHECK(f.titles(QStringLiteral("settings/")).value(3) == QStringLiteral("開啟設定：歌詞"));
    CHECK(f.commands().run(QStringLiteral("settings/lyrics")));
    CHECK(f.services.navigator.currentPage() == QStringLiteral("settings"));
    CHECK(f.services.navigator.params().value(QStringLiteral("section")).toString() ==
          QStringLiteral("lyrics"));
}

TEST_CASE("AC-37-3：「重新掃描音樂庫」真的開始掃描；沒有音樂資料夾時停用並說明") {
    Fixture f;
    const QString id = QStringLiteral("library/rescan");
    CHECK_FALSE(f.commands().isEnabled(id));
    CHECK(f.commands().value(id) == QStringLiteral("還沒有音樂資料夾"));
    CHECK_FALSE(f.commands().run(id));

    const QString dir = QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/t-240-rescan");
    QDir(dir).removeRecursively();
    REQUIRE(QDir().mkpath(dir + QStringLiteral("/音樂")));
    REQUIRE(core::migrateDatabase(dir + QStringLiteral("/library.db")).hasValue());
    f.services.databasePath = dir + QStringLiteral("/library.db");
    REQUIRE(f.library.addFolder(QDir::toNativeSeparators(dir + QStringLiteral("/音樂"))));
    // 掃描中不能再按一次
    CHECK_FALSE(f.commands().isEnabled(id));
    CHECK(f.commands().value(id) == QStringLiteral("正在掃描"));
    REQUIRE(QTest::qWaitFor([&] { return !f.library.scanning(); }, 30000));
    CHECK(f.commands().value(id).isEmpty());
    CHECK(f.commands().run(id));
    CHECK(f.library.scanning());
    REQUIRE(QTest::qWaitFor([&] { return !f.library.scanning(); }, 30000));
    f.library.waitForCounts();
}
