#include "pcm_convert_sink.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace auralis::mod::out {

namespace {

/// 24 位元滿刻度。
constexpr double kFullScale = 8388608.0;

} // namespace

PcmConvertSink::PcmConvertSink(quint32 outputRate) : m_outputRate(outputRate) {}

QString PcmConvertSink::name() const {
    return QStringLiteral("轉 PCM");
}

Result<AudioFormat> PcmConvertSink::open(const DsdFormat& format) {
    if (auto opened = m_decimator.open(format, m_outputRate); !opened) {
        return opened.error();
    }
    AudioFormat out;
    out.rate = m_outputRate;
    out.bits = 24;
    out.container = 32;
    out.channels = format.channels;
    return out;
}

qint64 PcmConvertSink::maxOutputFrames(qint64 dsdFrames) const noexcept {
    return m_decimator.maxOutputFrames(dsdFrames);
}

qint64 PcmConvertSink::convert(const std::byte* dsd, qint64 dsdFrames, std::byte* out) noexcept {
    // 每個輸出樣本：24 位元左對齊在 32 位元容器（小端：0、低、中、高）
    return m_decimator.process(dsd, dsdFrames, [&out](double value) {
        const double scaled = std::nearbyint(value * kFullScale);
        const auto sample =
            static_cast<std::int32_t>(std::clamp(scaled, -kFullScale, kFullScale - 1.0));
        const auto word = static_cast<std::uint32_t>(sample) << 8;
        out[0] = std::byte{0};
        out[1] = static_cast<std::byte>(word >> 8);
        out[2] = static_cast<std::byte>(word >> 16);
        out[3] = static_cast<std::byte>(word >> 24);
        out += 4;
    });
}

QString PcmConvertSink::reason() const {
    return QStringLiteral("DSD 轉 PCM");
}

int PcmConvertSink::taps() const noexcept {
    return m_decimator.taps();
}

} // namespace auralis::mod::out
