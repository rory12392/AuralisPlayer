// DSD 重新調變的第一步（US-31，T-223）：DSD → 浮點 PCM，和「轉 PCM」包裝器同一個濾波器、不量化。
#include "dop_test_helpers.h"
#include "dsd_decimator.h"
#include "dsd_tone.h"
#include "pcm_convert_sink.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>

using auralis::DsdFormat;
using auralis::mod::out::DsdFloatConverter;
using auralis::mod::out::PcmConvertSink;
using namespace auralis::test;

namespace {

/// 每次 chunk 框轉完整段（雙聲道）。
std::vector<double> convertFloat(DsdFloatConverter& converter, const QByteArray& dsd,
                                 qint64 chunk) {
    const qint64 frames = dsd.size() / 8;
    std::vector<double> out;
    std::vector<double> buffer(static_cast<std::size_t>(converter.maxOutputFrames(chunk) * 2));
    for (qint64 done = 0; done < frames;) {
        const qint64 n = std::min(chunk, frames - done);
        const qint64 produced = converter.convert(
            reinterpret_cast<const std::byte*>(dsd.constData()) + done * 8, n, buffer.data());
        REQUIRE(produced <= converter.maxOutputFrames(n));
        out.insert(out.end(), buffer.begin(), buffer.begin() + produced * 2);
        done += n;
    }
    return out;
}

} // namespace

TEST_CASE("AC-31-1：DSD 轉成的浮點 PCM 量化後和「轉 PCM」包裝器逐樣本相同，本身沒有量化") {
    const quint32 dsdRate = GENERATE(2822400u, 5644800u, 11289600u);
    CAPTURE(dsdRate);
    DsdTone tone(dsdRate, 1000.0, 0.5);
    const QByteArray dsd = stereoToneDsd(tone, dsdRate / 32 / 10); // 0.1 秒
    DsdFloatConverter converter;
    REQUIRE(converter.open(DsdFormat{dsdRate, 2}, 352800).hasValue());
    const auto samples = convertFloat(converter, dsd, 4096);
    CHECK(samples.size() == 35280 * 2);

    PcmConvertSink sink(352800);
    REQUIRE(sink.open(DsdFormat{dsdRate, 2}).hasValue());
    QByteArray bytes(static_cast<qsizetype>(sink.maxOutputFrames(dsd.size() / 8) * 8), '\0');
    const qint64 frames = sink.convert(reinterpret_cast<const std::byte*>(dsd.constData()),
                                       dsd.size() / 8, reinterpret_cast<std::byte*>(bytes.data()));
    REQUIRE(frames * 2 == static_cast<qint64>(samples.size()));
    const auto quantized = unpack24in32(bytes);
    int different = 0;
    int unquantized = 0;
    std::vector<double> left;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const double scaled = samples[i] * 8388608.0;
        different += std::nearbyint(scaled) == quantized[i] ? 0 : 1;
        unquantized += scaled == std::nearbyint(scaled) ? 0 : 1;
        if (i % 2 == 0 && i > 2000) {
            left.push_back(samples[i]);
        }
    }
    CHECK(different == 0);
    CHECK(unquantized > static_cast<int>(samples.size()) / 2);
    CHECK(std::abs(fitTone(left, 352800.0, 1000.0).amplitude - 0.5) < 0.001);
}

TEST_CASE("AC-31-1：分段轉換和一次轉完相同；重新開啟時歷史回到靜音，不帶著上一首") {
    DsdTone tone(11289600, 1000.0, 0.5);
    const QByteArray dsd = stereoToneDsd(tone, 5000);
    DsdFloatConverter whole;
    DsdFloatConverter pieces;
    REQUIRE(whole.open(DsdFormat{11289600, 2}, 352800).hasValue());
    REQUIRE(pieces.open(DsdFormat{11289600, 2}, 352800).hasValue());
    const auto expected = convertFloat(whole, dsd, 5000);
    CHECK(convertFloat(pieces, dsd, 37) == expected);
    REQUIRE(pieces.open(DsdFormat{11289600, 2}, 352800).hasValue());
    CHECK(convertFloat(pieces, dsd, 37) == expected);
    // 靜音碼一開始就是穩態，沒有暖機的暫態
    REQUIRE(pieces.open(DsdFormat{11289600, 2}, 352800).hasValue());
    double peak = 0.0;
    for (const double sample : convertFloat(pieces, QByteArray(4096 * 8, 0x69), 4096)) {
        peak = std::max(peak, std::abs(sample));
    }
    CHECK(peak < 1e-5);
    CHECK_FALSE(pieces.open(DsdFormat{2822400, 2}, 384000).hasValue());
    CHECK_FALSE(pieces.open(DsdFormat{}, 352800).hasValue());
}
