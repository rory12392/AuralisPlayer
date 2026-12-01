#pragma once

#include "eq_types.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <utility>

namespace auralis::mod::dsp {

/// 畫面（UI 執行緒，唯一的寫入者）和等化器處理器（解碼執行緒，可能同時有正在播的與預開的兩個實例）
/// 之間共用的設定：開關與目前預設組的值。不加鎖：每個欄位都是原子變數，整組值用版本號
/// （seqlock）判斷讀到的是不是同一次寫入；讀到寫一半的就放棄這次，下一個區塊再讀。
class EqShared {
public:
    EqShared();

    /// 等化器開關（DSP/eqEnabled）。任何執行緒都可以讀。
    bool enabled() const noexcept { return m_enabled.load(std::memory_order_acquire); }
    void setEnabled(bool on) noexcept { m_enabled.store(on, std::memory_order_release); }

    /// 換成新的一組值（只在 UI 執行緒呼叫）。
    void publish(const EqValues& values) noexcept;

    /// 目前的版本號；值改了就變（偶數＝寫完了）。
    std::uint32_t version() const noexcept { return m_version.load(std::memory_order_acquire); }

    /// 讀一整組值與它的版本號。正在寫的時候回傳 false（不等，呼叫端下次再讀）。
    /// 不配置記憶體、不加鎖，解碼執行緒的 process() 可以呼叫。
    bool read(EqValues& out, std::uint32_t& version) const noexcept;

    /// 測試用：publish() 寫到一半（版本號是奇數）時同步呼叫一次，重現「讀到正在寫」。正式程式不設。
    void setMidWriteHookForTest(std::function<void()> hook) { m_midWriteHook = std::move(hook); }

private:
    struct AtomicBand {
        std::atomic<bool> enabled{false};
        std::atomic<int> type{0};
        std::atomic<double> freqHz{1000.0};
        std::atomic<double> gainDb{0.0};
        std::atomic<double> q{1.41};
    };

    std::atomic<bool> m_enabled{false};
    std::atomic<std::uint32_t> m_version{0};
    std::atomic<double> m_preampDb{0.0};
    std::array<AtomicBand, kBandCount> m_bands;
    std::function<void()> m_midWriteHook;
};

} // namespace auralis::mod::dsp
