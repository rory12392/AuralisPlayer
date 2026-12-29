#pragma once

#include "platform/system_power_api.h"

#include <QObject>
#include <QString>

#include <array>
#include <chrono>
#include <memory>
#include <optional>

namespace auralis::core {

class LowInterferenceSettings;
class PlaybackActivity;

/// 播放時的系統層設定（AC-32-4）：退出省電節流、防止系統睡眠（螢幕可以關）、把行程優先權提高到
/// 「高於標準」。播放中套用、離開播放後還原，解構時立刻還原。某一項的系統呼叫失敗時寫日誌、
/// 其他項照常，下一次開始播放再試。執行緒：UI 執行緒。
class PlaybackSystemGuard final : public QObject {
    Q_OBJECT

public:
    /// 離開播放多久後還原（驗收條件是 10 秒內）；給 PlaybackActivity 用。
    static constexpr std::chrono::milliseconds kReleaseDelay{5000};

    /// 三項各自要不要在播放時套用。
    struct Items {
        bool powerThrottlingOff = false;
        bool preventSleep = false;
        bool raisePriority = false;
    };
    struct ItemStatus {
        /// 現在是否生效。節流與優先權向系統讀回；防止睡眠沒有讀回的方法，是最後一次呼叫的結果。
        bool active = false;
        /// 最近一次套用或還原失敗的原因；成功時是空的。
        QString error;
    };
    struct Status {
        ItemStatus powerThrottlingOff;
        ItemStatus preventSleep;
        ItemStatus raisePriority;
    };
    struct ItemProbe {
        bool works = false;
        QString error;
    };
    struct Probe {
        ItemProbe powerThrottlingOff;
        ItemProbe preventSleep;
        ItemProbe raisePriority;
    };

    explicit PlaybackSystemGuard(std::unique_ptr<SystemPowerApi> api, QObject* parent = nullptr);
    ~PlaybackSystemGuard() override;

    /// 照設定（含總開關）與播放活動套用，之後兩邊一改就跟著改。
    void follow(const LowInterferenceSettings& settings, const PlaybackActivity& activity);

    void setActive(bool active);
    void setItems(const Items& items);

    Status status() const;
    /// 三項各當場套用、讀回、再還原一次（自我檢查用，不看設定）。正在生效的那項只讀回，不動它。
    Probe probe();

private:
    enum Kind { Throttling, Sleep, Priority, KindCount };
    struct State {
        /// 上次處理時要不要套用；沒變就不重試。
        bool wanted = false;
        /// 套用成功、還沒還原（還原失敗時維持 true，之後再還原）。
        bool applied = false;
        QString error;
    };

    void update();
    void apply(Kind kind);
    void restore(Kind kind);
    Result<bool> raisePriority();
    Result<bool> readBack(Kind kind) const;
    ItemStatus itemStatus(Kind kind) const;
    ItemProbe probeItem(Kind kind);

    std::unique_ptr<SystemPowerApi> m_api;
    bool m_active = false;
    std::array<bool, KindCount> m_enabled{};
    std::array<State, KindCount> m_states;
    /// 提高之前的優先權；原本就夠高而沒有動時是空的。
    std::optional<quint32> m_previousPriority;
};

} // namespace auralis::core
