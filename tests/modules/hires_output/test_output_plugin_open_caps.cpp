// OUT 的外掛轉接層記住裝置能力的時機（T-158，AC-28-4、AC-20-1）：外掛只在裝置開著時知道能力
// （ASIO 不為了問能力另外 init 驅動）。轉接層每次開成功就記下這個裝置的能力，所以升頻關著時
// 開過的裝置，之後打開升頻、裝置關著時也問得到（不然要等引擎在開著時問過一次）。
#include "output_plugin_api.h"

#include "audio/processor_chain_impl.h"
#include "engine_helpers.h"
#include "fake_dsd_converter.h"
#include "signal_writer.h"

#include <auralis/rate_converter.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <vector>

using auralis::AudioFormat;
using auralis::DeviceCaps;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::cd;
using auralis::test::FakeDsdConverter;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::PassthroughDsdSink;
using namespace auralis::mod::out;

namespace {

/// 像 ASIO 外掛：open 到 close 之間才回報能力；記下每次 open 要求的格式與 deviceCaps 被問的次數。
struct OpenCapsPlugin {
    bool open = false;
    std::vector<AuralisAudioFormat> opened;
    int capsCalls = 0;
} g_plugin;

std::array<uint32_t, 3> g_rates{44100, 88200, 176400};
std::array<uint32_t, 2> g_dsdRates{2822400, 5644800};
int g_object = 0;

void AURALIS_CALL fDestroy(AuralisOutputFactory*) {}
const char* AURALIS_CALL fName(AuralisOutputFactory*) {
    return "開了才知道";
}
const char* AURALIS_CALL fNote(AuralisOutputFactory*) {
    return "";
}
AuralisResult AURALIS_CALL fDevices(AuralisOutputFactory*, const AuralisOutputDevice** devices,
                                    uint32_t* count) {
    static const AuralisOutputDevice device{sizeof(AuralisOutputDevice), "dev-1", "裝置"};
    *devices = &device;
    *count = 1;
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL fCreate(AuralisOutputFactory*, const char*,
                                   AuralisOutputBackend** backend) {
    *backend = reinterpret_cast<AuralisOutputBackend*>(&g_object);
    return AURALIS_OK;
}
const char* AURALIS_CALL fLastError(AuralisOutputFactory*) {
    return "";
}
void AURALIS_CALL bDestroy(AuralisOutputBackend*) {}
const char* AURALIS_CALL bName(AuralisOutputBackend*) {
    return "開了才知道";
}
AuralisResult AURALIS_CALL bOpen(AuralisOutputBackend*, const AuralisAudioFormat* requested,
                                 AuralisAudioFormat* actual) {
    g_plugin.opened.push_back(*requested);
    g_plugin.open = true;
    *actual = *requested;
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL bStart(AuralisOutputBackend*, const AuralisRenderSource*) {
    return AURALIS_OK;
}
void AURALIS_CALL bStop(AuralisOutputBackend*) {}
void AURALIS_CALL bClose(AuralisOutputBackend*) {
    g_plugin.open = false;
}
AuralisResult AURALIS_CALL bPlaybackError(AuralisOutputBackend*, const char**) {
    return AURALIS_OK;
}
const char* AURALIS_CALL bSignalChange(AuralisOutputBackend*) {
    return "";
}
const char* AURALIS_CALL bLastError(AuralisOutputBackend*) {
    return "";
}
AuralisResult AURALIS_CALL bDeviceCaps(AuralisOutputBackend*, uint16_t, AuralisDeviceCaps* caps) {
    ++g_plugin.capsCalls;
    caps->rates = g_plugin.open ? g_rates.data() : nullptr;
    caps->rateCount = g_plugin.open ? static_cast<uint32_t>(g_rates.size()) : 0;
    caps->maxBits = g_plugin.open ? 24 : 0;
    caps->dsdRates = g_plugin.open ? g_dsdRates.data() : nullptr;
    caps->dsdRateCount = g_plugin.open ? static_cast<uint32_t>(g_dsdRates.size()) : 0;
    return AURALIS_OK;
}
AuralisResult AURALIS_CALL createFactory(const AuralisOutputFactoryParams*,
                                         AuralisOutputFactory** factory) {
    *factory = reinterpret_cast<AuralisOutputFactory*>(&g_object);
    return AURALIS_OK;
}

const AuralisOutputFactoryApi kFactoryApi{
    sizeof(AuralisOutputFactoryApi), fDestroy, fName, fNote, fDevices, fCreate, fLastError};
const AuralisOutputBackendApi kBackendApi{sizeof(AuralisOutputBackendApi),
                                          bDestroy,
                                          bName,
                                          bOpen,
                                          bStart,
                                          bStop,
                                          bClose,
                                          bPlaybackError,
                                          bSignalChange,
                                          bLastError,
                                          bDeviceCaps};
const AuralisOutputPluginApi kApi{sizeof(AuralisOutputPluginApi), AURALIS_OUTPUT_NATIVE_DSD,
                                  createFactory, &kFactoryApi, &kBackendApi};

std::unique_ptr<auralis::IOutputBackend> createBackend() {
    auto factory = createPluginFactory(kApi, 0, {});
    REQUIRE(factory);
    auto created = factory.value()->create(QStringLiteral("dev-1"));
    REQUIRE(created);
    return std::move(created).value();
}

DeviceCaps capsOf(auralis::IOutputBackend& backend) {
    auto* source = dynamic_cast<auralis::DeviceCapsSource*>(&backend);
    REQUIRE(source != nullptr);
    return source->deviceCaps(2);
}

} // namespace

TEST_CASE("AC-28-4：轉接後端開成功就記下裝置能力，沒人在開著時問過，關了之後也問得到") {
    g_plugin = {};
    auto backend = createBackend();
    CHECK(capsOf(*backend) == DeviceCaps{}); // 還沒開過：不知道

    REQUIRE(backend->open(cd()));
    backend->close();
    DeviceCaps expected;
    expected.rates = {44100, 88200, 176400};
    expected.maxBits = 24;
    expected.dsdRates = {2822400, 5644800};
    CHECK(capsOf(*backend) == expected);
}

TEST_CASE("AC-28-4：升頻關著時開過裝置，之後打開 PCM 轉 DSD 第一次就以 DSD 開，不先開 PCM 再重開") {
    // T-153 的情況 B：ASIO 先以 44.1 kHz PCM 開著（沒有轉換器、引擎不問能力），再打開升頻
    g_plugin = {};
    auto backend = createBackend();
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    engine.setDsdSink(std::make_shared<PassthroughDsdSink>());
    const QByteArray pcm = makeNoise(cd(), 4410, 51);
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), pcm), *backend));
    engine.stop();
    REQUIRE(g_plugin.opened.size() == 1);

    // 轉換器只在能力裡有 DSD64 時才調變（不知道時不輸出 DSD）
    chain.setRateConverter(std::make_shared<FakeDsdConverter>(2822400));
    auto status = engine.play(std::make_unique<MemorySource>(cd(), pcm), *backend);
    REQUIRE(status.hasValue());
    engine.stop();
    CHECK(status.value().rate.state == auralis::RateConversionStatus::State::ToDsd);
    REQUIRE(g_plugin.opened.size() == 2);
    CHECK(g_plugin.opened[1].dsdRate == 2822400);
}
