// --self-check --probe-output 列出 ASIO 的原生 DSD 速率（T-195，M-09 審查 D5）：ASIO 的能力要開了
// 才知道，所以探測對每個 ASIO 驅動開一次（只問、不播），問完切回 PCM 並關閉。用假的 ASIO 驅動。
#include "asio_backend_factory.h"
#include "fake_asio.h"
#include "self_check.h"

#include "audio/output_registry_impl.h"

#include <QJsonArray>
#include <QJsonObject>

#include <catch2/catch_test_macros.hpp>

using auralis::core::OutputRegistryImpl;
using auralis::mod::out::AsioBackendFactory;
using auralis::test::FakeAsio;
using auralis::test::FakeAsioDrivers;

namespace {

struct Rig {
    FakeAsio fake;
    std::shared_ptr<FakeAsioDrivers> drivers = std::make_shared<FakeAsioDrivers>();
    OutputRegistryImpl registry{false};
    Rig() {
        drivers->driver = &fake;
        drivers->entries = {{QStringLiteral("{0B2C0F3E-1111-2222-3333-444455556666}"),
                             QStringLiteral("假的 ASIO")}};
        fake.preferredFrames = 512;
        registry.add(std::make_shared<AsioBackendFactory>(drivers, 0, nullptr));
    }
    /// ASIO 路徑的第一個裝置；沒有時空物件。
    QJsonObject asioDevice() const {
        for (const auto& path : auralis::app::probeOutputs(registry)) {
            const QJsonObject object = path.toObject();
            if (object.value(QStringLiteral("path")).toString() == QStringLiteral("ASIO")) {
                return object.value(QStringLiteral("devices")).toArray().first().toObject();
            }
        }
        return {};
    }
};

} // namespace

TEST_CASE("AC-04-4：--probe-output 對 ASIO 驅動開一次，列出原生 DSD 速率（每個速率一行），問完切回 "
          "PCM 並關閉") {
    Rig rig;
    rig.fake.unsupportedDsdRates = {22579200};
    const QJsonObject device = rig.asioDevice();
    CHECK(device.value(QStringLiteral("name")).toString() == QStringLiteral("假的 ASIO"));
    const QJsonArray expected{QStringLiteral("DSD64 2822400 Hz"),
                              QStringLiteral("DSD128 5644800 Hz"),
                              QStringLiteral("DSD256 11289600 Hz")};
    CHECK(device.value(QStringLiteral("nativeDsdRates")).toArray() == expected);
    CHECK_FALSE(device.contains(QStringLiteral("error")));
    // 只問不播：沒有開始送資料；關閉後驅動是 PCM、緩衝已釋放、物件已放掉
    CHECK_FALSE(rig.fake.started);
    REQUIRE_FALSE(rig.fake.captured.empty()); // 開過一次：建立過緩衝
    CHECK(rig.fake.captured.front().empty());
    CHECK_FALSE(rig.fake.dsdIo);
    CHECK_FALSE(rig.fake.buffersAlive);
    CHECK(rig.fake.releases == 1);
}

TEST_CASE("AC-03-0：--probe-output 的 ASIO 驅動不接受原生 DSD 時列空的，開不起來時寫 error") {
    SECTION("不接受原生 DSD") {
        Rig rig;
        rig.fake.dsdSupported = false;
        const QJsonObject device = rig.asioDevice();
        CHECK(device.value(QStringLiteral("nativeDsdRates")).toArray().isEmpty());
        CHECK(device.contains(QStringLiteral("nativeDsdRates")));
    }
    SECTION("驅動 init 失敗") {
        Rig rig;
        rig.fake.initOk = false;
        const QJsonObject device = rig.asioDevice();
        CHECK_FALSE(device.contains(QStringLiteral("nativeDsdRates")));
        CHECK(
            device.value(QStringLiteral("error")).toString().contains(QStringLiteral("無法啟動")));
    }
}

TEST_CASE("AC-03-1：沒有安裝 ASIO 驅動時 --probe-output 照舊不列 ASIO 裝置") {
    Rig rig;
    rig.drivers->entries.clear();
    bool sawAsio = false;
    for (const auto& path : auralis::app::probeOutputs(rig.registry)) {
        const QJsonObject object = path.toObject();
        if (object.value(QStringLiteral("path")).toString() == QStringLiteral("ASIO")) {
            sawAsio = true;
            CHECK(object.value(QStringLiteral("devices")).toArray().isEmpty());
        }
    }
    CHECK(sawAsio);
    CHECK(rig.fake.controlThreads.empty());
}
