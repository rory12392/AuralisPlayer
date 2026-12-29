#pragma once

// Qt Quick Test 的探針：低干擾播放（tst_settings_playback）。設定是真的（各測試檔自己的 ini），
// 系統層用假的系統呼叫；離開播放後 kReleaseMs 就恢復，不用等 10 秒（10 秒由 C++ 測試用假時鐘驗）。
#include "core/platform/fake_power_api.h"
#include "fake_playback_service.h"
#include "library/library_manager.h"
#include "platform/playback_system_guard.h"
#include "playback/playback_activity.h"
#include "settings/low_interference_settings.h"
#include "shell/core_bindings.h"
#include "shell/low_interference_controller.h"
#include "shell/signal_status_controller.h"

#include <auralis/job_runner.h>

#include <QFile>
#include <QObject>

#include <chrono>

namespace auralis::test {

class LowInterferenceProbe : public QObject {
    Q_OBJECT

public:
    static constexpr std::chrono::milliseconds kReleaseMs{400};

    /// bindCoreServices 之後建立。signalStatus 是 QML 單例 SignalStatus 背後的那一個。
    LowInterferenceProbe(const QString& settingsPath, FakePlaybackService& playback,
                         ui::SignalStatusController& signalStatus, JobRunner& runner)
        : m_path(freshFile(settingsPath)), m_playback(playback), m_runner(runner),
          m_settings(m_path), m_activity(playback, kReleaseMs),
          m_guard(std::make_unique<FakePowerApi>(m_system)) {
        m_guard.follow(m_settings, m_activity);
        ui::detail::lowInterference()->attach(
            {.settings = &m_settings,
             .playback = &playback,
             .signalStatus = &signalStatus,
             .guard = &m_guard,
             .system = &m_activity,
             .background = &m_activity,
             .setMemoryPlayback = [this](bool on, qint64 bytes) {
                 m_memoryCall = QStringLiteral("%1 %2").arg(int(on)).arg(bytes / 1024 / 1024);
             }});
    }

    /// 給 rescanAutomatically()。
    core::LibraryManager* library = nullptr;

    /// 送一次自動的掃描（資料夾有變時的那一種）；暫緩中會被留住。
    Q_INVOKABLE void rescanAutomatically() {
        library->rescan({}, core::LibraryManager::ScanTrigger::Automatic);
    }
    /// 回到預設值。
    Q_INVOKABLE void reset() {
        using Item = core::LowInterferenceSettings::Item;
        m_settings.setMode(false);
        m_settings.setSetting(Item::MemoryPlayback, false);
        m_settings.setMemoryPlaybackLimitMiB(2048);
        setMemory(-1, 0);
        m_settings.setSetting(Item::DeferBackground, false);
        m_settings.setSetting(Item::PowerThrottlingOff, true);
        m_settings.setSetting(Item::PreventSleep, true);
        m_settings.setSetting(Item::RaisePriority, false);
        m_settings.setDecodeAheadMs(500);
        m_settings.setDeviceBufferMs(0);
        setUnderruns(-1);
    }
    /// 快照的欠載次數（-1 是不知道）。
    Q_INVOKABLE void setUnderruns(int count) { m_playback.snapshotValue.underruns = count; }
    /// 快照的記憶體播放：actual 是 -1 不知道、0 沒有、1 有；
    /// reason 照 MemoryFallback 的順序，0 是沒有退回。
    Q_INVOKABLE void setMemory(int actual, int reason) {
        LowInterferenceStatus& status = m_playback.snapshotValue.lowInterference;
        status.memoryPlayback = static_cast<LowInterferenceStatus::Item>(actual);
        status.memoryFallback = static_cast<MemoryFallback>(reason);
    }
    /// 最近一次交給播放服務的「是否生效、上限 MiB」。
    Q_INVOKABLE QString memoryCall() const { return m_memoryCall; }
    /// 重讀設定檔的「記憶體播放、上限 MiB」。
    Q_INVOKABLE QString savedMemory() const {
        const core::LowInterferenceSettings file(m_path);
        return QStringLiteral("%1 %2")
            .arg(int(file.setting(core::LowInterferenceSettings::Item::MemoryPlayback)))
            .arg(file.memoryPlaybackLimitMiB());
    }
    /// 送一個馬上做完的自動工作；播放中會被留住。
    Q_INVOKABLE void addBackgroundJob() {
        m_runner.submit(
            QStringLiteral("自動的工作"), [](JobContext&) {},
            JobRunner::JobClass::DeferWhilePlaying);
    }
    /// 重讀設定檔的「總開關、暫緩、節流、睡眠、優先權、解碼超前、裝置緩衝」。
    Q_INVOKABLE QString saved() const {
        using Item = core::LowInterferenceSettings::Item;
        const core::LowInterferenceSettings file(m_path);
        return QStringLiteral("%1 %2 %3 %4 %5 %6 %7")
            .arg(int(file.mode()))
            .arg(int(file.setting(Item::DeferBackground)))
            .arg(int(file.setting(Item::PowerThrottlingOff)))
            .arg(int(file.setting(Item::PreventSleep)))
            .arg(int(file.setting(Item::RaisePriority)))
            .arg(file.decodeAheadMs())
            .arg(file.deviceBufferMs());
    }

private:
    static QString freshFile(const QString& path) {
        QFile::remove(path);
        return path;
    }

    QString m_path;
    QString m_memoryCall;
    FakePlaybackService& m_playback;
    JobRunner& m_runner;
    core::LowInterferenceSettings m_settings;
    core::PlaybackActivity m_activity;
    FakeSystem m_system;
    core::PlaybackSystemGuard m_guard;
};

} // namespace auralis::test
