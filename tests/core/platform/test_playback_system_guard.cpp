// 播放時的系統層設定（AC-32-4）：套用、還原、失敗、解構。多數用假的系統呼叫；最後一項用真的
// Windows API 讀回優先權與節流（作用在測試行程本身，結束時還原）。
#include "fake_power_api.h"

#include "platform/playback_system_guard.h"
#include "playback/playback_activity.h"
#include "settings/low_interference_settings.h"

#include "test_qt_app.h"
#include "ui/fake_playback_service.h"

#include <catch2/catch_test_macros.hpp>

#include <QTemporaryDir>
#include <QTest>

using namespace std::chrono_literals;
using auralis::core::LowInterferenceSettings;
using auralis::core::PlaybackActivity;
using auralis::core::PlaybackSystemGuard;
using auralis::test::ensureQtApp;
using auralis::test::FakePlaybackService;
using auralis::test::FakePowerApi;
using auralis::test::FakeSystem;
using Item = LowInterferenceSettings::Item;

namespace {

constexpr PlaybackSystemGuard::Items kAll{true, true, true};

/// 設定、播放活動與系統層接在一起，和主程式相同；只有還原的等待時間由測試決定。
struct Rig {
    explicit Rig(std::chrono::milliseconds releaseDelay) : activity(playback, releaseDelay) {
        REQUIRE(dir.isValid());
        playback.reset(3, 0);
        guard.follow(settings, activity);
    }

    int app = (ensureQtApp("auralis_core_tests"), 0);
    QTemporaryDir dir{QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/system-guard-XXXXXX")};
    FakePlaybackService playback;
    LowInterferenceSettings settings{dir.filePath(QStringLiteral("settings.ini"))};
    PlaybackActivity activity;
    FakeSystem system;
    PlaybackSystemGuard guard{std::make_unique<FakePowerApi>(system)};
};

} // namespace

TEST_CASE("AC-32-4：播放時照設定套用，離開播放後還原") {
    // 驗收條件是 10 秒內還原；計時器可以晚 5%，所以要留餘裕
    STATIC_CHECK(PlaybackSystemGuard::kReleaseDelay == 5s);
    Rig rig(50ms);
    CHECK(rig.system.calls.isEmpty());

    for (int round = 0; round < 2; ++round) {
        INFO("第 " << round << " 次播放");
        rig.system.calls.clear();
        rig.playback.play();
        // 前兩項預設開啟，優先權預設關閉
        CHECK(rig.system.calls ==
              QStringList{QStringLiteral("throttling 1"), QStringLiteral("sleep 1")});
        auto status = rig.guard.status();
        CHECK(status.powerThrottlingOff.active);
        CHECK(status.preventSleep.active);
        CHECK_FALSE(status.raisePriority.active);

        rig.playback.pause();
        CHECK_FALSE(rig.system.pristine());
        REQUIRE(QTest::qWaitFor([&] { return rig.system.pristine(); }, 10000));
        CHECK(rig.system.calls.size() == 4);
        status = rig.guard.status();
        CHECK_FALSE(status.powerThrottlingOff.active);
        CHECK_FALSE(status.preventSleep.active);
    }
}

TEST_CASE("AC-32-4：暫停不到指定時間又播，不還原也不重新套用") {
    Rig rig(50ms);
    rig.playback.play();
    const QStringList before = rig.system.calls;
    rig.playback.pause();
    rig.playback.play();
    QTest::qWait(200);
    CHECK(rig.system.calls == before);
    CHECK(rig.guard.status().preventSleep.active);
}

TEST_CASE("AC-32-4：播放中改設定立刻套用或還原，只動改到的那一項") {
    Rig rig(5s);
    rig.settings.setSetting(Item::RaisePriority, true);
    CHECK(rig.system.calls.isEmpty()); // 沒在播，只記下設定
    rig.settings.setSetting(Item::RaisePriority, false);
    rig.playback.play();

    rig.system.calls.clear();
    rig.settings.setSetting(Item::RaisePriority, true);
    CHECK(rig.system.calls == QStringList{QStringLiteral("priority 0x8000")});
    rig.system.calls.clear();
    rig.settings.setSetting(Item::RaisePriority, false);
    CHECK(rig.system.calls == QStringList{QStringLiteral("priority 0x20")});
    rig.system.calls.clear();
    rig.settings.setSetting(Item::PreventSleep, false);
    CHECK(rig.system.calls == QStringList{QStringLiteral("sleep 0")});

    // 總開關（AC-32-5）：沒開的兩項跟著生效，關掉後回到各項的設定
    rig.system.calls.clear();
    rig.settings.setMode(true);
    CHECK(rig.system.calls ==
          QStringList{QStringLiteral("sleep 1"), QStringLiteral("priority 0x8000")});
    rig.system.calls.clear();
    rig.settings.setMode(false);
    CHECK(rig.system.calls ==
          QStringList{QStringLiteral("sleep 0"), QStringLiteral("priority 0x20")});
    // 和系統層無關的設定不動它
    rig.system.calls.clear();
    rig.settings.setDecodeAheadMs(1000);
    CHECK(rig.system.calls.isEmpty());
}

TEST_CASE("AC-32-4：某一項失敗時其他兩項照常，播放中不重試，下一次開始播放再試") {
    ensureQtApp("auralis_core_tests");
    for (int failed = 0; failed < 3; ++failed) {
        INFO("失敗的是第 " << failed << " 項");
        FakeSystem system;
        system.failThrottling = failed == 0;
        system.failSleep = failed == 1;
        system.failPriority = failed == 2;
        PlaybackSystemGuard guard(std::make_unique<FakePowerApi>(system));
        guard.setItems(kAll);
        guard.setActive(true);

        const auto check = [&](bool allWork) {
            const auto status = guard.status();
            const PlaybackSystemGuard::ItemStatus items[] = {
                status.powerThrottlingOff, status.preventSleep, status.raisePriority};
            for (int i = 0; i < 3; ++i) {
                INFO("第 " << i << " 項");
                const bool works = allWork || i != failed;
                CHECK(items[i].active == works);
                // 失敗的原因有呼叫名稱與錯誤碼
                CHECK(items[i].error.contains(QStringLiteral("0x80070005")) == !works);
            }
        };
        check(false);
        CHECK(system.calls.size() == 3);
        guard.setItems(kAll);
        guard.setActive(true);
        CHECK(system.calls.size() == 3);

        // 沒套用成功的不用還原
        guard.setActive(false);
        CHECK(system.pristine());
        CHECK(system.calls.size() == 5);

        system.failThrottling = system.failSleep = system.failPriority = false;
        guard.setActive(true);
        check(true);
    }
}

TEST_CASE("AC-32-4：解構時立刻還原；沒有套用過時不呼叫系統") {
    ensureQtApp("auralis_core_tests");
    FakeSystem system;
    {
        PlaybackSystemGuard guard(std::make_unique<FakePowerApi>(system));
        guard.setItems(kAll);
        guard.setActive(true);
        CHECK(system.priority == ABOVE_NORMAL_PRIORITY_CLASS);
        CHECK(system.sleepPrevented);
        CHECK(system.throttlingOff);
    }
    CHECK(system.pristine());

    system.calls.clear();
    { PlaybackSystemGuard idle(std::make_unique<FakePowerApi>(system)); }
    CHECK(system.calls.isEmpty());
}

TEST_CASE("AC-32-4：還原失敗時之後再還原，優先權仍回到最初的值") {
    ensureQtApp("auralis_core_tests");
    FakeSystem system;
    system.priority = BELOW_NORMAL_PRIORITY_CLASS;
    {
        PlaybackSystemGuard guard(std::make_unique<FakePowerApi>(system));
        guard.setItems({false, false, true});
        guard.setActive(true);
        system.failPriority = true;
        guard.setActive(false);
        CHECK(system.priority == ABOVE_NORMAL_PRIORITY_CLASS);
        CHECK_FALSE(guard.status().raisePriority.error.isEmpty());
        // 再播一次：已經是提高的，不能把它當成原值記下
        guard.setActive(true);
        system.failPriority = false;
        guard.setActive(false);
        CHECK(system.priority == BELOW_NORMAL_PRIORITY_CLASS);

        guard.setActive(true);
        system.failPriority = true;
        guard.setActive(false);
        system.failPriority = false;
    }
    CHECK(system.priority == BELOW_NORMAL_PRIORITY_CLASS);
}

TEST_CASE("AC-32-4：使用者自己調高的優先權不動，狀態算開") {
    ensureQtApp("auralis_core_tests");
    for (const quint32 own : {ABOVE_NORMAL_PRIORITY_CLASS, HIGH_PRIORITY_CLASS}) {
        FakeSystem system;
        system.priority = own;
        PlaybackSystemGuard guard(std::make_unique<FakePowerApi>(system));
        guard.setItems({false, false, true});
        guard.setActive(true);
        CHECK(guard.status().raisePriority.active);
        guard.setActive(false);
        CHECK(system.calls.isEmpty());
        CHECK(system.priority == own);
    }
}

TEST_CASE("AC-32-4：自我檢查當場試三項再還原；正在生效的不動它") {
    ensureQtApp("auralis_core_tests");
    FakeSystem system;
    system.failSleep = true;
    system.ignoreThrottling = true;
    PlaybackSystemGuard guard(std::make_unique<FakePowerApi>(system));
    auto probe = guard.probe();
    CHECK_FALSE(probe.powerThrottlingOff.works); // 呼叫成功但讀回沒有生效
    CHECK_FALSE(probe.powerThrottlingOff.error.isEmpty());
    CHECK_FALSE(probe.preventSleep.works);
    CHECK(probe.preventSleep.error.contains(QStringLiteral("0x80070005")));
    CHECK(probe.raisePriority.works);
    CHECK(probe.raisePriority.error.isEmpty());
    CHECK(system.pristine());

    system.failSleep = system.ignoreThrottling = false;
    guard.setItems(kAll);
    guard.setActive(true);
    system.calls.clear();
    probe = guard.probe();
    CHECK(probe.powerThrottlingOff.works);
    CHECK(probe.preventSleep.works);
    CHECK(probe.raisePriority.works);
    CHECK(system.calls.isEmpty());
    CHECK(guard.status().preventSleep.active);
}

namespace {

PROCESS_POWER_THROTTLING_STATE processThrottling() {
    PROCESS_POWER_THROTTLING_STATE state{};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    REQUIRE(
        GetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state)));
    return state;
}

/// 測試結束時把測試行程的優先權設回來。
struct PriorityKeeper {
    DWORD original = GetPriorityClass(GetCurrentProcess());
    ~PriorityKeeper() { SetPriorityClass(GetCurrentProcess(), original); }
};

} // namespace

TEST_CASE("AC-32-4：真的 Windows API 讀得回優先權與節流，還原後等於原值") {
    ensureQtApp("auralis_core_tests");
    const PriorityKeeper keeper;
    // 用「低於標準」當原值：還原時設成固定的「標準」會被抓到
    REQUIRE(SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS));
    const auto before = processThrottling();

    PlaybackSystemGuard guard(auralis::core::createSystemPowerApi());
    guard.setItems(kAll);
    guard.setActive(true);
    CHECK(GetPriorityClass(GetCurrentProcess()) == ABOVE_NORMAL_PRIORITY_CLASS);
    const auto during = processThrottling();
    CHECK((during.ControlMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0);
    CHECK((during.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) == 0);
    auto status = guard.status();
    for (const auto& item :
         {status.powerThrottlingOff, status.preventSleep, status.raisePriority}) {
        INFO(item.error.toStdString());
        CHECK(item.active);
        CHECK(item.error.isEmpty());
    }

    guard.setActive(false);
    CHECK(GetPriorityClass(GetCurrentProcess()) == BELOW_NORMAL_PRIORITY_CLASS);
    const auto after = processThrottling();
    CHECK(after.ControlMask == before.ControlMask);
    CHECK(after.StateMask == before.StateMask);
    status = guard.status();
    for (const auto& item :
         {status.powerThrottlingOff, status.preventSleep, status.raisePriority}) {
        INFO(item.error.toStdString());
        CHECK_FALSE(item.active);
        CHECK(item.error.isEmpty());
    }
    const auto probe = guard.probe();
    CHECK(probe.powerThrottlingOff.works);
    CHECK(probe.preventSleep.works);
    CHECK(probe.raisePriority.works);
    CHECK(GetPriorityClass(GetCurrentProcess()) == BELOW_NORMAL_PRIORITY_CLASS);
}
