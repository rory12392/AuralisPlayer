// 外掛 SDK（ABI 2 的 C 契約）的結構版面與向後相容規則（T-127，AC-20-0）。
// 版面是二進位契約：這裡的數字改變表示舊外掛和新主程式對不上，要升 AURALIS_SDK_ABI_VERSION。
#include <auralis_plugin/common.h>
#include <auralis_plugin/dsp.h>
#include <auralis_plugin/output.h>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <iterator>
#include <string_view>
#include <type_traits>

namespace {

// 每個結構的第一個欄位都是 structSize（讀的一方先看它才知道後面有哪些欄位）
template <typename T> constexpr bool startsWithSize() {
    return offsetof(T, structSize) == 0 && std::is_same_v<decltype(T::structSize), uint32_t>;
}

static_assert(startsWithSize<AuralisAudioFormat>());
static_assert(startsWithSize<AuralisHostApi>());
static_assert(startsWithSize<AuralisPluginInfo>());
static_assert(startsWithSize<AuralisOutputDevice>());
static_assert(startsWithSize<AuralisRenderSource>());
static_assert(startsWithSize<AuralisOutputFactoryParams>());
static_assert(startsWithSize<AuralisOutputFactoryApi>());
static_assert(startsWithSize<AuralisOutputBackendApi>());
static_assert(startsWithSize<AuralisOutputPluginApi>());
static_assert(startsWithSize<AuralisDspProcessorApi>());
static_assert(startsWithSize<AuralisDeviceCaps>());
static_assert(startsWithSize<AuralisProcessResult>());
static_assert(startsWithSize<AuralisRateConverterApi>());
static_assert(startsWithSize<AuralisDspPluginApi>());

// 結構都是 C 的標準版面，可以跨編譯器
static_assert(std::is_standard_layout_v<AuralisPluginInfo> &&
              std::is_trivially_copyable_v<AuralisPluginInfo>);
static_assert(std::is_standard_layout_v<AuralisAudioFormat> &&
              std::is_trivially_copyable_v<AuralisAudioFormat>);
static_assert(std::is_standard_layout_v<AuralisProcessResult>);

// x64 的 ABI 2 第一版版面（只能在後面加欄位，這些數字不能變）
static_assert(sizeof(void*) == 8, "本專案只建 x64");
static_assert(sizeof(AuralisAudioFormat) == 20 && offsetof(AuralisAudioFormat, dsdRate) == 16);
static_assert(sizeof(AuralisPluginInfo) == 32 && offsetof(AuralisPluginInfo, capability) == 24);
static_assert(sizeof(AuralisHostApi) == 16 && offsetof(AuralisHostApi, log) == 8);
static_assert(sizeof(AuralisRenderSource) == 24 && offsetof(AuralisRenderSource, render) == 16);
static_assert(sizeof(AuralisOutputPluginApi) == 32 &&
              offsetof(AuralisOutputPluginApi, createFactory) == 8);
static_assert(sizeof(AuralisOutputFactoryApi) == 56 &&
              offsetof(AuralisOutputFactoryApi, lastError) == 48);
static_assert(AURALIS_OUTPUT_BACKEND_API_MIN_SIZE == 80 &&
              offsetof(AuralisOutputBackendApi, lastError) == 72);
// T-143 在後端表最後加了 deviceCaps（向後相容地加欄位，ABI 版本不升；第一版的 80 位元組不變）
static_assert(offsetof(AuralisOutputBackendApi, deviceCaps) == 80 &&
              sizeof(AuralisOutputBackendApi) == 88);
static_assert(sizeof(AuralisProcessResult) == 24 && offsetof(AuralisProcessResult, consumed) == 8);
static_assert(AURALIS_DEVICE_CAPS_MIN_SIZE == 24 && offsetof(AuralisDeviceCaps, rates) == 8);
// T-151 在裝置能力最後加了 dsdRates／dsdRateCount（向後相容地加欄位，第一版的 24 位元組不變）
static_assert(offsetof(AuralisDeviceCaps, dsdRates) == 24 &&
              offsetof(AuralisDeviceCaps, dsdRateCount) == 32 && sizeof(AuralisDeviceCaps) == 40);
static_assert(AURALIS_RATE_CONVERTER_API_MIN_SIZE == 72 &&
              offsetof(AuralisRateConverterApi, outputFormat) == 8 &&
              offsetof(AuralisRateConverterApi, lastError) == 64);
// T-160 在轉換表最後加了 statusMessage（向後相容地加欄位，第一版的 72 位元組不變）
static_assert(offsetof(AuralisRateConverterApi, statusMessage) == 72 &&
              sizeof(AuralisRateConverterApi) == 80);
static_assert(sizeof(AuralisDspProcessorApi) == 48);
static_assert(sizeof(AuralisDspPluginApi) == 24);

// 第一版的最小大小就是目前的大小（之後加欄位時 sizeof 變大、MIN_SIZE 不變）
static_assert(AURALIS_PLUGIN_INFO_MIN_SIZE == sizeof(AuralisPluginInfo));
static_assert(AURALIS_OUTPUT_PLUGIN_API_MIN_SIZE == sizeof(AuralisOutputPluginApi));
static_assert(AURALIS_DSP_PLUGIN_API_MIN_SIZE == sizeof(AuralisDspPluginApi));

/// 模擬「之後的版本在最後加了一個欄位」的結構：舊主程式只認得前面的欄位。
struct FutureInfo {
    AuralisPluginInfo v1;
    const char* added;
};

} // namespace

TEST_CASE("AC-20-0：外掛 SDK 的 ABI 版本是 2，類型字串和 plugin.json 的 type 相同") {
    CHECK(AURALIS_SDK_ABI_VERSION == 2u);
    CHECK(std::string_view(AURALIS_PLUGIN_TYPE_OUTPUT) == "output");
    CHECK(std::string_view(AURALIS_PLUGIN_TYPE_DSP) == "dsp");
    CHECK(std::string_view(AURALIS_PLUGIN_ENTRY2_NAME) == "auralis_plugin_entry2");
}

TEST_CASE("AC-20-0：structSize 比主程式小的舊版結構，後面的欄位當成沒有") {
    AuralisPluginInfo info{sizeof(AuralisPluginInfo), AURALIS_SDK_ABI_VERSION, "x", "dsp", nullptr};
    CHECK(AURALIS_HAS_FIELD(&info, AuralisPluginInfo, capability));

    info.structSize = static_cast<uint32_t>(AURALIS_SIZE_THROUGH(AuralisPluginInfo, type));
    CHECK(AURALIS_HAS_FIELD(&info, AuralisPluginInfo, type));
    CHECK_FALSE(AURALIS_HAS_FIELD(&info, AuralisPluginInfo, capability));
    CHECK(info.structSize < AURALIS_PLUGIN_INFO_MIN_SIZE); // 比第一版還小：整個拒絕

    // 欄位只涵蓋一半也不算有
    info.structSize = static_cast<uint32_t>(offsetof(AuralisPluginInfo, capability) + 4);
    CHECK_FALSE(AURALIS_HAS_FIELD(&info, AuralisPluginInfo, capability));

    const AuralisPluginInfo* none = nullptr;
    CHECK_FALSE(AURALIS_HAS_FIELD(none, AuralisPluginInfo, id));
}

TEST_CASE("AC-20-0：ABI 2 第一版的後端表（沒有 deviceCaps）照樣夠大，只是 deviceCaps 當成沒有") {
    AuralisOutputBackendApi api{};
    api.structSize = AURALIS_OUTPUT_BACKEND_API_MIN_SIZE;
    CHECK(AURALIS_HAS_FIELD(&api, AuralisOutputBackendApi, lastError));
    CHECK_FALSE(AURALIS_HAS_FIELD(&api, AuralisOutputBackendApi, deviceCaps));
    api.structSize = sizeof(AuralisOutputBackendApi);
    CHECK(AURALIS_HAS_FIELD(&api, AuralisOutputBackendApi, deviceCaps));
}

TEST_CASE("AC-28-4：第一版的裝置能力（沒有 dsdRates）照樣夠大，只是 DSD 速率當成沒有") {
    const uint32_t rates[] = {44100, 176400};
    const uint32_t dsd[] = {2822400};
    AuralisDeviceCaps caps{AURALIS_DEVICE_CAPS_MIN_SIZE, rates, 2u, 24u, 0u, dsd, 1u};
    CHECK(caps.structSize >= AURALIS_DEVICE_CAPS_MIN_SIZE);
    CHECK(AURALIS_HAS_FIELD(&caps, AuralisDeviceCaps, maxBits));
    CHECK_FALSE(AURALIS_HAS_FIELD(&caps, AuralisDeviceCaps, dsdRates));
    CHECK_FALSE(AURALIS_HAS_FIELD(&caps, AuralisDeviceCaps, dsdRateCount));
    caps.structSize = sizeof(AuralisDeviceCaps);
    CHECK(AURALIS_HAS_FIELD(&caps, AuralisDeviceCaps, dsdRateCount));
}

TEST_CASE("AC-20-0：structSize 比主程式大的新版結構，主程式照舊讀認得的欄位") {
    FutureInfo future{};
    future.v1 = {sizeof(FutureInfo), AURALIS_SDK_ABI_VERSION, "x", "output", nullptr};
    future.added = "新欄位";
    const AuralisPluginInfo* seen = &future.v1;
    CHECK(seen->structSize >= AURALIS_PLUGIN_INFO_MIN_SIZE);
    CHECK(AURALIS_HAS_FIELD(seen, AuralisPluginInfo, capability));
    CHECK(std::string_view(seen->type) == "output");
}

TEST_CASE("AC-20-0：錯誤碼成功是 0、失敗都是互不相同的負值") {
    const AuralisResult codes[] = {AURALIS_ERR_FAILED,      AURALIS_ERR_INVALID_ARGUMENT,
                                   AURALIS_ERR_UNSUPPORTED, AURALIS_ERR_FORMAT_NOT_SUPPORTED,
                                   AURALIS_ERR_DEVICE_BUSY, AURALIS_ERR_DEVICE_LOST,
                                   AURALIS_ERR_NOT_FOUND,   AURALIS_ERR_OUT_OF_MEMORY,
                                   AURALIS_ERR_EXCEPTION,   AURALIS_ERR_BUFFER_TOO_SMALL,
                                   AURALIS_ERR_BAD_STATE};
    CHECK(AURALIS_OK == 0);
    for (std::size_t i = 0; i < std::size(codes); ++i) {
        CHECK(codes[i] < 0);
        for (std::size_t j = i + 1; j < std::size(codes); ++j) {
            CHECK(codes[i] != codes[j]);
        }
    }
}
