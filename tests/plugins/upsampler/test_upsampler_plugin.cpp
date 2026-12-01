// 官方升頻外掛的 C 函式表（T-130，AC-20-0、AC-20-1）：直接呼叫外掛 DLL，不經主程式。
// 輸出格式的選擇、延遲、drain、reset、接續、process 不配置記憶體。
#include "upsampler_fixture.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <numbers>
#include <random>
#include <thread>

#ifdef _DEBUG
#include <crtdbg.h>
#endif

using namespace auralis::test::upsampler;

namespace {

const std::vector<uint32_t> kRates384 = {44100,  48000,  88200,  96000,
                                         176400, 192000, 352800, 384000};

/// outputFormat 的結果：AURALIS_OK 時 out 有效。
AuralisResult choose(const AuralisAudioFormat& source, const std::vector<uint32_t>& rates,
                     uint16_t maxBits, AuralisAudioFormat& out) {
    AuralisDeviceCaps caps{};
    caps.structSize = sizeof(AuralisDeviceCaps);
    caps.rates = rates.empty() ? nullptr : rates.data();
    caps.rateCount = static_cast<uint32_t>(rates.size());
    caps.maxBits = maxBits;
    out = {};
    out.structSize = sizeof(AuralisAudioFormat);
    return api().outputFormat(&source, &caps, &out);
}

std::vector<double> sine(std::size_t frames, uint16_t channels, double freq, uint32_t rate) {
    std::vector<double> x(frames * channels);
    for (std::size_t n = 0; n < frames; ++n) {
        const double v =
            0.5 * std::sin(2.0 * std::numbers::pi * freq * static_cast<double>(n) / rate);
        for (uint16_t c = 0; c < channels; ++c) {
            x[n * channels + c] = c == 0 ? v : -v;
        }
    }
    return x;
}

double maxAbsDiff(const std::vector<double>& a, const std::vector<double>& b) {
    double worst = 0.0;
    for (std::size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
        worst = std::max(worst, std::abs(a[i] - b[i]));
    }
    return worst;
}

} // namespace

TEST_CASE("AC-20-0：進入點交出 dsp 類型、只有取樣率轉換的能力表") {
    const AuralisPluginInfo& info = pluginInfo();
    CHECK(info.abiVersion == AURALIS_SDK_ABI_VERSION);
    CHECK(std::strcmp(info.id, "AuralisUpsampler") == 0);
    CHECK(std::strcmp(info.type, AURALIS_PLUGIN_TYPE_DSP) == 0);
    const auto* dsp = static_cast<const AuralisDspPluginApi*>(info.capability);
    REQUIRE(dsp != nullptr);
    CHECK(dsp->structSize >= AURALIS_DSP_PLUGIN_API_MIN_SIZE);
    CHECK(dsp->processor == nullptr);
    REQUIRE(dsp->rateConverter != nullptr);
    CHECK(dsp->rateConverter->structSize >= AURALIS_RATE_CONVERTER_API_MIN_SIZE);

    // 主程式的服務表版本不對時回 UNSUPPORTED（主程式標成版本不符）
    const AuralisHostApi oldHost{sizeof(AuralisHostApi), 1, nullptr};
    const AuralisPluginInfo* out = nullptr;
    CHECK(pluginEntry()(&oldHost, &out) == AURALIS_ERR_UNSUPPORTED);
    CHECK(pluginEntry()(nullptr, &out) == AURALIS_ERR_UNSUPPORTED);
}

TEST_CASE("AC-20-1：升到裝置支援的最高同族取樣率，不高於來源時不轉換") {
    AuralisAudioFormat out{};
    SECTION("44.1 kHz 族升到 352.8 kHz（上限 384 kHz 由呼叫端濾掉更高的）") {
        REQUIRE(choose(pcm(44100, 2, 16), kRates384, 32, out) == AURALIS_OK);
        CHECK(out.rate == 352800);
        CHECK(out.channels == 2);
        CHECK(out.bits == 24);
        CHECK(out.container == 32);
        CHECK(out.isFloat == 0);
        CHECK(out.dsdRate == 0);
    }
    SECTION("48 kHz 族升到 384 kHz；88.2 kHz 升到 352.8 kHz") {
        REQUIRE(choose(pcm(48000, 2), kRates384, 32, out) == AURALIS_OK);
        CHECK(out.rate == 384000);
        REQUIRE(choose(pcm(88200, 2), kRates384, 32, out) == AURALIS_OK);
        CHECK(out.rate == 352800);
    }
    SECTION("呼叫端給到 768 kHz 時升到 705.6／768 kHz") {
        std::vector<uint32_t> rates = kRates384;
        rates.push_back(705600);
        rates.push_back(768000);
        REQUIRE(choose(pcm(44100, 2), rates, 32, out) == AURALIS_OK);
        CHECK(out.rate == 705600);
        REQUIRE(choose(pcm(96000, 2), rates, 32, out) == AURALIS_OK);
        CHECK(out.rate == 768000);
    }
    SECTION("上限 192 kHz：44.1 kHz 升到 176.4 kHz") {
        REQUIRE(choose(pcm(44100, 2), {44100, 48000, 88200, 96000, 176400, 192000}, 24, out) ==
                AURALIS_OK);
        CHECK(out.rate == 176400);
    }
    SECTION("裝置只收 16 位元時輸出 16 位元") {
        REQUIRE(choose(pcm(44100, 2), kRates384, 16, out) == AURALIS_OK);
        CHECK(out.bits == 16);
        CHECK(out.container == 16);
    }
    SECTION("不轉換：目標不高於來源、沒有同族的、裝置能力不明、DSD") {
        CHECK(choose(pcm(384000, 2), kRates384, 32, out) == AURALIS_ERR_UNSUPPORTED);
        CHECK(choose(pcm(352800, 2), kRates384, 32, out) == AURALIS_ERR_UNSUPPORTED);
        CHECK(choose(pcm(44100, 2), {44100, 48000, 96000, 192000}, 32, out) ==
              AURALIS_ERR_UNSUPPORTED);
        CHECK(choose(pcm(44100, 2), {}, 32, out) == AURALIS_ERR_UNSUPPORTED);
        AuralisAudioFormat dsd = pcm(0, 2, 1);
        dsd.dsdRate = 2822400;
        CHECK(choose(dsd, kRates384, 32, out) == AURALIS_ERR_UNSUPPORTED);
    }
    SECTION("參數不對回 INVALID_ARGUMENT") {
        AuralisAudioFormat small = pcm(44100, 2);
        small.structSize = 4;
        CHECK(choose(small, kRates384, 32, out) == AURALIS_ERR_INVALID_ARGUMENT);
        const AuralisAudioFormat source = pcm(44100, 2);
        CHECK(api().outputFormat(&source, nullptr, &out) == AURALIS_ERR_INVALID_ARGUMENT);
    }
}

TEST_CASE("AC-20-1：create 拒絕不升頻或聲道不同的格式，原因由 lastError(NULL) 取") {
    AuralisRateConverter* converter = nullptr;
    const AuralisAudioFormat in = pcm(48000, 2);
    const AuralisAudioFormat same = pcm(48000, 2);
    const AuralisAudioFormat mono = pcm(384000, 1);
    CHECK(api().create(&in, &same, &converter) == AURALIS_ERR_INVALID_ARGUMENT);
    CHECK(converter == nullptr);
    CHECK(std::strlen(api().lastError(nullptr)) > 0);
    CHECK(api().create(&in, &mono, &converter) == AURALIS_ERR_INVALID_ARGUMENT);
    AuralisProcessResult r = emptyResult();
    double buffer[16] = {};
    CHECK(api().process(nullptr, buffer, 1, buffer, 8, &r) == AURALIS_ERR_INVALID_ARGUMENT);
}

TEST_CASE("AC-20-2：第一框晚 latencyFrames 框出現，drain 推出群延遲") {
    Converter converter(44100, 352800, 1);
    const int64_t latency = converter.latency();
    REQUIRE(latency > 0);
    // 脈衝在輸入第 1000 框：輸出的峰值在 1000 × 8 + 延遲
    std::vector<double> in(44100, 0.0);
    in[1000] = 1.0;
    std::vector<double> out;
    const int64_t processed = converter.feed(in, out);
    const int64_t drained = converter.drain(out);
    const auto peak = std::max_element(
        out.begin(), out.end(), [](double a, double b) { return std::abs(a) < std::abs(b); });
    CHECK(peak - out.begin() == 1000 * 8 + latency);
    CHECK(processed + drained == 44100 * 8 + latency);
    // drain 推出的是「還沒輸出的群延遲」：soxr 以區塊處理，曲尾時已經先送出一部分，
    // 所以單看 drain 的框數不一定等於 latencyFrames，總數一定是輸入 × 比率＋延遲（上面那一行）
    std::printf(
        "[T-130] 44.1 → 352.8 kHz：latencyFrames %lld，process 寫出 %lld 框，drain 推出 %lld 框\n",
        static_cast<long long>(latency), static_cast<long long>(processed),
        static_cast<long long>(drained));
    CHECK(drained > 0);
    CHECK(drained <= latency);
}

TEST_CASE("AC-20-4：同一個輸出率連續兩段直接接續，濾波狀態保留、沒有不連續") {
    const std::vector<double> whole = sine(30000, 2, 1000.0, 48000);
    // 參考：一次送完
    Converter reference(48000, 384000, 2);
    std::vector<double> expected;
    reference.feed(whole, expected, 30000);
    // 兩段（不整齊的長度）接著送，中間不 reset、不 drain
    Converter converter(48000, 384000, 2);
    std::vector<double> out;
    const std::vector<double> first(whole.begin(), whole.begin() + 2 * 12345);
    const std::vector<double> second(whole.begin() + 2 * 12345, whole.end());
    converter.feed(first, out, 777);
    converter.feed(second, out, 4096);
    REQUIRE(out.size() == expected.size());
    CHECK(maxAbsDiff(out, expected) < 1e-12);
    // 1 kHz、0.5 振幅的正弦在 384 kHz 下相鄰兩點最多差約 0.0082；正弦從 0 突然開始的那一段有
    // 濾波器的振鈴，從起點後 4096 框開始看（兩段的交界在第 12345 × 8 框附近）
    const std::vector<double> left = channel(out, 2, 0);
    double jump = 0.0;
    for (std::size_t i = static_cast<std::size_t>(converter.latency()) + 4096; i < left.size();
         ++i) {
        jump = std::max(jump, std::abs(left[i] - left[i - 1]));
    }
    CHECK(jump < 0.0085);
}

TEST_CASE("AC-20-2：reset 之後沒有殘響，輸出和新的轉換器相同（備用實例與當場清除兩條路）") {
    const std::vector<double> loud = sine(20000, 2, 3000.0, 44100);
    const std::vector<double> probe = sine(10000, 2, 440.0, 44100);
    Converter fresh(44100, 352800, 2);
    std::vector<double> expected;
    fresh.feed(probe, expected);

    Converter converter(44100, 352800, 2);
    std::vector<double> ignored;
    converter.feed(loud, ignored);
    // 等背景執行緒把備用實例準備好（第一次 reset 走換實例）
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    converter.reset();
    std::vector<double> silence;
    converter.feed(std::vector<double>(20000 * 2, 0.0), silence);
    CHECK(std::all_of(silence.begin(), silence.end(), [](double v) { return v == 0.0; }));

    // 緊接著再 reset：備用的可能還沒準備好，當場清除；結果一樣
    converter.feed(loud, ignored);
    converter.reset();
    std::vector<double> out;
    converter.feed(probe, out);
    REQUIRE(out.size() == expected.size());
    CHECK(maxAbsDiff(out, expected) == 0.0);

    // drain 之後不 reset 直接送下一段：自動換成乾淨的實例
    converter.drain(ignored);
    std::vector<double> afterDrain;
    converter.feed(probe, afterDrain);
    REQUIRE(afterDrain.size() == expected.size());
    CHECK(maxAbsDiff(afterDrain, expected) == 0.0);
}

#ifdef _DEBUG
namespace {
std::atomic<DWORD> g_hookThread{0};
std::atomic<int> g_allocations{0};
int allocHook(int type, void*, size_t, int, long, const unsigned char*, int) {
    if ((type == _HOOK_ALLOC || type == _HOOK_REALLOC) && GetCurrentThreadId() == g_hookThread) {
        ++g_allocations;
    }
    return TRUE;
}
} // namespace

TEST_CASE("AC-20-6：process、reset、latencyFrames 不配置記憶體（Debug 的 CRT 配置掛鉤）") {
    std::mt19937 random(130);
    std::uniform_real_distribution<double> noise(-0.5, 0.5);
    std::vector<double> in(4096 * 2);
    for (double& v : in) {
        v = noise(random);
    }
    Converter converter(44100, 352800, 2);
    const int64_t capacity = 4096 * 8 + 1 + 512;
    std::vector<double> out(static_cast<std::size_t>(capacity * 2));
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    g_allocations = 0;
    g_hookThread = GetCurrentThreadId();
    _CRT_ALLOC_HOOK previous = _CrtSetAllocHook(allocHook);
    bool ok = true;
    // 約 10 秒的音訊：主程式的區塊大小與不整齊的大小交錯，中間 reset 一次（換實例）
    for (int block = 0; block < 110 && ok; ++block) {
        const int64_t frames = block % 3 == 0 ? 4096 : 1000 + block * 7;
        for (int64_t done = 0; done < frames && ok;) {
            AuralisProcessResult r = emptyResult();
            ok = api().process(converter.get(), in.data() + done * 2, frames - done, out.data(),
                               capacity, &r) == AURALIS_OK;
            done += r.consumed;
        }
        if (block == 60) {
            converter.reset();
        }
        (void)converter.latency();
    }
    _CrtSetAllocHook(previous);
    g_hookThread = 0;
    CHECK(ok);
    CHECK(g_allocations == 0);
}
#endif
