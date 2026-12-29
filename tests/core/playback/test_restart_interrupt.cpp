// 重開前的淡出還在背景執行緒做的時候，使用者又操作（T-250）：UI 不等，最後的狀態、位置與
// 「引擎可能在用外掛」的訊號和淡出做完才操作時相同，而且舊的聲音一定淡出完才關裝置
// （取代重開的那個要求也要先淡出）。重開本身失敗時的行為不變。
#include "restart_fixture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace {

/// 開 failPath 時回錯，其他照常。
class FailingFactory final : public auralis::ISourceFactory {
public:
    explicit FailingFactory(std::shared_ptr<MemoryFactory> inner) : m_inner(std::move(inner)) {}
    QString name() const override { return QStringLiteral("會壞的記憶體"); }
    QStringList extensions() const override { return m_inner->extensions(); }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>> open(const QString& path) override {
        if (failing && path == failPath) {
            return auralis::Error{QStringLiteral("檔案不見了"), 0, QStringLiteral("open")};
        }
        return m_inner->open(path);
    }
    QString failPath;
    std::atomic<bool> failing{false};

private:
    std::shared_ptr<MemoryFactory> m_inner;
};

} // namespace

TEST_CASE("AC-32-2：重開前的淡出途中按暫停，立刻變暫停，淡完才關裝置；繼續時從原位置播") {
    RestartFixture f;
    f.playTwo();
    const qint64 at = f.restartInFlight();
    f.service.pause();
    f.checkStillFading();
    CHECK(f.service.state() == State::Paused);
    CHECK(f.service.positionMs() == at);
    CHECK(f.inUseChanges == Changes{true}); // 引擎還沒停好

    f.finishRestart();
    CHECK(f.service.state() == State::Paused);
    CHECK(f.service.positionMs() == at);
    CHECK(f.device("a").closes == 1);
    CHECK(f.device("a").opens == 1); // 沒有重開
    CHECK(f.device("a").loudCloses == 0);
    CHECK(f.inUseChanges == Changes{true, false});

    f.service.play();
    f.service.waitForStart();
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.positionMs() == at);
    CHECK(f.service.snapshot().bufferFullMs > 1000); // 用的是新的設定
    CHECK(f.inUseChanges == Changes{true, false, true});
}

TEST_CASE("AC-32-2：重開前的淡出途中按暫停又馬上繼續，仍然先淡出才重開") {
    RestartFixture f;
    f.playTwo();
    const qint64 at = f.restartInFlight();
    f.service.pause();
    f.service.play();
    f.checkStillFading();
    f.finishRestart();
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.positionMs() == at);
    CHECK(f.device("a").opens == 2);
    CHECK(f.device("a").loudCloses == 0);
    CHECK(f.inUseChanges == Changes{true});
}

TEST_CASE("AC-32-2：重開前的淡出途中按停止，立刻變停止，淡完才關裝置，不重開") {
    RestartFixture f;
    f.playTwo();
    f.restartInFlight();
    f.service.stop();
    f.checkStillFading();
    CHECK(f.service.state() == State::Stopped);
    CHECK(f.service.positionMs() == 0);
    CHECK(f.service.outputStatus() == OutputStatus{});
    CHECK(f.inUseChanges == Changes{true});

    f.finishRestart();
    CHECK(f.service.state() == State::Stopped);
    CHECK(f.device("a").closes == 1);
    CHECK(f.device("a").opens == 1);
    CHECK(f.device("a").loudCloses == 0);
    CHECK(f.inUseChanges == Changes{true, false});
}

TEST_CASE("AC-32-2：重開前的淡出途中按下一首，淡完直接開下一首，不先重開原本那首") {
    RestartFixture f;
    f.playTwo();
    f.restartInFlight();
    QSignalSpy started(&f.service, &PlaybackServiceImpl::playStarted);
    f.service.next();
    f.checkStillFading();
    f.finishRestart();
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.currentIndex() == 1);
    CHECK(f.service.positionMs() == 0);
    CHECK(f.device("a").opens == 2);
    CHECK(f.device("a").loudCloses == 0);
    REQUIRE(started.size() == 1);
    CHECK_FALSE(started.at(0).at(0).toBool());
    CHECK(f.inUseChanges == Changes{true});
}

TEST_CASE("AC-32-2：重開前的淡出途中跳轉，淡完從新位置開") {
    RestartFixture f;
    f.playTwo();
    f.restartInFlight();
    f.service.seek(5000);
    f.checkStillFading();
    f.finishRestart();
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.currentIndex() == 0);
    CHECK(f.service.positionMs() == 5000);
    CHECK(f.device("a").opens == 2);
    CHECK(f.device("a").loudCloses == 0);
    CHECK(f.inUseChanges == Changes{true});
}

TEST_CASE("AC-32-2：重開前的淡出途中換輸出，舊裝置淡完才關，新裝置從原位置繼續") {
    RestartFixture f;
    f.playTwo();
    const qint64 at = f.restartInFlight();
    f.letClose();
    REQUIRE(f.service.switchOutput(f.choice("b")).hasValue());
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.positionMs() == at);
    CHECK(f.service.currentIndex() == 0);
    CHECK(f.device("a").closes == 1);
    CHECK(f.device("a").opens == 1);
    CHECK(f.device("a").loudCloses == 0);
    CHECK(f.device("b").opens == 1);
    // 開始中換輸出：中間引擎真的停過
    CHECK(f.inUseChanges == Changes{true, false, true});
}

TEST_CASE("AC-32-2：重開前的淡出途中關程式，淡完就結束，不重開") {
    auto f = std::make_unique<RestartFixture>();
    f->playTwo();
    f->restartInFlight();
    const auto factory = f->factory;
    // 等背景執行緒拿走要求、淡完、停在關裝置那裡（還沒開始的淡出在關程式時會丟掉）
    for (int i = 0; i < 20000 && !f->device("a").closing; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(f->device("a").closing);
    f->checkStillFading();
    f->letClose();
    f.reset();
    const DeviceState& device = *factory->states.at(QStringLiteral("a"));
    CHECK(device.closes == 1);
    CHECK(device.opens == 1);
    CHECK(device.loudCloses == 0);
}

TEST_CASE("AC-32-2：重開前的淡出途中狀態照舊；改音量只換音量那一項") {
    RestartFixture f;
    f.playTwo();
    const OutputStatus before = f.service.outputStatus();
    REQUIRE(before.bitPerfect);
    f.restartInFlight();
    const auto frozen = f.service.snapshot();
    CHECK(frozen.bufferMs >= 0);
    CHECK(f.service.outputStatus() == before);
    f.service.setVolume(50);
    CHECK(f.service.outputStatus().deviceFormat == before.deviceFormat);
    CHECK(f.service.outputStatus().reasons == QStringList{QStringLiteral("音量 50%")});
    CHECK(f.service.snapshot().bufferMs == frozen.bufferMs);
    CHECK(f.service.snapshot().playedMs == frozen.playedMs);
    f.checkStillFading();
    f.finishRestart();
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.outputStatus().reasons == QStringList{QStringLiteral("音量 50%")});
    CHECK(f.device("a").loudCloses == 0);
}

TEST_CASE("AC-21-6：因處理器的重開被取代後，一般的開始播放不算進兩次重開的間隔") {
    const bool paused = GENERATE(true, false);
    CAPTURE(paused);
    RestartFixture f(Restart::ProcessorRedo);
    f.playTwo();
    f.restartInFlight();
    if (paused) {
        f.service.pause();
        f.finishRestart();
        f.service.play();
        f.service.waitForStart();
    } else {
        f.service.next();
        f.finishRestart();
    }
    REQUIRE(f.service.state() == State::Playing);
    REQUIRE(f.device("a").opens == 2);
    // 剛開始播就改設定，馬上重開。電腦慢到超過 0.25 秒時只會少抓到錯，不會誤報
    f.processors.requestRedo();
    f.service.poll();
    f.service.waitForStart();
    CHECK(f.device("a").opens == 3);
}

TEST_CASE("AC-02-4：重開時裝置被佔用，淡完才停止並留下原因與位置") {
    RestartFixture f;
    f.playTwo();
    f.device("a").busy = true;
    const qint64 at = f.restartInFlight();
    f.finishRestart();
    CHECK(f.service.state() == State::Stopped);
    CHECK(f.service.positionMs() == at);
    CHECK(f.service.outputStatus().error == QStringLiteral("裝置被其他程式使用中"));
    CHECK(f.device("a").loudCloses == 0);
    CHECK(f.inUseChanges == Changes{true, false});
}

TEST_CASE("AC-01-3：重開時檔案開不了，淡完才跳到下一首") {
    RestartFixture f;
    auto failing = std::make_shared<FailingFactory>(f.sourceFactory);
    failing->failPath = f.first.path;
    f.sources.add(failing); // 後註冊的優先
    f.playTwo();
    QSignalSpy skipped(&f.service, &PlaybackService::trackSkipped);
    failing->failing = true;
    f.restartInFlight();
    f.finishRestart();
    REQUIRE(skipped.size() == 1);
    CHECK(skipped.at(0).at(1).toString() == QStringLiteral("檔案不見了"));
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.currentIndex() == 1);
    CHECK(f.service.positionMs() == 0);
    CHECK(f.device("a").loudCloses == 0);
    CHECK(f.inUseChanges == Changes{true});
}
