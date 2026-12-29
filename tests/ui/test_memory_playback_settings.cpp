// 記憶體播放的設定與狀態文字（US-32）：設定有沒有交給播放服務（AC-32-1，含真的播放服務）、
// 和總開關的關係（AC-32-5）、四種狀態與六種原因的文字（AC-32-6）。
#include "../core/playback/memory_fixture.h"

#include "fake_playback_service.h"
#include "settings/low_interference_settings.h"
#include "shell/low_interference_controller.h"
#include "shell/signal_status_controller.h"

#include <auralis/job_runner.h>

#include <catch2/generators/catch_generators.hpp>

#include <QTemporaryDir>

#include <utility>
#include <vector>

using auralis::JobRunner;
using auralis::core::LowInterferenceSettings;
using auralis::test::FakePlaybackService;
using auralis::ui::LowInterferenceController;
using auralis::ui::SignalStatusController;
using Setting = LowInterferenceSettings::Item;

namespace {

using Calls = std::vector<std::pair<bool, qint64>>;

/// 設定、快照與控制器接上一個播放服務；交給播放服務的值記在 calls。
struct MemorySettingsRig {
    explicit MemorySettingsRig(PlaybackService& service) : signalStatus(service) {}

    void attach(PlaybackService& service) {
        controller.attach({.settings = &settings,
                           .playback = &service,
                           .signalStatus = &signalStatus,
                           .setMemoryPlayback = [this](bool on, qint64 limitBytes) {
                               calls.emplace_back(on, limitBytes);
                               if (forward) {
                                   forward(on, limitBytes);
                               }
                           }});
    }
    /// 馬上重讀快照（平常每 0.25 秒一次）。
    void refresh() {
        signalStatus.addViewer();
        signalStatus.removeViewer();
    }
    /// 「現在的狀態」的記憶體播放那一列。
    QVariantMap row() const { return controller.statusRows().at(1).toMap(); }
    QString value() const { return row().value(QStringLiteral("value")).toString(); }

    QTemporaryDir dir{QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/memory-set-XXXXXX")};
    QString path = dir.filePath(QStringLiteral("settings.ini"));
    JobRunner runner;
    LowInterferenceSettings settings{path};
    std::function<void(bool, qint64)> forward;
    Calls calls;
    SignalStatusController signalStatus;
    LowInterferenceController controller{runner};
};

struct FakeRig {
    FakeRig() {
        playback.reset(3, 0);
        rig.attach(playback);
    }
    void show(Item actual, MemoryFallback reason) {
        playback.snapshotValue.state = playback.state() == PlaybackService::State::Stopped
                                           ? PlaybackSnapshot::State::Stopped
                                           : PlaybackSnapshot::State::Playing;
        playback.snapshotValue.lowInterference.memoryPlayback = actual;
        playback.snapshotValue.lowInterference.memoryFallback = reason;
        rig.refresh();
    }

    FakePlaybackService playback;
    MemorySettingsRig rig{playback};
};

} // namespace

TEST_CASE("AC-32-1：記憶體播放的設定在接上時與改變時交給播放服務，其他設定改變時不重送") {
    FakeRig f;
    CHECK(f.rig.calls == Calls{{false, 2 * kGiB}});
    CHECK_FALSE(f.rig.controller.memoryPlayback());
    CHECK(f.rig.controller.memoryPlaybackLimitMiB() == 2048);
    f.playback.play();
    f.rig.calls.clear();

    f.rig.controller.setMemoryPlayback(true);
    CHECK(f.rig.calls == Calls{{true, 2 * kGiB}});
    // 位元組數超過 32 位元
    f.rig.controller.setMemoryPlaybackLimitMiB(8192);
    CHECK(f.rig.calls.back() == std::pair{true, 8 * kGiB});
    f.rig.controller.setMemoryPlaybackLimitMiB(512);
    CHECK(f.rig.calls.back() == std::pair{true, 512 * kMiB});
    f.rig.controller.setMemoryPlaybackLimitMiB(700); // 不合法的值
    f.rig.controller.setDecodeAheadMs(1000);
    f.rig.controller.setRaisePriority(true);
    CHECK(f.rig.calls.size() == 3);
    f.rig.controller.setMemoryPlayback(false);
    CHECK(f.rig.calls.back() == std::pair{false, 512 * kMiB});
    CHECK(f.rig.calls.size() == 4);
}

TEST_CASE("AC-32-1：啟動時照存檔的設定送出；沒有接的時候（截圖、自我檢查）改設定不做事") {
    FakePlaybackService playback;
    MemorySettingsRig rig(playback);
    rig.settings.setSetting(Setting::MemoryPlayback, true);
    rig.settings.setMemoryPlaybackLimitMiB(4096);
    rig.attach(playback);
    CHECK(rig.calls == Calls{{true, 4 * kGiB}});

    LowInterferenceController alone(rig.runner);
    alone.attach({.settings = &rig.settings, .playback = &playback});
    alone.setMemoryPlayback(false);
    CHECK_FALSE(rig.settings.setting(Setting::MemoryPlayback));
    CHECK(rig.calls.size() == 2); // 只有接上的那一個送
}

TEST_CASE("AC-32-5：總開關打開記憶體播放，自己的設定與上限不變，關掉回到原設定，重讀相同") {
    const bool own = GENERATE(false, true);
    CAPTURE(own);
    FakeRig f;
    f.rig.controller.setMemoryPlayback(own);
    f.rig.controller.setMemoryPlaybackLimitMiB(1024);
    f.rig.controller.setMode(true);
    CHECK(f.rig.calls.back() == std::pair{true, kGiB});
    CHECK(f.rig.controller.memoryPlayback() == own);
    {
        const LowInterferenceSettings reread(f.rig.path);
        CHECK(reread.mode());
        CHECK(reread.setting(Setting::MemoryPlayback) == own);
        CHECK(reread.memoryPlaybackLimitMiB() == 1024);
    }
    f.rig.controller.setMode(false);
    CHECK(f.rig.calls.back() == std::pair{own, kGiB});
    CHECK(LowInterferenceSettings(f.rig.path).setting(Setting::MemoryPlayback) == own);
}

TEST_CASE("AC-32-1：真的播放服務：播放中打開從下一次開檔生效，關掉後這首仍從記憶體播完") {
    MemoryFixture f(false);
    MemorySettingsRig rig(f.service);
    rig.forward = [&f](bool on, qint64 limitBytes) {
        f.service.setMemoryPlayback(on, limitBytes);
    };
    rig.attach(f.service);
    f.start({f.add("a")});
    rig.refresh();
    CHECK(rig.value() == QStringLiteral("關"));
    CHECK(rig.controller.memoryFallbackText().isEmpty());

    rig.controller.setMode(true);
    CHECK(f.fallback() == MemoryFallback::NextTrack);
    rig.refresh();
    CHECK(rig.value() == QStringLiteral("下一首生效"));
    CHECK(rig.controller.activeText() == QStringLiteral("生效中：無"));

    f.resumeAt(1);
    CHECK(f.memory() == Item::On);
    rig.refresh();
    CHECK(rig.value() == QStringLiteral("從記憶體播放"));
    CHECK(rig.controller.activeText() == QStringLiteral("生效中：記憶體播放"));
    CHECK(rig.controller.memoryFallbackText().isEmpty());

    rig.controller.setMode(false);
    rig.refresh();
    CHECK(rig.value() == QStringLiteral("從記憶體播放"));
}

TEST_CASE("AC-32-6：記憶體播放的狀態：不知道、關閉、生效中") {
    FakeRig f;
    CHECK(f.rig.row().value(QStringLiteral("name")).toString() == QStringLiteral("記憶體播放"));
    CHECK(f.rig.value() == QStringLiteral("關"));
    // 停止時不知道：設定開著就不能寫「關」，也不留上一首的原因
    f.rig.controller.setMemoryPlayback(true);
    CHECK(f.rig.value() == QStringLiteral("播放時生效"));
    f.playback.play();
    f.show(Item::Off, MemoryFallback::ReadFailed);
    f.playback.stop();
    CHECK(f.rig.value() == QStringLiteral("播放時生效"));
    CHECK(f.rig.controller.memoryFallbackText().isEmpty());

    f.playback.play();
    f.show(Item::On, MemoryFallback::None);
    CHECK(f.rig.value() == QStringLiteral("從記憶體播放"));
    CHECK(f.rig.controller.activeText() == QStringLiteral("生效中：記憶體播放"));
    CHECK(f.rig.controller.memoryFallbackText().isEmpty());

    f.rig.controller.setMemoryPlayback(false);
    f.show(Item::Off, MemoryFallback::None);
    CHECK(f.rig.value() == QStringLiteral("關"));
    CHECK(f.rig.controller.activeText() == QStringLiteral("生效中：無"));
    CHECK(f.rig.controller.memoryFallbackText().isEmpty());
}

TEST_CASE("AC-32-6：記憶體播放退回的六種原因，狀態列與輸出面板各有一句") {
    struct Case {
        MemoryFallback reason;
        const char* value;
        const char* panel;
    };
    const auto c = GENERATE(
        Case{MemoryFallback::TooLarge, "從檔案播放：檔案超過上限",
             "這首從檔案播放：檔案超過上限（2 GiB）"},
        Case{MemoryFallback::LowMemory, "從檔案播放：記憶體不足", "這首從檔案播放：記憶體不足"},
        Case{MemoryFallback::Unsupported, "從檔案播放：不支援這個格式",
             "這首從檔案播放：不支援這個格式"},
        Case{MemoryFallback::ReadFailed, "從檔案播放：讀進記憶體失敗",
             "這首從檔案播放：讀進記憶體失敗"},
        Case{MemoryFallback::NotReady, "從檔案播放：還沒讀完", "這首從檔案播放：還沒讀完"},
        Case{MemoryFallback::NextTrack, "下一首生效", "這首從檔案播放：下一首生效"});
    CAPTURE(c.value);
    FakeRig f;
    f.rig.controller.setMemoryPlayback(true);
    f.playback.play();
    f.show(Item::Off, c.reason);
    CHECK(f.rig.value() == QString::fromUtf8(c.value));
    CHECK(f.rig.row().value(QStringLiteral("tone")).toString() == QStringLiteral("muted"));
    CHECK(f.rig.controller.memoryFallbackText() == QString::fromUtf8(c.panel));
    CHECK(f.rig.controller.activeText() == QStringLiteral("生效中：無"));
}

TEST_CASE("AC-32-6：播放中改上限，正在播的那首仍寫當時的上限，換首後寫新的") {
    FakeRig f;
    f.rig.controller.setMemoryPlayback(true);
    f.rig.controller.setMemoryPlaybackLimitMiB(512);
    f.playback.play();
    f.show(Item::Off, MemoryFallback::TooLarge);
    const QString before = QStringLiteral("這首從檔案播放：檔案超過上限（512 MiB）");
    CHECK(f.rig.controller.memoryFallbackText() == before);
    f.rig.controller.setMemoryPlaybackLimitMiB(1024);
    CHECK(f.rig.controller.memoryFallbackText() == before);
    f.playback.next();
    f.playback.pause(); // 狀態改變時重組文字
    CHECK(f.rig.controller.memoryFallbackText() ==
          QStringLiteral("這首從檔案播放：檔案超過上限（1 GiB）"));
}

TEST_CASE("AC-32-6：暫停中改上限仍寫原本的，繼續（會重新開檔）、停止後重播與換曲都寫新的") {
    FakeRig f;
    const auto text = [](const char* limit) {
        return QStringLiteral("這首從檔案播放：檔案超過上限（%1）").arg(QLatin1String(limit));
    };
    f.rig.controller.setMemoryPlayback(true);
    f.rig.controller.setMemoryPlaybackLimitMiB(512);
    f.playback.play();
    f.show(Item::Off, MemoryFallback::TooLarge);
    REQUIRE(f.rig.controller.memoryFallbackText() == text("512 MiB"));

    f.playback.pause();
    f.rig.controller.setMemoryPlaybackLimitMiB(1024);
    CHECK(f.rig.controller.memoryFallbackText() == text("512 MiB"));
    // 播放服務在繼續時重新開檔，用當時的上限判斷
    f.playback.play();
    CHECK(f.rig.controller.memoryFallbackText() == text("1 GiB"));

    // 同一首停止後重播
    f.playback.stop();
    f.rig.controller.setMemoryPlaybackLimitMiB(2048);
    f.playback.play();
    CHECK(f.rig.controller.memoryFallbackText() == text("2 GiB"));

    // 暫停中改上限、換到下一首再繼續
    f.playback.pause();
    f.rig.controller.setMemoryPlaybackLimitMiB(4096);
    f.playback.next();
    f.playback.play();
    CHECK(f.rig.controller.memoryFallbackText() == text("4 GiB"));
}
