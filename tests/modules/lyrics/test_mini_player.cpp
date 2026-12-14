// 迷你播放器（S-19，T-165）的設定與位置：置頂預設開、讀寫 LYR/mini/topmost 與 LYR/mini/geometry，
// 重新建立（重新啟動）後讀回；位置不在任何螢幕內或第一次開時放主螢幕工作區右下角、離邊 margin
// （AC-24-3）。螢幕清單由測試給，不需要真的螢幕。
#include "mini_player_settings.h"

#include <auralis/module_settings.h>

#include <catch2/catch_test_macros.hpp>

#include <QHash>
#include <QPoint>
#include <QRect>
#include <QSize>

using namespace auralis;
using namespace auralis::mod::lyr;

namespace {

class MemorySettings final : public ModuleSettings {
public:
    QVariant value(const QString& key, const QVariant& fallback) const override {
        return m_values.value(key, fallback);
    }
    void setValue(const QString& key, const QVariant& value) override {
        m_values.insert(key, value);
    }
    bool contains(const QString& key) const override { return m_values.contains(key); }
    void remove(const QString& key) override { m_values.remove(key); }

    QHash<QString, QVariant> m_values;
};

const QSize kMini(400, 128);
// 主螢幕 1920×1080，工作區扣掉下方 48 的工作列；右邊接一個 2560×1440 的副螢幕
const QRect kPrimary(0, 0, 1920, 1080);
const QRect kPrimaryWork(0, 0, 1920, 1032);
const QRect kSecond(1920, 0, 2560, 1440);

} // namespace

TEST_CASE("AC-24-3：第一次開放在主螢幕工作區右下角、離邊 margin") {
    const QPoint pos = placeMiniPlayer(std::nullopt, {kPrimary, kSecond}, kPrimaryWork, kMini, 24);
    CHECK(pos == QPoint(1920 - 24 - 400, 1032 - 24 - 128));
}

TEST_CASE("AC-24-3：記住的位置在螢幕內時照用（含副螢幕）") {
    CHECK(placeMiniPlayer(QPoint(100, 200), {kPrimary, kSecond}, kPrimaryWork, kMini, 24) ==
          QPoint(100, 200));
    CHECK(placeMiniPlayer(QPoint(3000, 900), {kPrimary, kSecond}, kPrimaryWork, kMini, 24) ==
          QPoint(3000, 900));
}

TEST_CASE("AC-24-3：記住的位置不在任何螢幕內時回到主螢幕右下角") {
    const QPoint home(1920 - 24 - 400, 1032 - 24 - 128);
    // 副螢幕拔掉了：記在副螢幕上的位置
    CHECK(placeMiniPlayer(QPoint(3000, 900), {kPrimary}, kPrimaryWork, kMini, 24) == home);
    // 負座標、遠在螢幕外
    CHECK(placeMiniPlayer(QPoint(-5000, -5000), {kPrimary, kSecond}, kPrimaryWork, kMini, 24) ==
          home);
    // 左上角還在螢幕內，但視窗大半在外面（中心點在外）：也算不在螢幕內
    CHECK(placeMiniPlayer(QPoint(1900, 1060), {kPrimary}, kPrimaryWork, kMini, 24) == home);
}

TEST_CASE("AC-24-3：置頂預設開，改了寫進 LYR/mini/topmost，重新建立後讀回") {
    MemorySettings settings;
    {
        MiniPlayerSettings mini(&settings);
        CHECK(mini.topmost());
        int notified = 0;
        QObject::connect(&mini, &MiniPlayerSettings::topmostChanged, [&notified] { ++notified; });
        mini.setTopmost(false);
        CHECK_FALSE(mini.topmost());
        CHECK(notified == 1);
        mini.setTopmost(false); // 同值不通知
        CHECK(notified == 1);
        CHECK(settings.value(QStringLiteral("mini/topmost"), true).toBool() == false);
    }
    MiniPlayerSettings again(&settings);
    CHECK_FALSE(again.topmost());
    // INI 讀回來是字串
    settings.setValue(QStringLiteral("mini/topmost"), QStringLiteral("true"));
    CHECK(MiniPlayerSettings(&settings).topmost());
}

TEST_CASE("AC-24-3：位置寫進 LYR/mini/geometry（左上角），重新建立後讀回") {
    MemorySettings settings;
    {
        MiniPlayerSettings mini(&settings);
        CHECK_FALSE(mini.savedPosition().has_value());
        mini.savePosition(1234, 567);
    }
    CHECK(settings.value(QStringLiteral("mini/geometry"), {}).toPoint() == QPoint(1234, 567));
    MiniPlayerSettings again(&settings);
    REQUIRE(again.savedPosition().has_value());
    CHECK(*again.savedPosition() == QPoint(1234, 567));
    // 寫壞的值當成沒記過
    settings.setValue(QStringLiteral("mini/geometry"), QStringLiteral("壞掉"));
    CHECK_FALSE(MiniPlayerSettings(&settings).savedPosition().has_value());
}

TEST_CASE("AC-24-3：沒有設定（nullptr）時置頂開、沒有記住的位置，寫入不做事") {
    MiniPlayerSettings mini(nullptr);
    CHECK(mini.topmost());
    mini.setTopmost(false);
    CHECK_FALSE(mini.topmost());
    mini.savePosition(1, 2);
    CHECK_FALSE(mini.savedPosition().has_value());
}
