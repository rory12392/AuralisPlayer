#include "platform/playback_system_guard.h"

#include "playback/playback_activity.h"
#include "settings/low_interference_settings.h"

#include <QLoggingCategory>

#include <windows.h>

Q_LOGGING_CATEGORY(lcSystemGuard, "auralis.system")

namespace auralis::core {

namespace {

constexpr const char* kNames[] = {"退出省電節流", "防止睡眠", "提高優先權"};

/// 高於標準以上。優先權類別的數值不照高低排，所以逐一列。
bool isRaised(quint32 priority) {
    return priority == ABOVE_NORMAL_PRIORITY_CLASS || priority == HIGH_PRIORITY_CLASS ||
           priority == REALTIME_PRIORITY_CLASS;
}

QString errorText(const Error& error) {
    return error.call + QStringLiteral("：") + error.message;
}

} // namespace

PlaybackSystemGuard::PlaybackSystemGuard(std::unique_ptr<SystemPowerApi> api, QObject* parent)
    : QObject(parent), m_api(std::move(api)) {}

PlaybackSystemGuard::~PlaybackSystemGuard() {
    for (const Kind kind : {Throttling, Sleep, Priority}) {
        if (m_states[kind].applied) {
            restore(kind);
        }
    }
}

void PlaybackSystemGuard::follow(const LowInterferenceSettings& settings,
                                 const PlaybackActivity& activity) {
    const auto readItems = [this, &settings] {
        using Item = LowInterferenceSettings::Item;
        setItems({settings.effective(Item::PowerThrottlingOff),
                  settings.effective(Item::PreventSleep), settings.effective(Item::RaisePriority)});
    };
    connect(&settings, &LowInterferenceSettings::changed, this, readItems);
    connect(&activity, &PlaybackActivity::activeChanged, this, &PlaybackSystemGuard::setActive);
    readItems();
    setActive(activity.active());
}

void PlaybackSystemGuard::setActive(bool active) {
    m_active = active;
    update();
}

void PlaybackSystemGuard::setItems(const Items& items) {
    m_enabled = {items.powerThrottlingOff, items.preventSleep, items.raisePriority};
    update();
}

void PlaybackSystemGuard::update() {
    for (const Kind kind : {Throttling, Sleep, Priority}) {
        State& state = m_states[kind];
        const bool wanted = m_active && m_enabled[kind];
        if (wanted == state.wanted) {
            continue;
        }
        state.wanted = wanted;
        // 上次還原失敗時 applied 還是 true：要套用就不用再做，要還原就再試一次
        if (wanted && !state.applied) {
            apply(kind);
        } else if (!wanted && state.applied) {
            restore(kind);
        } else {
            state.error.clear();
        }
    }
}

void PlaybackSystemGuard::apply(Kind kind) {
    State& state = m_states[kind];
    const Result<bool> done = kind == Throttling ? m_api->setThrottlingOff(true)
                              : kind == Sleep    ? m_api->setSleepPrevented(true)
                                                 : raisePriority();
    state.applied = done.hasValue();
    state.error = done ? QString() : errorText(done.error());
    if (!done) {
        qCWarning(lcSystemGuard).noquote() << kNames[kind] << "沒有生效：" << state.error;
    }
}

Result<bool> PlaybackSystemGuard::raisePriority() {
    m_previousPriority.reset();
    const Result<quint32> current = m_api->priorityClass();
    if (!current) {
        return current.error();
    }
    // 使用者自己調高的不動，還原時也不動
    if (isRaised(current.value())) {
        return true;
    }
    Result<bool> raised = m_api->setPriorityClass(ABOVE_NORMAL_PRIORITY_CLASS);
    if (raised) {
        m_previousPriority = current.value();
    }
    return raised;
}

void PlaybackSystemGuard::restore(Kind kind) {
    State& state = m_states[kind];
    const Result<bool> done = kind == Throttling   ? m_api->setThrottlingOff(false)
                              : kind == Sleep      ? m_api->setSleepPrevented(false)
                              : m_previousPriority ? m_api->setPriorityClass(*m_previousPriority)
                                                   : Result<bool>(true);
    state.applied = !done;
    state.error = done ? QString() : errorText(done.error());
    if (!done) {
        qCWarning(lcSystemGuard).noquote() << kNames[kind] << "無法還原：" << state.error;
    }
}

Result<bool> PlaybackSystemGuard::readBack(Kind kind) const {
    if (kind == Throttling) {
        return m_api->throttlingOff();
    }
    if (kind == Sleep) {
        return m_states[Sleep].applied;
    }
    const Result<quint32> priority = m_api->priorityClass();
    if (!priority) {
        return priority.error();
    }
    return isRaised(priority.value());
}

PlaybackSystemGuard::ItemStatus PlaybackSystemGuard::itemStatus(Kind kind) const {
    const Result<bool> active = readBack(kind);
    ItemStatus status{active && active.value(), m_states[kind].error};
    if (!active && status.error.isEmpty()) {
        status.error = errorText(active.error());
    }
    return status;
}

PlaybackSystemGuard::Status PlaybackSystemGuard::status() const {
    return {itemStatus(Throttling), itemStatus(Sleep), itemStatus(Priority)};
}

PlaybackSystemGuard::ItemProbe PlaybackSystemGuard::probeItem(Kind kind) {
    State& state = m_states[kind];
    const bool alreadyApplied = state.applied;
    if (!alreadyApplied) {
        apply(kind);
        if (!state.applied) {
            return {false, state.error};
        }
    }
    const Result<bool> active = readBack(kind);
    QString error;
    if (!active) {
        error = errorText(active.error());
    } else if (!active.value()) {
        error = QStringLiteral("系統呼叫成功，但讀回的狀態沒有生效");
    }
    if (!alreadyApplied) {
        restore(kind);
        if (error.isEmpty()) {
            error = state.error;
        }
    }
    return {error.isEmpty(), error};
}

PlaybackSystemGuard::Probe PlaybackSystemGuard::probe() {
    return {probeItem(Throttling), probeItem(Sleep), probeItem(Priority)};
}

} // namespace auralis::core
