#include "platform/system_power_api.h"

#include <windows.h>

namespace auralis::core {

namespace {

Error lastError(const char* call) {
    return hresultError(HRESULT_FROM_WIN32(GetLastError()), call);
}

class WindowsPowerApi final : public SystemPowerApi {
public:
    ~WindowsPowerApi() override {
        if (m_request != INVALID_HANDLE_VALUE) {
            CloseHandle(m_request);
        }
    }

    Result<bool> setThrottlingOff(bool off) override {
        PROCESS_POWER_THROTTLING_STATE state{};
        state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        // StateMask 留 0：有 ControlMask 時是「不節流」，兩個都是 0 時交還系統決定
        state.ControlMask = off ? PROCESS_POWER_THROTTLING_EXECUTION_SPEED : 0;
        if (!SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state,
                                   sizeof(state))) {
            return lastError("SetProcessInformation");
        }
        return true;
    }

    Result<bool> throttlingOff() override {
        PROCESS_POWER_THROTTLING_STATE state{};
        state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
        if (!GetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state,
                                   sizeof(state))) {
            return lastError("GetProcessInformation");
        }
        return (state.ControlMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) != 0 &&
               (state.StateMask & PROCESS_POWER_THROTTLING_EXECUTION_SPEED) == 0;
    }

    Result<bool> setSleepPrevented(bool on) override {
        if (m_request == INVALID_HANDLE_VALUE) {
            if (!on) {
                return true;
            }
            wchar_t text[] = L"正在播放音樂";
            REASON_CONTEXT reason{};
            reason.Version = POWER_REQUEST_CONTEXT_VERSION;
            reason.Flags = POWER_REQUEST_CONTEXT_SIMPLE_STRING;
            reason.Reason.SimpleReasonString = text;
            m_request = PowerCreateRequest(&reason);
            if (m_request == INVALID_HANDLE_VALUE) {
                return lastError("PowerCreateRequest");
            }
        }
        if (on) {
            if (!PowerSetRequest(m_request, PowerRequestSystemRequired)) {
                return lastError("PowerSetRequest");
            }
        } else if (!PowerClearRequest(m_request, PowerRequestSystemRequired)) {
            return lastError("PowerClearRequest");
        }
        return true;
    }

    Result<quint32> priorityClass() override {
        const DWORD value = GetPriorityClass(GetCurrentProcess());
        if (value == 0) {
            return lastError("GetPriorityClass");
        }
        return quint32{value};
    }

    Result<bool> setPriorityClass(quint32 value) override {
        if (!SetPriorityClass(GetCurrentProcess(), value)) {
            return lastError("SetPriorityClass");
        }
        return true;
    }

private:
    HANDLE m_request = INVALID_HANDLE_VALUE;
};

} // namespace

std::unique_ptr<SystemPowerApi> createSystemPowerApi() {
    return std::make_unique<WindowsPowerApi>();
}

} // namespace auralis::core
