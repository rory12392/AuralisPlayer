// 問升頻外掛能不能把 DSD 解出來的 PCM 再調變成 DSD（US-31）。只問 outputFormat，不建立轉換器。
#include "remodulate_probe.h"

namespace auralis::mod::dsp {

namespace {

/// 中間 PCM 的最低取樣率：再低就容不下調變器要的頻寬。
constexpr quint32 kMinPcmRate = 352800;

} // namespace

std::optional<AudioFormat> remodulationPcm(RateConverter& converter, const DsdFormat& dsd,
                                           const DeviceCaps& caps) {
    // DSD → PCM 的抽取倍數是 8 的 2 次方倍，所以候選是 dsdRate ÷ 8、÷ 16……；先找最低的一個
    quint32 rate = dsd.dsdRate / 8;
    while (rate / 2 >= kMinPcmRate) {
        rate /= 2;
    }
    for (; rate >= kMinPcmRate && rate <= dsd.dsdRate / 8; rate *= 2) {
        const AudioFormat pcm{rate, 32, 32, dsd.channels, true, 0};
        const auto out = converter.outputFormat(pcm, caps);
        // 不高於來源、不是整數倍的，核心會改成直通：這個候選不算，再問下一個
        if (out && out->dsdRate > dsd.dsdRate && out->dsdRate % dsd.dsdRate == 0 &&
            caps.dsdRates.contains(out->dsdRate)) {
            return pcm;
        }
    }
    return std::nullopt;
}

bool canRemodulate(RateConverter& converter) {
    DeviceCaps caps;
    caps.rates = {44100,  48000,  88200,  96000,  176400, 192000,
                  352800, 384000, 705600, 768000, 1411200};
    caps.maxBits = 32;
    caps.dsdRates = {2822400, 5644800, 11289600, 22579200};
    for (const quint32 source : {2822400u, 5644800u, 11289600u}) {
        if (remodulationPcm(converter, DsdFormat{source, 2}, caps)) {
            return true;
        }
    }
    return false;
}

} // namespace auralis::mod::dsp
