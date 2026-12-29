// 「引擎可能在用外掛」的訊號（AC-25-3，T-216）：主程式照它寫、刪播放中標記。外掛的後端啟動之前
// 一定已經是真；引擎停好才變假，而且每一條停下來的路徑都要變假（漏掉的話，下次啟動會誤把好的
// 外掛停用）；換首、跳過、重開裝置時維持真，不反覆刪掉再寫。
#include "gated_factory.h"
#include "watched_output.h"

#include "../audio/fake_rate_converter.h"
#include "plugins/plugin_crash_guard.h"

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QTemporaryDir>

using auralis::core::PluginCrashGuard;
using auralis::core::PluginMark;
using auralis::test::capsTo192;
using auralis::test::FakeRateConverter;

namespace {

/// 副檔名 .bad：一律開不了。
class BadFactory final : public auralis::ISourceFactory {
public:
    QString name() const override { return QStringLiteral("壞檔"); }
    QStringList extensions() const override { return {QStringLiteral("bad")}; }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>> open(const QString&) override {
        return auralis::Error{QStringLiteral("檔案損毀"), 0, QStringLiteral("open")};
    }
};

// Watch 要比 Fixture 的 service（裡面的後端、背景執行緒）活得久，所以是前面的基底
struct WatchHolder {
    Watch watch;
};

struct InUseFixture : WatchHolder, Fixture {
    InUseFixture() {
        sources.add(gate); // 後註冊的優先
        sources.add(std::make_shared<BadFactory>());
        outputs.add(std::make_shared<WatchedFactory>(*factory, watch));
        for (const char* id : {"a", "b"}) {
            device(id).speed = 1.0; // 曲目 60 秒：測試期間不會自己播完或預開下一首
            device(id).caps = capsTo192();
        }
        QObject::connect(&service, &PlaybackServiceImpl::engineInUseChanged, &service,
                         [this](bool inUse) {
                             watch.inUse = inUse;
                             changes << inUse;
                         });
        REQUIRE(service.switchOutput(watched("a")).hasValue());
        REQUIRE(changes.isEmpty()); // 只選輸出、沒有播
    }
    ~InUseFixture() { gate->released = true; } // 中途失敗時解構服務會等開檔

    static Choice watched(const char* id) {
        return {kWatchedPath, QString::fromLatin1(id), QString::fromLatin1(id)};
    }
    void waitOpening() {
        for (int i = 0; i < 5000 && !gate->opening.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(gate->opening.load());
    }
    void finishOpening() {
        gate->released = true;
        service.waitForStart();
    }
    /// 從停止開始播，回傳時 a 還卡在開檔。
    TrackRef openGated() {
        const TrackRef a = add("a", 60.0);
        gate->gatedPath = a.path;
        service.playFrom({a}, 0);
        waitOpening();
        return a;
    }
    /// 播 first，再按下一首；回傳時下一首還卡在開檔。
    void nextIntoGated() {
        const TrackRef first = add("first", 60.0);
        const TrackRef second = add("second", 60.0);
        gate->gatedPath = second.path;
        service.playFrom({first, second}, 0);
        service.waitForStart();
        REQUIRE(service.state() == State::Playing);
        service.next();
        waitOpening();
    }

    const TrackRef bad1{QStringLiteral("1.bad"), 0};
    const TrackRef bad2{QStringLiteral("2.bad"), 0};
    std::shared_ptr<GatedFactory> gate = std::make_shared<GatedFactory>(sourceFactory);
    QList<bool> changes;
};

using Changes = QList<bool>;

} // namespace

TEST_CASE("AC-25-3：後端啟動之前訊號已經是真；換首、跳過、跳轉、重開裝置與換輸出期間都維持真") {
    InUseFixture f;
    const TrackRef a = f.add("a", 60.0);
    const TrackRef b = f.add("b", 60.0);
    f.service.playFrom({f.bad1, a, f.bad2, b}, 0);
    // 送出要求時就在這條執行緒同步發出，不等開檔
    CHECK(f.changes == Changes{true});
    f.service.waitForStart(); // 跳過第一首開不了的
    REQUIRE(f.service.currentIndex() == 1);
    f.service.next(); // 跳過第三首
    f.service.waitForStart();
    REQUIRE(f.service.currentIndex() == 3);
    f.service.seek(5000);
    f.service.waitForStart();
    const int beforeRestart = f.watch.starts;
    // 改轉換器設定：輪詢時從目前位置重開裝置
    f.processors.setRateConverter(std::make_shared<FakeRateConverter>(16, 176400));
    f.service.poll();
    f.service.waitForStart();
    const int beforeRedo = f.watch.starts;
    REQUIRE(beforeRedo > beforeRestart);
    // 經轉換器時處理器要求重做：也是從目前位置重開
    f.processors.requestRedo();
    f.service.poll();
    f.service.waitForStart();
    REQUIRE(f.watch.starts > beforeRedo);
    REQUIRE(f.service.switchOutput(InUseFixture::watched("b")).hasValue());
    REQUIRE(f.service.state() == State::Playing);
    CHECK(f.changes == Changes{true});
    f.service.stop();
    CHECK(f.changes == Changes{true, false});
    CHECK(f.watch.starts >= 4);
    CHECK(f.watch.startsBeforeSignal == 0);
}

TEST_CASE("AC-25-3：自動接續到下一首（格式不同、重開裝置）維持真，整個佇列播完才變假") {
    InUseFixture f;
    AudioFormat other = cd();
    other.rate = 88200;
    f.service.playFrom({f.add("a", 0.5), f.add("b", 0.5, other)}, 0);
    REQUIRE(f.drive([&] { return f.service.currentIndex() == 1; }));
    CHECK(f.changes == Changes{true});
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    CHECK(f.changes == Changes{true, false});
    CHECK(f.watch.startsBeforeSignal == 0);
}

TEST_CASE("AC-25-3：引擎停下來的每一條路徑都變假") {
    InUseFixture f;
    const TrackRef a = f.add("a", 60.0);
    const auto playing = [&] {
        f.service.playFrom({a}, 0);
        f.service.waitForStart();
        REQUIRE(f.service.state() == State::Playing);
    };
    Changes expected{true, false};
    SECTION("停止") {
        playing();
        f.service.stop();
    }
    SECTION("暫停，再繼續與停止") {
        playing();
        f.service.pause();
        CHECK(f.changes == expected);
        f.service.play();
        f.service.waitForStart();
        CHECK(f.changes == Changes{true, false, true});
        f.service.stop();
        expected = {true, false, true, false};
    }
    SECTION("移出正在播的最後一首") {
        playing();
        f.service.remove({f.service.currentEntry()->id});
    }
    SECTION("整個佇列都開不了檔") {
        f.service.playFrom({f.bad1, f.bad2}, 0);
        f.service.waitForStart();
    }
    SECTION("裝置不支援佇列裡每一首的格式") {
        AudioFormat unsupported = cd();
        unsupported.rate = 48000;
        f.service.playFrom({f.add("x", 1.0, unsupported), f.add("y", 1.0, unsupported)}, 0);
        f.service.waitForStart();
    }
    SECTION("開裝置時被佔用") {
        f.device("a").busy = true;
        f.service.playFrom({a}, 0);
        f.service.waitForStart();
    }
    SECTION("後端啟動失敗") {
        f.watch.startFails = true;
        f.service.playFrom({a}, 0);
        f.service.waitForStart();
        CHECK(f.watch.starts == 1);
    }
    SECTION("播放中裝置被拔除") {
        playing();
        f.device("a").lost = true;
        f.service.poll();
    }
    SECTION("播放中重開時裝置被佔用") {
        playing();
        f.device("a").busy = true;
        f.processors.setRateConverter(std::make_shared<FakeRateConverter>(16, 176400));
        f.service.poll();
        f.service.waitForStart();
    }
    SECTION("播放中換成別的後端（先停止）") {
        playing();
        f.service.setOutputBackend(std::make_unique<WatchedBackend>(f.device("b"), f.watch));
    }
    CHECK(f.service.state() == State::Stopped);
    CHECK(f.changes == expected);
    CHECK(f.watch.startsBeforeSignal == 0);
}

TEST_CASE("AC-25-3：開檔中取消，要等背景做完才變假") {
    InUseFixture f;
    SECTION("從停止開始播，開檔中按停止") {
        f.openGated();
        f.service.stop();
    }
    SECTION("從停止開始播，開檔中按暫停") {
        f.openGated();
        f.service.pause();
    }
    SECTION("從停止開始播，開檔中移出那首") {
        f.openGated();
        f.service.remove({f.service.queue().constFirst().id});
    }
    SECTION("換首的開檔中按停止") {
        f.nextIntoGated();
        f.service.stop();
    }
    SECTION("換首的開檔中按暫停") {
        f.nextIntoGated();
        f.service.pause();
    }
    SECTION("開檔中按停止兩次") {
        f.openGated();
        f.service.stop();
        f.service.stop();
    }
    QCoreApplication::processEvents();
    CHECK(f.changes == Changes{true}); // 引擎還在背景執行緒手上
    f.finishOpening();
    CHECK(f.service.state() != State::Playing);
    CHECK(f.changes == Changes{true, false});
}

TEST_CASE("AC-25-3：開檔中清空佇列、取消後馬上再播，都維持真到真的停下來") {
    InUseFixture f;
    SECTION("清空佇列留下要開的那首，照常開始") {
        f.nextIntoGated();
        f.service.clear();
        f.finishOpening();
        REQUIRE(f.service.queue().size() == 1);
    }
    SECTION("停止還在背景做時又按播放") {
        f.openGated();
        f.service.stop();
        f.service.play();
        f.finishOpening();
    }
    REQUIRE(f.service.state() == State::Playing);
    CHECK(f.changes == Changes{true});
    f.service.stop();
    CHECK(f.changes == Changes{true, false});
    CHECK(f.watch.startsBeforeSignal == 0);
}

TEST_CASE("AC-25-3：換輸出失敗、暫停中與開檔中換輸出，結束時和實際有沒有在播一致") {
    InUseFixture f;
    const TrackRef a = f.add("a", 60.0);
    SECTION("新裝置被佔用，換回原本的繼續播") {
        f.service.playFrom({a}, 0);
        f.service.waitForStart();
        f.device("b").busy = true;
        CHECK_FALSE(f.service.switchOutput(InUseFixture::watched("b")).hasValue());
        REQUIRE(f.service.state() == State::Playing);
        CHECK(f.watch.inUse);
        f.service.stop();
    }
    SECTION("新裝置被佔用，原本的也開不了") {
        f.service.playFrom({a}, 0);
        f.service.waitForStart();
        f.device("a").busy = true;
        f.device("b").busy = true;
        CHECK_FALSE(f.service.switchOutput(InUseFixture::watched("b")).hasValue());
        CHECK(f.service.state() == State::Stopped);
    }
    SECTION("暫停中換輸出，不開始播") {
        f.service.playFrom({a}, 0);
        f.service.waitForStart();
        f.service.pause();
        REQUIRE(f.service.switchOutput(InUseFixture::watched("b")).hasValue());
        CHECK(f.changes == Changes{true, false});
    }
    SECTION("開檔中取消後、背景還沒做完就換輸出") {
        f.openGated();
        f.service.stop();
        f.gate->released = true;
        REQUIRE(f.service.switchOutput(InUseFixture::watched("b")).hasValue());
        CHECK(f.changes == Changes{true, false});
    }
    SECTION("開檔中換輸出，換好後照常播") {
        f.openGated();
        f.gate->released = true;
        REQUIRE(f.service.switchOutput(InUseFixture::watched("b")).hasValue());
        REQUIRE(f.service.state() == State::Playing);
        CHECK(f.watch.inUse);
        f.service.stop();
    }
    CHECK_FALSE(f.watch.inUse);
    CHECK(f.watch.startsBeforeSignal == 0);
}

TEST_CASE("AC-25-3：播放中標記在外掛啟動之前已經完整，暫停、停止、播完與關程式後沒有殘留") {
    InUseFixture f;
    QTemporaryDir dir;
    PluginCrashGuard guard(dir.path());
    // 和主程式的接法相同：訊號在 UI 執行緒同步呼叫 setPlaying
    const QList<PluginMark> marks{{QStringLiteral("ThirdParty"), QByteArray(64, 'a')}};
    QObject::connect(&f.service, &PlaybackServiceImpl::engineInUseChanged, &f.service,
                     [&](bool inUse) { guard.setPlaying(inUse ? marks : QList<PluginMark>{}); });
    f.watch.markerPath = guard.playingMarkerPath();
    const auto files = [&] {
        return QDir(dir.path()).entryList(QDir::Files);
    };
    const TrackRef a = f.add("a", 60.0);
    f.service.playFrom({a, a}, 0);
    CHECK(markerComplete(guard.playingMarkerPath()));
    f.service.waitForStart();
    f.service.next();
    f.service.waitForStart();
    CHECK(files().size() == 1);
    f.service.pause();
    CHECK(files().isEmpty());
    f.service.play();
    f.service.waitForStart();
    f.service.stop();
    CHECK(files().isEmpty());
    f.service.playFrom({f.add("short", 0.5)}, 0);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    CHECK(files().isEmpty());
    // 播放中關程式：主程式在模組停完後再刪一次
    f.service.playFrom({a}, 0);
    f.service.waitForStart();
    REQUIRE(files().size() == 1);
    guard.setPlaying({});
    CHECK(files().isEmpty());
    CHECK(f.watch.starts == 5);
    CHECK(f.watch.startsWithoutMarker == 0);
}
