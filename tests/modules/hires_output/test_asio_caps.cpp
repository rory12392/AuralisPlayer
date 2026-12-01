// ASIO 後端回報裝置能力（T-143，AC-20-1）：只回報這次 open 時已初始化的驅動能接受的 PCM 取樣率
// 與位元數；沒開啟時回空的（不知道），不為了問能力另外載入驅動或 init（Holo 驅動後開的會接手）。
#include "asio_backend.h"
#include "dop_test_helpers.h"
#include "fake_asio.h"

#include <auralis/rate_converter.h>

#include <catch2/catch_test_macros.hpp>

using auralis::AudioFormat;
using auralis::DeviceCaps;
using auralis::DeviceCapsSource;
using auralis::mod::out::AsioBackend;
using auralis::test::FakeAsio;
using auralis::test::FakeAsioDrivers;
using namespace auralis::test;
using namespace std::chrono_literals;

namespace {

struct Rig {
    FakeAsio fake;
    std::shared_ptr<FakeAsioDrivers> drivers = std::make_shared<FakeAsioDrivers>();
    Rig() {
        drivers->driver = &fake;
        drivers->entries = {{QStringLiteral("{0B2C0F3E-1111-2222-3333-444455556666}"),
                             QStringLiteral("假的 ASIO")}};
        fake.preferredFrames = 512;
    }
    std::unique_ptr<AsioBackend> backend() {
        return std::make_unique<AsioBackend>(drivers, drivers->entries.first(), 0, 1000ms);
    }
};

AudioFormat pcm(quint32 rate, quint16 bits) {
    AudioFormat format;
    format.rate = rate;
    format.bits = bits;
    format.container = bits == 16 ? 16 : 32;
    format.channels = 2;
    return format;
}

DeviceCaps capsOf(AsioBackend& backend) {
    DeviceCapsSource& source = backend;
    return source.deviceCaps(2);
}

} // namespace

TEST_CASE("AC-20-1：ASIO 沒開啟時回報不知道，也不為了問能力載入驅動") {
    Rig rig;
    auto backend = rig.backend();
    CHECK(capsOf(*backend) == DeviceCaps{});
    // 沒有建立驅動物件、沒有在任何執行緒呼叫驅動
    CHECK(rig.fake.controlThreads.empty());
    CHECK(rig.fake.releases == 0);
}

TEST_CASE("AC-20-1：ASIO 開啟中回報驅動接受的 PCM 取樣率（44.1–768 kHz）與位元數，關了就不知道") {
    Rig rig;
    rig.fake.unsupportedRates = {352800, 705600, 768000};
    auto backend = rig.backend();
    REQUIRE(backend->open(pcm(44100, 16)).hasValue());
    DeviceCaps expected;
    expected.rates = {44100, 48000, 88200, 96000, 176400, 192000, 384000};
    expected.maxBits = 32; // ASIOSTInt32LSB
    // 原生 DSD 的位元率（T-157）
    expected.dsdRates = {2822400, 5644800, 11289600, 22579200};
    CHECK(capsOf(*backend) == expected);
    // 問能力不另外 init 或建立驅動：整個開啟期間只載入一次（關閉時 Release 一次）
    backend->close();
    CHECK(rig.fake.releases == 1);
    CHECK(capsOf(*backend) == DeviceCaps{});
}

TEST_CASE("AC-20-1：ASIO 驅動是 24 位元時能力的位元數是 24；原生 DSD 開啟時仍回報 PCM 的能力") {
    Rig rig;
    rig.fake.sampleType = ASIOSTInt24LSB;
    auto backend = rig.backend();
    REQUIRE(backend->open(pcm(96000, 24)).hasValue());
    CHECK(capsOf(*backend).maxBits == 24);
    backend->close();

    Rig dsd;
    auto native = dsd.backend();
    REQUIRE(native->open(dsdAudio(2822400)).hasValue());
    REQUIRE(native->dsdPath() == AsioBackend::DsdPath::Native);
    const DeviceCaps caps = capsOf(*native);
    CHECK(caps.rates.size() == 10);
    CHECK(caps.rates.constLast() == 768000);
    CHECK(caps.maxBits == 32);
    native->close();
}

TEST_CASE("AC-28-4：ASIO 開啟中回報原生 DSD 設得上的位元率，問完切回 PCM，不另外 init") {
    Rig rig;
    // canSampleRate 不受這個影響（PCM 狀態照樣回 OK）：只看 DSD 狀態的 setSampleRate
    rig.fake.unsupportedDsdRates = {22579200};
    auto backend = rig.backend();
    REQUIRE(backend->open(pcm(44100, 16)).hasValue());
    CHECK(capsOf(*backend).dsdRates == QList<quint32>{2822400, 5644800, 11289600});
    CHECK(rig.fake.ioFormats == std::vector<long>{kASIODSDFormat, kASIOPCMFormat});
    CHECK_FALSE(rig.fake.createdDsd); // 這首 PCM 照常以 PCM 建立緩衝
    CHECK(rig.fake.createdRate == 44100);
    CHECK(rig.fake.releases == 0);
    backend->close();
    CHECK(capsOf(*backend) == DeviceCaps{});
}

TEST_CASE("AC-28-4：驅動不接受切到 DSD、或切了聲道格式不是 DSDInt8MSB1 時原生 DSD 位元率是不知道") {
    for (const bool channelTypeOnly : {false, true}) {
        Rig rig;
        rig.fake.dsdSupported = channelTypeOnly;
        rig.fake.dsdChannelType = false;
        auto backend = rig.backend();
        REQUIRE(backend->open(pcm(44100, 16)).hasValue());
        const DeviceCaps caps = capsOf(*backend);
        CHECK(caps.dsdRates.isEmpty());
        CHECK(caps.rates.size() == 10); // PCM 的能力照常
        CHECK_FALSE(rig.fake.dsdIo);
        CHECK_FALSE(rig.fake.createdDsd);
        backend->close();
    }
}

TEST_CASE("AC-20-1：ASIO 開啟失敗時回報不知道") {
    Rig rig;
    rig.fake.unsupportedRates = {44100};
    auto backend = rig.backend();
    REQUIRE_FALSE(backend->open(pcm(44100, 16)).hasValue());
    CHECK(capsOf(*backend) == DeviceCaps{});
}
