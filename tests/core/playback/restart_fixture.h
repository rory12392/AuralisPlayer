// 從目前位置重開（T-250）的測試共用：一次要 100 毫秒、真實時間的假裝置，與三種重開的觸發。
// 只給測試的 .cpp include。
#pragma once

#include "output_fixture.h"

#include "../audio/fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>

namespace {

enum class Restart { Buffering, ConverterOn, ConverterError, ProcessorRedo };

struct RestartFixture : Fixture {
    /// source 空的時候播雜訊；第二首一律是雜訊。都是 20 秒：測試期間不會自己播完。
    explicit RestartFixture(Restart restart = Restart::Buffering, const QByteArray& source = {})
        : kind(restart) {
        const bool converting = kind == Restart::ConverterError || kind == Restart::ProcessorRedo;
        for (const char* id : {"a", "b"}) {
            device(id).speed = 1.0;
            device(id).periodFrames = converting ? 17640 : 4410; // 重開之前是 100 毫秒
            device(id).caps = auralis::test::capsTo192();
            device(id).continuityThreshold = 0.1;
        }
        if (converting) {
            processors.setRateConverter(converter);
        }
        first = add(QStringLiteral("first"), 20.0);
        second = add(QStringLiteral("second"), 20.0);
        if (!source.isEmpty()) {
            sourceFactory->tracks[first.path] = {cd(), source};
        }
        QObject::connect(&service, &PlaybackServiceImpl::engineInUseChanged, &service,
                         [this](bool inUse) { inUseChanges << inUse; });
    }

    void playTwo() {
        REQUIRE(service.switchOutput(choice("a")).hasValue());
        service.playFrom({first, second}, 0);
        REQUIRE(drive([&] { return service.positionMs() >= 300; }));
        REQUIRE(device("a").opens == 1);
    }

    /// 讓下一次輪詢看到要重開。
    void trigger() {
        switch (kind) {
        case Restart::Buffering:
            service.setBuffering(1000, 0);
            break;
        case Restart::ConverterOn:
            processors.setRateConverter(converter);
            break;
        case Restart::ConverterError:
            converter->failAfter = converter->processCalls.load();
            for (int i = 0; i < 5000 && !service.engine().rateConverterError(); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            REQUIRE(service.engine().rateConverterError().has_value());
            break;
        case Restart::ProcessorRedo:
            processors.requestRedo();
            break;
        }
    }

    /// 觸發重開並輪詢一次，回傳時舊的裝置還沒關；回傳從哪個位置重開。
    /// 不看時間：裝置要等 letClose() 才關得掉，poll() 有等的話回來時一定已經關了。
    qint64 restartInFlight() {
        trigger();
        device("a").holdClose = true;
        const auto begin = std::chrono::steady_clock::now();
        service.poll();
        const std::chrono::duration<double, std::milli> took =
            std::chrono::steady_clock::now() - begin;
        pollMs = took.count();
        checkStillFading();
        CHECK(service.state() == State::Playing);
        return service.positionMs();
    }
    /// 剛剛的操作沒有等淡出，新的裝置也還沒開。
    void checkStillFading() {
        CHECK(device("a").closes == 0);
        CHECK(device("a").opens == 1);
    }
    /// 讓舊的裝置關得掉；要等背景執行緒的操作（換輸出、關程式）之前呼叫。
    void letClose() { device("a").holdClose = false; }
    /// 放行並等重開做完。
    void finishRestart() {
        letClose();
        service.waitForStart();
    }

    const Restart kind;
    std::shared_ptr<auralis::test::FakeRateConverter> converter =
        std::make_shared<auralis::test::FakeRateConverter>(16, 176400);
    TrackRef first;
    TrackRef second;
    double pollMs = 0;
    /// engineInUseChanged 依序發出的值。
    QList<bool> inUseChanges;
};

using Changes = QList<bool>;

} // namespace
