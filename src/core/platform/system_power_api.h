#pragma once

#include <auralis/result.h>

#include <memory>

namespace auralis::core {

/// PlaybackSystemGuard 用到的系統呼叫；測試換成假的。都作用在目前的行程。執行緒：UI 執行緒。
class SystemPowerApi {
public:
    SystemPowerApi() = default;
    virtual ~SystemPowerApi() = default;
    SystemPowerApi(const SystemPowerApi&) = delete;
    SystemPowerApi& operator=(const SystemPowerApi&) = delete;

    /// true：退出省電節流；false：交還系統決定。
    virtual Result<bool> setThrottlingOff(bool off) = 0;
    /// 現在是不是明確退出了省電節流。
    virtual Result<bool> throttlingOff() = 0;
    /// 要求系統不要睡眠（螢幕可以照常關閉），或取消要求。
    virtual Result<bool> setSleepPrevented(bool on) = 0;
    /// 優先權類別（Windows 的 *_PRIORITY_CLASS）。
    virtual Result<quint32> priorityClass() = 0;
    virtual Result<bool> setPriorityClass(quint32 value) = 0;
};

/// 真的 Windows API。解構時關閉電源要求。
std::unique_ptr<SystemPowerApi> createSystemPowerApi();

} // namespace auralis::core
