// WASAPI 的裝置緩衝（AC-32-2，T-221）：設定是 0（裝置預設）時的呼叫順序與參數不變。
// 用假的 IAudioClient，不開實體裝置。
#include "engine_helpers.h"
#include "fake_wasapi.h"
#include "signal_writer.h"

#include "audio/wasapi_backend.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <vector>

using auralis::OutputErrorKind;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::core::WasapiBackend;
using auralis::core::WasapiMode;
using auralis::test::cd;
using auralis::test::FakeDevice;
using auralis::test::FakeEndpoints;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::waitFinished;
using Catch::Approx;

namespace {

struct Rig {
    explicit Rig(WasapiMode mode = WasapiMode::Exclusive)
        : device(std::make_shared<FakeDevice>()),
          backend(mode, std::make_shared<FakeEndpoints>(device), device->id) {}

    std::shared_ptr<FakeDevice> device;
    WasapiBackend backend;
};

QString initCall(qint64 period) {
    return QStringLiteral("Initialize 模式=1 旗標=40000 長度=%1 週期=%1").arg(period);
}

const QString kInitDefault = initCall(100000);

} // namespace

TEST_CASE("AC-32-2：裝置緩衝是裝置預設時，對 WASAPI 的呼叫順序與參數和 v1.4 完全相同") {
    // 預期的清單先在 v1.4 的後端上跑過一次確認
    Rig rig;
    std::vector<QString> expected;
    SECTION("一次就開好") {
        expected = {QStringLiteral("activate"),
                    QStringLiteral("IsFormatSupported"),
                    QStringLiteral("GetDevicePeriod（只問預設）"),
                    kInitDefault,
                    QStringLiteral("SetEventHandle"),
                    QStringLiteral("GetBufferSize"),
                    QStringLiteral("GetService"),
                    QStringLiteral("Start")};
    }
    SECTION("緩衝沒對齊而重試") {
        rig.device->alignedFrames = 448;
        expected = {QStringLiteral("activate"),
                    QStringLiteral("IsFormatSupported"),
                    QStringLiteral("GetDevicePeriod（只問預設）"),
                    kInitDefault,
                    QStringLiteral("GetBufferSize"),
                    QStringLiteral("activate"),
                    initCall(101587),
                    QStringLiteral("SetEventHandle"),
                    QStringLiteral("GetBufferSize"),
                    QStringLiteral("GetService"),
                    QStringLiteral("Start")};
    }
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 4410, 1)), rig.backend)
                .hasValue());
    REQUIRE(waitFinished(engine));
    CHECK(rig.device->calls == expected);
}

TEST_CASE("AC-32-2：裝置預設開不了時直接回報，不多試一次") {
    Rig rig;
    rig.device->periodResult = [](REFERENCE_TIME) {
        return AUDCLNT_E_BUFFER_SIZE_ERROR;
    };
    CHECK_FALSE(rig.backend.open(cd()).hasValue());
    CHECK(rig.device->calls ==
          std::vector<QString>{QStringLiteral("activate"), QStringLiteral("IsFormatSupported"),
                               QStringLiteral("GetDevicePeriod（只問預設）"), kInitDefault});
}

TEST_CASE("AC-32-2：獨占的裝置緩衝 20／50／100 毫秒：以那個長度初始化，回報實際長度") {
    const int wanted = GENERATE(20, 50, 100);
    CAPTURE(wanted);
    Rig rig;
    CHECK(rig.backend.bufferMs() == -1);
    CHECK(rig.backend.setDeviceBufferMs(wanted));
    REQUIRE(rig.backend.open(cd()).hasValue());
    CHECK(rig.device->calls ==
          std::vector<QString>{QStringLiteral("activate"), QStringLiteral("IsFormatSupported"),
                               QStringLiteral("GetDevicePeriod（預設與最小）"),
                               initCall(wanted * 10000), QStringLiteral("SetEventHandle"),
                               QStringLiteral("GetBufferSize"), QStringLiteral("GetService")});
    CHECK(rig.backend.bufferMs() == Approx(wanted));
    CHECK_FALSE(rig.backend.bufferFellBack());
    rig.backend.close();
    CHECK(rig.backend.bufferMs() == -1);
}

TEST_CASE("AC-32-2：要求的長度比裝置的最小週期短時用最小週期，不算退回") {
    Rig rig;
    rig.device->minimumPeriod = 300000;
    rig.backend.setDeviceBufferMs(20);
    REQUIRE(rig.backend.open(cd()).hasValue());
    CHECK(rig.device->periods == std::vector<REFERENCE_TIME>{300000});
    CHECK(rig.backend.bufferMs() == Approx(30.0));
    CHECK_FALSE(rig.backend.bufferFellBack());
}

TEST_CASE("AC-32-2：要求的長度沒對齊時，以對齊後的週期重試一次，不算退回") {
    Rig rig;
    rig.device->alignedFrames = 896; // 20 毫秒是 882 框
    rig.backend.setDeviceBufferMs(20);
    REQUIRE(rig.backend.open(cd()).hasValue());
    CHECK(rig.device->periods == std::vector<REFERENCE_TIME>{200000, 203175});
    CHECK(rig.device->activations == 2);
    CHECK(rig.backend.bufferMs() == Approx(896 * 1000.0 / 44100));
    CHECK_FALSE(rig.backend.bufferFellBack());
}

TEST_CASE("AC-32-2：裝置不接受要求的長度時退回裝置預設並回報；下一次開啟再試一次") {
    Rig rig;
    const bool alignDefault = GENERATE(false, true);
    CAPTURE(alignDefault);
    rig.device->alignedFrames = 0;
    rig.device->periodResult = [&rig, alignDefault](REFERENCE_TIME period) -> HRESULT {
        if (period > 200000) {
            return AUDCLNT_E_BUFFER_SIZE_ERROR;
        }
        if (alignDefault && period == 100000) {
            // 退回的預設週期也可能沒對齊
            rig.device->alignmentReported = true;
            rig.device->alignedFrames = 448;
            return AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED;
        }
        return S_OK;
    };
    rig.backend.setDeviceBufferMs(100);
    REQUIRE(rig.backend.open(cd()).hasValue());
    const std::vector<REFERENCE_TIME> once =
        alignDefault ? std::vector<REFERENCE_TIME>{1000000, 100000, 101587}
                     : std::vector<REFERENCE_TIME>{1000000, 100000};
    CHECK(rig.device->periods == once);
    CHECK(rig.device->activations == static_cast<int>(once.size()));
    CHECK(rig.backend.bufferFellBack());
    CHECK(rig.backend.bufferMs() == Approx(alignDefault ? 448 * 1000.0 / 44100 : 10.0));
    CHECK(rig.backend.lastErrorKind() == OutputErrorKind::Other);

    // 不記住退回：同一個後端再開時照要求的長度再試
    REQUIRE(rig.backend.open(cd()).hasValue());
    REQUIRE(rig.device->periods.size() == once.size() * 2);
    CHECK(rig.device->periods[once.size()] == 1000000);
    CHECK(rig.backend.bufferFellBack());

    // 改回裝置預設就不是退回
    rig.backend.setDeviceBufferMs(0);
    REQUIRE(rig.backend.open(cd()).hasValue());
    CHECK_FALSE(rig.backend.bufferFellBack());
}

TEST_CASE("AC-32-2：和緩衝長度無關的錯誤不退回重試，照原本的種類回報") {
    const auto [error, kind] = GENERATE(table<HRESULT, OutputErrorKind>(
        {{AUDCLNT_E_DEVICE_IN_USE, OutputErrorKind::DeviceBusy},
         {AUDCLNT_E_DEVICE_INVALIDATED, OutputErrorKind::DeviceLost},
         {AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED, OutputErrorKind::Other},
         {AUDCLNT_E_UNSUPPORTED_FORMAT, OutputErrorKind::FormatNotSupported}}));
    CAPTURE(error);
    Rig rig;
    rig.device->initResult = error;
    rig.backend.setDeviceBufferMs(50);
    CHECK_FALSE(rig.backend.open(cd()).hasValue());
    CHECK(rig.device->periods == std::vector<REFERENCE_TIME>{500000});
    CHECK(rig.backend.lastErrorKind() == kind);
    CHECK_FALSE(rig.backend.bufferFellBack());
}

TEST_CASE("AC-32-2：共享模式不照裝置緩衝的設定，參數不變，回報實際長度") {
    Rig rig(WasapiMode::Shared);
    CHECK_FALSE(rig.backend.setDeviceBufferMs(100));
    REQUIRE(rig.backend.open(cd()).hasValue());
    CHECK(rig.device->calls ==
          std::vector<QString>{QStringLiteral("activate"),
                               QStringLiteral("Initialize 模式=0 旗標=88040000 長度=300000 週期=0"),
                               QStringLiteral("SetEventHandle"), QStringLiteral("GetBufferSize"),
                               QStringLiteral("GetService")});
    CHECK(rig.backend.bufferMs() == Approx(30.0));
    CHECK_FALSE(rig.backend.bufferFellBack());
}
