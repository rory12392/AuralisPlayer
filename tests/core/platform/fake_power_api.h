#pragma once

// 假的系統呼叫：記下每次呼叫、可以讓某一種失敗。test_playback_system_guard.cpp 與
// test_self_check_low_interference.cpp 共用。

#include "platform/system_power_api.h"

#include <QStringList>

#include <windows.h>

namespace auralis::test {

/// 假系統的狀態；FakePowerApi 交給 PlaybackSystemGuard 之後（與解構之後）測試從這裡看。
struct FakeSystem {
    bool throttlingOff = false;
    bool sleepPrevented = false;
    quint32 priority = NORMAL_PRIORITY_CLASS;

    bool failThrottling = false;
    bool failSleep = false;
    bool failPriority = false;
    /// 呼叫成功但沒有作用（讀回來不是開啟）。
    bool ignoreThrottling = false;

    /// 改變狀態的呼叫（失敗的也記），例："throttling 1"。
    QStringList calls;

    bool pristine() const {
        return !throttlingOff && !sleepPrevented && priority == NORMAL_PRIORITY_CLASS;
    }
};

class FakePowerApi final : public core::SystemPowerApi {
public:
    explicit FakePowerApi(FakeSystem& system) : m_system(system) {}

    Result<bool> setThrottlingOff(bool off) override {
        m_system.calls << QStringLiteral("throttling %1").arg(int(off));
        if (m_system.failThrottling) {
            return failure("SetProcessInformation");
        }
        m_system.throttlingOff = off && !m_system.ignoreThrottling;
        return true;
    }
    Result<bool> throttlingOff() override { return bool{m_system.throttlingOff}; }
    Result<bool> setSleepPrevented(bool on) override {
        m_system.calls << QStringLiteral("sleep %1").arg(int(on));
        if (m_system.failSleep) {
            return failure("PowerSetRequest");
        }
        m_system.sleepPrevented = on;
        return true;
    }
    Result<quint32> priorityClass() override { return quint32{m_system.priority}; }
    Result<bool> setPriorityClass(quint32 value) override {
        m_system.calls << QStringLiteral("priority 0x%1").arg(value, 0, 16);
        if (m_system.failPriority) {
            return failure("SetPriorityClass");
        }
        m_system.priority = value;
        return true;
    }

private:
    static Error failure(const char* call) { return hresultError(E_ACCESSDENIED, call); }

    FakeSystem& m_system;
};

} // namespace auralis::test
