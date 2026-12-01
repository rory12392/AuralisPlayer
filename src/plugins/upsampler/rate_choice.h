#pragma once

#include <auralis_plugin/common.h>

#include <cstdint>

namespace auralis::plugin::upsampler {

/// 這首要升到哪個取樣率與位元深度。
struct RateChoice {
    bool convert = false;
    uint32_t rate = 0;
    uint16_t bits = 0;
};

/// AC-20-1：PCM 升到裝置支援的最高同族取樣率（來源的 2 的次方倍：44.1 kHz 族 88.2／176.4／352.8／
/// 705.6 kHz…，48 kHz 族 96／192／384／768 kHz…）；沒有比來源高的就不轉換。
/// 上限由呼叫端在 rates 裡先濾掉（使用者設定的 192／384／768 kHz），外掛只看給它的清單。
/// 位元深度：24 位元（裝置最多只收 16 位元時用 16），濾波後的雜訊底才不會被截掉。
inline RateChoice chooseOutput(const AuralisAudioFormat& source, const uint32_t* rates,
                               uint32_t rateCount, uint16_t maxBits) noexcept {
    RateChoice choice;
    if (source.rate == 0 || source.channels == 0 || source.dsdRate != 0) {
        return choice;
    }
    for (uint32_t i = 0; i < rateCount; ++i) {
        const uint32_t rate = rates[i];
        if (rate <= source.rate || rate % source.rate != 0) {
            continue;
        }
        const uint32_t factor = rate / source.rate;
        if ((factor & (factor - 1)) == 0 && rate > choice.rate) {
            choice.rate = rate;
        }
    }
    if (choice.rate == 0) {
        return choice;
    }
    choice.convert = true;
    choice.bits = (maxBits != 0 && maxBits < 24) ? uint16_t{16} : uint16_t{24};
    return choice;
}

} // namespace auralis::plugin::upsampler
