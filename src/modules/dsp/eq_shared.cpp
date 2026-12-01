#include "eq_shared.h"

namespace auralis::mod::dsp {

EqShared::EqShared() {
    publish(flatValues());
}

void EqShared::publish(const EqValues& values) noexcept {
    const std::uint32_t start = m_version.load(std::memory_order_relaxed);
    // 奇數＝寫入中：讀的一方看到奇數或前後不同就放棄這次
    m_version.store(start + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    m_preampDb.store(values.preampDb, std::memory_order_relaxed);
    for (int i = 0; i < kBandCount; ++i) {
        const EqBand& band = values.bands[i];
        AtomicBand& slot = m_bands[i];
        slot.enabled.store(band.enabled, std::memory_order_relaxed);
        slot.type.store(static_cast<int>(band.type), std::memory_order_relaxed);
        slot.freqHz.store(band.freqHz, std::memory_order_relaxed);
        slot.gainDb.store(band.gainDb, std::memory_order_relaxed);
        slot.q.store(band.q, std::memory_order_relaxed);
    }
    if (m_midWriteHook) {
        m_midWriteHook();
    }
    m_version.store(start + 2, std::memory_order_release);
}

bool EqShared::read(EqValues& out, std::uint32_t& version) const noexcept {
    const std::uint32_t before = m_version.load(std::memory_order_acquire);
    if ((before & 1U) != 0) {
        return false;
    }
    out.preampDb = m_preampDb.load(std::memory_order_relaxed);
    for (int i = 0; i < kBandCount; ++i) {
        const AtomicBand& slot = m_bands[i];
        EqBand& band = out.bands[i];
        band.enabled = slot.enabled.load(std::memory_order_relaxed);
        band.type = static_cast<EqFilterType>(slot.type.load(std::memory_order_relaxed));
        band.freqHz = slot.freqHz.load(std::memory_order_relaxed);
        band.gainDb = slot.gainDb.load(std::memory_order_relaxed);
        band.q = slot.q.load(std::memory_order_relaxed);
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (m_version.load(std::memory_order_relaxed) != before) {
        return false;
    }
    version = before;
    return true;
}

} // namespace auralis::mod::dsp
