// AC-20-2：升頻的濾波品質（44.1 → 352.8 kHz 與 48 → 384 kHz）。量測工具在 spectrum.h。
// - 正弦：多個整數頻率的正弦同時送進去（各自整數週期、量測窗剛好 1 秒，彼此沒有洩漏），
//   量每個頻率的增益（通帶漣波）與每個鏡像頻率 k·Fs ± f 的大小（阻帶衰減）。
// - 掃頻：20 Hz → 20 kHz 的線性掃頻，Kaiser 窗 FFT，原 Nyquist 以上最大的 bin 對通帶的平均 bin。
#include "spectrum.h"
#include "upsampler_fixture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstdio>

using namespace auralis::test::upsampler;

namespace {

constexpr double kToneAmplitude = 0.04;
/// 0–20 kHz 的量測點（整數 Hz）：低頻到通帶邊緣都有，19–20 kHz 密一點。
const std::vector<uint32_t> kPassbandTones = {20,    50,    100,   200,   500,   1000,  2000,
                                              3150,  5000,  8000,  10000, 12500, 15000, 17000,
                                              18000, 19000, 19500, 19800, 20000};

struct Case {
    uint32_t inRate;
    uint32_t outRate;
};

/// 立體聲（第二聲道是反相），送完再 drain，回傳第一聲道的輸出與延遲。
std::vector<double> upsample(const Case& c, const std::vector<double>& mono, int64_t& latency) {
    std::vector<double> stereo(mono.size() * 2);
    for (std::size_t i = 0; i < mono.size(); ++i) {
        stereo[2 * i] = mono[i];
        stereo[2 * i + 1] = -mono[i];
    }
    Converter converter(c.inRate, c.outRate, 2);
    latency = converter.latency();
    std::vector<double> out;
    converter.feed(stereo, out);
    converter.drain(out);
    return channel(out, 2, 0);
}

} // namespace

TEST_CASE("AC-20-2：正弦量測，0–20 kHz 通帶漣波 ≤ 0.01 dB、原 Nyquist 以上鏡像衰減 ≥ 120 dB") {
    const Case c = GENERATE(Case{44100, 352800}, Case{48000, 384000});
    // 1.5 秒：前 0.25 秒讓起點的暫態過去，量 1 秒
    const std::size_t frames = c.inRate * 3 / 2;
    std::vector<double> input(frames, 0.0);
    for (uint32_t f : kPassbandTones) {
        for (std::size_t n = 0; n < frames; ++n) {
            input[n] += kToneAmplitude *
                        std::sin(2.0 * std::numbers::pi *
                                 static_cast<double>((uint64_t{f} * n) % c.inRate) / c.inRate);
        }
    }
    int64_t latency = 0;
    const std::vector<double> out = upsample(c, input, latency);
    const std::size_t start = static_cast<std::size_t>(latency) + c.outRate / 4;
    REQUIRE(out.size() >= start + c.outRate);

    const ToneMeter meter(c.outRate);
    double minGain = 1e9;
    double maxGain = -1e9;
    for (uint32_t f : kPassbandTones) {
        const double gain = toDb(meter.amplitude(out, start, f) / kToneAmplitude);
        minGain = std::min(minGain, gain);
        maxGain = std::max(maxGain, gain);
    }
    // 鏡像：k·Fs ± f，只看原 Nyquist 以上、輸出 Nyquist 以下的
    double worstImage = 1e9;
    uint32_t worstFreq = 0;
    for (uint32_t f : kPassbandTones) {
        for (uint32_t k = 1; k * c.inRate < c.outRate / 2 + c.inRate; ++k) {
            for (int sign : {-1, 1}) {
                const int64_t image = static_cast<int64_t>(k) * c.inRate + sign * int64_t{f};
                if (image <= c.inRate / 2 || image >= c.outRate / 2) {
                    continue;
                }
                const double attenuation = toDb(
                    kToneAmplitude / meter.amplitude(out, start, static_cast<uint32_t>(image)));
                if (attenuation < worstImage) {
                    worstImage = attenuation;
                    worstFreq = static_cast<uint32_t>(image);
                }
            }
        }
    }
    std::printf(
        "[AC-20-2 正弦] %u → %u Hz：延遲 %lld 框；通帶增益 %.2e 至 %.2e dB（漣波 %.2e dB）；"
        "最差鏡像 %u Hz 衰減 %.1f dB\n",
        c.inRate, c.outRate, static_cast<long long>(latency), minGain, maxGain, maxGain - minGain,
        worstFreq, worstImage);
    CHECK(maxGain - minGain <= 0.01);
    CHECK(std::max(std::abs(minGain), std::abs(maxGain)) <= 0.01);
    CHECK(worstImage >= 120.0);
}

TEST_CASE("AC-20-2：掃頻量測，原 Nyquist 以上的阻帶衰減 ≥ 120 dB") {
    const Case c = GENERATE(Case{44100, 352800}, Case{48000, 384000});
    // 輸出取 2^19 框（8 倍＝輸入 2^16 框，約 1.4 秒），掃頻填滿整段
    constexpr std::size_t kOutFrames = std::size_t{1} << 19;
    const std::size_t inFrames = kOutFrames / (c.outRate / c.inRate);
    std::vector<double> input(inFrames);
    const double f0 = 20.0;
    const double f1 = 20000.0;
    const double duration = static_cast<double>(inFrames) / c.inRate;
    for (std::size_t n = 0; n < inFrames; ++n) {
        const double t = static_cast<double>(n) / c.inRate;
        input[n] = 0.5 * std::sin(2.0 * std::numbers::pi *
                                  (f0 * t + (f1 - f0) * t * t / (2.0 * duration)));
    }
    int64_t latency = 0;
    const std::vector<double> out = upsample(c, input, latency);
    REQUIRE(out.size() >= static_cast<std::size_t>(latency) + kOutFrames);
    const std::vector<double> mag = spectrum(out, static_cast<std::size_t>(latency), kOutFrames);
    const double binHz = static_cast<double>(c.outRate) / kOutFrames;

    // 通帶的參考：2–18 kHz 的 bin 平均（掃頻在通帶裡大致平坦）
    double sum = 0.0;
    std::size_t count = 0;
    for (std::size_t i = static_cast<std::size_t>(2000 / binHz); i <= 18000 / binHz; ++i) {
        sum += mag[i];
        ++count;
    }
    const double reference = sum / static_cast<double>(count);
    double worst = 0.0;
    std::size_t worstBin = 0;
    for (std::size_t i = static_cast<std::size_t>(std::ceil(c.inRate / 2.0 / binHz));
         i < mag.size(); ++i) {
        if (mag[i] > worst) {
            worst = mag[i];
            worstBin = i;
        }
    }
    const double attenuation = toDb(reference / worst);
    std::printf("[AC-20-2 掃頻] %u → %u Hz：原 Nyquist 以上最大的是 %.0f Hz，衰減 %.1f dB\n",
                c.inRate, c.outRate, worstBin * binHz, attenuation);
    CHECK(attenuation >= 120.0);
}
