// 低干擾播放的控制器（US-32）：總開關與各項設定（AC-32-5）、什麼時候暫緩與恢復（AC-32-3，用假時鐘
// 跑真的 PlaybackActivity）、實際狀態的文字（AC-32-6）、暫緩的掃描經 Library 給畫面。
#include "shell/library_controller.h"
#include "shell/low_interference_controller.h"
#include "shell/signal_status_controller.h"

#include "core/platform/fake_power_api.h"
#include "fake_playback_service.h"
#include "fake_timers.h"
#include "library/library_manager.h"
#include "library/library_query_impl.h"
#include "library/migrator.h"
#include "platform/playback_system_guard.h"
#include "playback/playback_activity.h"
#include "settings/low_interference_settings.h"

#include <auralis/job_runner.h>

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <vector>

using namespace std::chrono_literals;
using namespace auralis;
using auralis::core::LowInterferenceSettings;
using auralis::core::PlaybackActivity;
using auralis::core::PlaybackSystemGuard;
using auralis::test::FakePlaybackService;
using auralis::test::FakePowerApi;
using auralis::test::FakeSystem;
using auralis::test::FakeTimers;
using auralis::test::runWithFakeTimers;
using auralis::ui::LowInterferenceController;
using auralis::ui::SignalStatusController;
using Item = LowInterferenceSettings::Item;

namespace {

/// 和主程式相同的接線：設定、兩個播放活動、系統層（假的系統呼叫）、快照。
struct Rig {
    Rig() {
        playback.reset(3, 0);
        guard.follow(settings, systemActivity);
        controller.attach({.settings = &settings,
                           .playback = &playback,
                           .signalStatus = &signalStatus,
                           .guard = &guard,
                           .system = &systemActivity,
                           .background = &background});
    }

    /// 「現在的狀態」第 row 列的值。
    QString value(int row) const {
        return controller.statusRows().at(row).toMap().value(QStringLiteral("value")).toString();
    }
    QStringList values() const {
        QStringList list;
        for (const QVariant& row : controller.statusRows()) {
            list.append(row.toMap().value(QStringLiteral("value")).toString());
        }
        return list;
    }
    QString tone(int row) const {
        return controller.statusRows().at(row).toMap().value(QStringLiteral("tone")).toString();
    }

    QTemporaryDir dir{QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/low-interf-XXXXXX")};
    QString path = dir.filePath(QStringLiteral("settings.ini"));
    JobRunner runner;
    FakePlaybackService playback;
    LowInterferenceSettings settings{path};
    PlaybackActivity systemActivity{playback, PlaybackSystemGuard::kReleaseDelay};
    PlaybackActivity background{playback, LowInterferenceController::kReleaseDelay};
    FakeSystem system;
    PlaybackSystemGuard guard{std::make_unique<FakePowerApi>(system)};
    SignalStatusController signalStatus{playback};
    LowInterferenceController controller{runner};
};

/// 「現在的狀態」的列（只列測試單獨看的）。
constexpr int kSleepRow = 4;
constexpr int kPriorityRow = 5;
constexpr int kDecodeAheadRow = 6;
constexpr int kDeviceBufferRow = 7;

} // namespace

// 第五項「記憶體播放」在 test_memory_playback_settings.cpp
TEST_CASE("AC-32-5：總開關開啟時暫緩與系統層四項都生效，關掉回到各項原本的設定，寫檔後重讀相同") {
    Rig rig;
    CHECK_FALSE(rig.controller.mode());
    CHECK_FALSE(rig.controller.deferBackground());
    CHECK(rig.controller.powerThrottlingOff());
    CHECK(rig.controller.preventSleep());
    CHECK_FALSE(rig.controller.raisePriority());
    rig.controller.setPreventSleep(false);

    rig.playback.play();
    CHECK(rig.controller.frameRateLimit() == 0);
    CHECK(rig.system.throttlingOff);
    CHECK_FALSE(rig.system.sleepPrevented);
    CHECK(rig.system.priority == NORMAL_PRIORITY_CLASS);

    // 播放中打開：四項立刻套用，各項自己的設定與緩衝大小不變（所以不重開裝置）
    QSignalSpy changed(&rig.controller, &LowInterferenceController::settingsChanged);
    rig.controller.setMode(true);
    CHECK(changed.size() == 1);
    CHECK(rig.controller.frameRateLimit() == 30);
    CHECK(rig.system.throttlingOff);
    CHECK(rig.system.sleepPrevented);
    CHECK(rig.system.priority == ABOVE_NORMAL_PRIORITY_CLASS);
    CHECK_FALSE(rig.controller.deferBackground());
    CHECK_FALSE(rig.controller.preventSleep());
    CHECK_FALSE(rig.controller.raisePriority());
    CHECK(rig.controller.decodeAheadMs() == 500);
    CHECK(rig.controller.deviceBufferMs() == 0);
    rig.controller.setDecodeAheadMs(2000);
    rig.controller.setDeviceBufferMs(50);
    {
        const LowInterferenceSettings reread(rig.path);
        CHECK(reread.mode());
        CHECK_FALSE(reread.setting(Item::PreventSleep));
        CHECK(reread.decodeAheadMs() == 2000);
        CHECK(reread.deviceBufferMs() == 50);
    }

    rig.controller.setMode(false);
    CHECK(rig.controller.frameRateLimit() == 0);
    CHECK(rig.system.throttlingOff);
    CHECK_FALSE(rig.system.sleepPrevented);
    CHECK(rig.system.priority == NORMAL_PRIORITY_CLASS);
    CHECK_FALSE(LowInterferenceSettings(rig.path).mode());
}

TEST_CASE("AC-32-5：指令面板的「低干擾模式」顯示目前的值，執行就切換") {
    Rig rig;
    const UiCommand command = rig.controller.modeCommand();
    CHECK(command.title == QStringLiteral("低干擾模式"));
    CHECK(command.value() == QStringLiteral("關閉"));
    command.run();
    CHECK(rig.settings.mode());
    CHECK(command.value() == QStringLiteral("開啟"));
    command.run();
    CHECK_FALSE(rig.settings.mode());
}

TEST_CASE("AC-32-3：離開播放 9 秒還在暫緩，10 秒恢復；期間又播放就重新計") {
    struct Step {
        const char* what;
        bool deferring;
        int frameRate;
    };
    std::vector<Step> steps;
    runWithFakeTimers([&steps](FakeTimers& timers) {
        Rig rig;
        const auto note = [&](const char* what) {
            steps.push_back({what, rig.controller.deferring(), rig.controller.frameRateLimit()});
        };
        rig.controller.setDeferBackground(true);
        note("停止");
        rig.playback.play();
        note("開始播放");
        rig.playback.pause();
        timers.advance(9s);
        note("暫停 9 秒");
        rig.playback.play();
        rig.playback.pause();
        timers.advance(9s);
        note("又播放，再暫停 9 秒");
        timers.advance(1s);
        note("暫停 10 秒");
        rig.playback.play();
        note("繼續播放");
        rig.playback.stop();
        timers.advance(9999ms);
        note("停止 9.999 秒");
        timers.advance(1ms);
        note("停止 10 秒");
        // 播放中途改設定立刻生效，不等 10 秒
        rig.playback.play();
        rig.controller.setDeferBackground(false);
        note("播放中關閉");
        rig.controller.setDeferBackground(true);
        note("播放中開啟");
    });
    const std::vector<bool> expected{false, true, true,  true,  false,
                                     true,  true, false, false, true};
    REQUIRE(steps.size() == expected.size());
    for (std::size_t i = 0; i < steps.size(); ++i) {
        INFO(steps[i].what);
        CHECK(steps[i].deferring == expected[i]);
        CHECK(steps[i].frameRate == (expected[i] ? 30 : 0));
    }
}

TEST_CASE("AC-32-3：狀態列播放中與暫停後的文字，恢復後消失") {
    QStringList texts;
    runWithFakeTimers([&texts](FakeTimers& timers) {
        Rig rig;
        rig.controller.setDeferBackground(true);
        rig.playback.play();
        texts << rig.controller.deferredText();
        for (const char* name : {"一", "二"}) {
            rig.runner.submit(
                QString::fromUtf8(name), [](JobContext&) {},
                JobRunner::JobClass::DeferWhilePlaying);
        }
        texts << rig.controller.deferredText();
        rig.playback.pause();
        timers.advance(9s);
        texts << rig.controller.deferredText();
        timers.advance(1s);
        texts << rig.controller.deferredText();
    });
    CHECK(texts == QStringList{QString(), QStringLiteral("播放中，已暫緩 2 項背景工作"),
                               QStringLiteral("已暫緩 2 項背景工作"), QString()});
}

TEST_CASE("AC-32-6：「現在的狀態」各列依實際狀態寫，停止時緩衝寫「—」") {
    Rig rig;
    const QString off = QStringLiteral("關");
    const QString later = QStringLiteral("播放時生效");
    const QString on = QStringLiteral("開");
    const QString none = QStringLiteral("—");
    CHECK(rig.values() == QStringList{off, off, off, later, later, off, none, none});
    CHECK(rig.controller.activeText().isEmpty());
    CHECK(rig.controller.bufferText() == QStringLiteral("緩衝 —"));
    CHECK(rig.controller.deviceBufferText() == QStringLiteral("裝置 —"));
    CHECK(rig.controller.underrunsText() == QStringLiteral("欠載 —"));

    rig.signalStatus.addViewer();
    rig.playback.setBuffers(682.7, 10, false);
    rig.playback.snapshotValue.underruns = 0;
    rig.playback.play();
    REQUIRE(QTest::qWaitFor([&] { return rig.value(kDecodeAheadRow) != none; }, 5000));
    CHECK(rig.values() == QStringList{off, off, off, on, on, off, QStringLiteral("實際 683 毫秒"),
                                      QStringLiteral("實際 10 毫秒")});
    CHECK(rig.controller.activeText() == QStringLiteral("生效中：退出省電節流、防止睡眠"));
    CHECK(rig.controller.bufferText() == QStringLiteral("緩衝 683 毫秒"));
    CHECK(rig.controller.deviceBufferText() == QStringLiteral("裝置 10 毫秒"));
    CHECK(rig.controller.underrunsText() == QStringLiteral("欠載 0 次"));
    CHECK_FALSE(rig.controller.hasUnderruns());

    // 使用者自己調高優先權：沒有要這裡調高，不算低干擾造成的
    rig.system.priority = HIGH_PRIORITY_CLASS;
    rig.playback.snapshotValue.underruns = 2;
    REQUIRE(QTest::qWaitFor([&] { return rig.controller.hasUnderruns(); }, 5000));
    CHECK(rig.controller.underrunsText() == QStringLiteral("欠載 2 次"));
    CHECK(rig.value(kPriorityRow) == off);
    rig.system.priority = NORMAL_PRIORITY_CLASS;

    // 總開關打開、優先權套用失敗；有被暫緩的工作時寫項數
    rig.system.failPriority = true;
    rig.controller.setMode(true);
    rig.runner.submit(
        QStringLiteral("一"), [](JobContext&) {}, JobRunner::JobClass::DeferWhilePlaying);
    CHECK(rig.values().first(6) == QStringList{on, later, QStringLiteral("開，已暫緩 1 項"), on, on,
                                               QStringLiteral("沒有生效")});
    CHECK(rig.tone(kPriorityRow) == QStringLiteral("ink"));
    CHECK(rig.tone(kSleepRow) == QStringLiteral("muted"));
    CHECK(rig.controller.activeText() ==
          QStringLiteral("生效中：暫緩背景工作、退出省電節流、防止睡眠"));

    // 裝置不接受設定的緩衝；不到 10 毫秒寫一位小數
    rig.controller.setDeviceBufferMs(100);
    rig.playback.setBuffers(1000, 2.67, true);
    REQUIRE(QTest::qWaitFor([&] { return !rig.controller.fallbackText().isEmpty(); }, 5000));
    CHECK(rig.controller.fallbackText() ==
          QStringLiteral("裝置不接受 100 毫秒的緩衝，改用裝置預設"));
    CHECK(rig.value(kDeviceBufferRow) ==
          QStringLiteral("裝置不接受，改用裝置預設（實際 2.7 毫秒）"));
    CHECK(rig.tone(kDeviceBufferRow) == QStringLiteral("ink"));

    rig.playback.stop();
    CHECK(rig.values() == QStringList{on, later, later, later, later, later, none, none});
    CHECK(rig.controller.activeText().isEmpty());
    CHECK(rig.controller.fallbackText().isEmpty());
    CHECK_FALSE(rig.controller.hasUnderruns());
    rig.signalStatus.removeViewer();
}

TEST_CASE("AC-32-6：暫停後已經還原的項目寫「播放時生效」，一項都沒有時寫「生效中：無」") {
    QStringList values;
    QString active;
    runWithFakeTimers([&](FakeTimers& timers) {
        Rig rig;
        rig.signalStatus.addViewer();
        rig.controller.setMode(true);
        rig.playback.play();
        rig.playback.pause();
        // 系統層的狀態沒有訊號：快照的內容變了才會重讀，這裡照真的播放服務由來源函式填
        timers.advance(10s);
        rig.controller.fillStatus(rig.playback.snapshotValue.lowInterference);
        timers.advance(250ms);
        values = rig.values();
        active = rig.controller.activeText();
        rig.signalStatus.removeViewer();
    });
    const QString later = QStringLiteral("播放時生效");
    REQUIRE(values.size() == 8);
    CHECK(values.first(6) == QStringList{QStringLiteral("開"), later, later, later, later, later});
    CHECK(active == QStringLiteral("生效中：無"));
}

TEST_CASE("AC-32-6：填快照的來源給出各項實際狀態；沒有跟著播放套用時是不知道") {
    Rig rig;
    rig.controller.setMode(true);
    rig.playback.play();
    LowInterferenceStatus status;
    rig.controller.fillStatus(status);
    using State = LowInterferenceStatus::Item;
    CHECK(status.deferBackground == State::On);
    CHECK(status.deferredJobs == 0);
    CHECK(status.powerThrottlingOff == State::On);
    CHECK(status.sleepPrevented == State::On);
    CHECK(status.priorityRaised == State::On);
    CHECK(status.memoryPlayback == State::Unknown);

    // 自我檢查與截圖：只給設定，不暫緩、不套用
    LowInterferenceController alone(rig.runner);
    alone.attach({.settings = &rig.settings, .playback = &rig.playback});
    CHECK_FALSE(alone.deferring());
    LowInterferenceStatus unknown;
    alone.fillStatus(unknown);
    CHECK(unknown == LowInterferenceStatus{});
    CHECK(alone.mode());
}

TEST_CASE("AC-32-3：暫緩的掃描經 Library 告訴畫面，恢復後照常顯示") {
    const QString dir = QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/t-224-scan");
    QDir(dir).removeRecursively();
    REQUIRE(QDir().mkpath(dir + QStringLiteral("/音樂")));
    const QString database = dir + QStringLiteral("/library.db");
    REQUIRE(core::migrateDatabase(database).hasValue());
    JobRunner jobs;
    core::LibraryQueryImpl query{database};
    core::LibraryManager manager{jobs, query, database};
    ui::LibraryController library{manager, query, nullptr, nullptr};
    REQUIRE(library.addFolder(QDir::toNativeSeparators(dir + QStringLiteral("/音樂"))));
    REQUIRE(QTest::qWaitFor([&] { return !library.scanning(); }, 30000));

    QSignalSpy changed(&library, &ui::LibraryController::scanDeferredChanged);
    jobs.setDeferring(true);
    manager.rescan({}, core::LibraryManager::ScanTrigger::Automatic);
    CHECK(library.scanning());
    CHECK(library.scanDeferred());
    CHECK(changed.size() >= 1);
    jobs.setDeferring(false);
    CHECK(QTest::qWaitFor([&] { return !library.scanDeferred(); }, 5000));
    CHECK(QTest::qWaitFor([&] { return !library.scanning(); }, 30000));
}
