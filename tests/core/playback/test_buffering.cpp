// 緩衝大小可調的生效方式（AC-32-2，T-221）：播放中改了從目前位置重開、連續改只重開一次，
// 停止、暫停、開檔途中不馬上做事；裝置緩衝只有用得到它的輸出才重開；裝置緩衝很大時關裝置前的
// 靜音要跟著拉長，才不會把還沒播出來的聲音切掉。
#include "gated_factory.h"

#include "../audio/fake_rate_converter.h"
#include "../audio/fake_wasapi.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QSignalSpy>
#include <QtEndian>

#include <cmath>
#include <numbers>

using auralis::PlaybackSnapshot;
using auralis::core::WasapiBackendFactory;
using auralis::core::WasapiMode;
using auralis::test::capsTo192;
using auralis::test::FakeDevice;
using auralis::test::FakeEndpoints;
using auralis::test::FakeRateConverter;
using Catch::Approx;

namespace {

/// 1 kHz、振幅 0.5 的正弦（16 位元雙聲道）：相鄰樣本差最多約 0.071 滿刻度。
QByteArray makeSine(int frames) {
    QByteArray data(static_cast<qsizetype>(frames) * 4, Qt::Uninitialized);
    for (int i = 0; i < frames; ++i) {
        const double value = 0.5 * std::sin(2.0 * std::numbers::pi * 1000.0 * i / 44100.0);
        const auto sample = static_cast<qint16>(std::lround(value * 32767.0));
        qToLittleEndian<qint16>(sample, data.data() + static_cast<qsizetype>(i) * 4);
        qToLittleEndian<qint16>(sample, data.data() + static_cast<qsizetype>(i) * 4 + 2);
    }
    return data;
}

/// 結尾有幾個位元組是 0。
qsizetype silentTail(const QByteArray& data) {
    qsizetype n = 0;
    while (n < data.size() && data[data.size() - 1 - n] == 0) {
        ++n;
    }
    return n;
}

struct BufferingFixture : Fixture {
    BufferingFixture() { device("a").speed = 1.0; }

    void playNoise(double seconds = 20.0) {
        REQUIRE(service.switchOutput(choice("a")).hasValue());
        service.playFrom({add(QStringLiteral("t"), seconds)}, 0);
        REQUIRE(drive([&] { return service.positionMs() >= 300; }));
    }
    /// 同 drive()，但裝置等解碼：每次輪詢之前等緩衝填滿，再准裝置最多往前走 200 毫秒。
    /// 緩衝水位與重開的位置就和電腦忙不忙無關。
    bool drivePaced(const std::function<bool()>& condition) {
        constexpr double kChunkMs = 4096 * 1000.0 / 44100;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        service.waitForStart();
        while (!condition() && std::chrono::steady_clock::now() < deadline) {
            const auto level = service.engine().bufferLevel();
            if (level.currentMs > level.fullMs - kChunkMs) {
                device("a").grantedFrames = device("a").requestedFrames + 44100 / 5;
                service.poll();
                service.waitForStart();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return condition();
    }
    auto sessions() const { return factory->last->capture().sessions(); }
    const std::vector<int>& opened() { return device("a").openedWith; }
    /// 再跑 ms 毫秒的輪詢（看有沒有多重開）。
    void idle(int ms) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        drive([&] { return std::chrono::steady_clock::now() >= until; });
    }
};

} // namespace

TEST_CASE("AC-32-2：播放中改解碼超前量，從目前位置重開繼續播，算同一次播放、沒有假的低點") {
    BufferingFixture f;
    f.device("a").grantedFrames = 44100 / 5;
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.playFrom({f.add(QStringLiteral("t"), 20.0)}, 0);
    REQUIRE(f.drivePaced(
        [&] { return f.service.positionMs() >= 300 && f.service.snapshot().bufferLowestMs >= 0; }));
    CHECK(f.service.snapshot().bufferFullMs == Approx(32768 * 1000.0 / 44100));
    const qint64 played = f.service.snapshot().playedMs;
    QSignalSpy started(&f.service, &PlaybackServiceImpl::playStarted);

    f.service.setBuffering(2000, 0);
    REQUIRE(f.drivePaced([&] { return f.sessions().size() == 2; }));
    const qint64 resumed = f.service.positionMs();
    CHECK(resumed >= 250);
    REQUIRE(f.drivePaced([&] { return f.service.positionMs() >= resumed + 1200; }));
    const PlaybackSnapshot after = f.service.snapshot();
    CHECK(after.bufferFullMs == Approx(131072 * 1000.0 / 44100));
    CHECK(after.playedMs > played);
    CHECK(after.underruns == 0);
    CHECK(after.bufferLowestMs > 300);
    REQUIRE(started.size() == 1);
    CHECK(started.at(0).at(0).toBool()); // 接著同一次播放

    f.service.stop();
    const auto all = f.sessions();
    REQUIRE(all.size() == 2);
    // 新的一段從停下來的附近接著：重播的只有輪詢間隔加上淡出那一小段
    const QByteArray& source = f.sourceFactory->tracks.at(QStringLiteral("t.mem")).second;
    const qsizetype at = source.indexOf(all[1].data.left(4096));
    REQUIRE(at > 0);
    const qsizetype sent = all[0].data.size() - silentTail(all[0].data);
    CHECK(at / 4 == resumed * 44100 / 1000); // 就是輪詢時回報的位置
    CHECK(at <= sent);
    CHECK(sent - at < 44100 * 4 / 4); // 0.25 秒以內
}

TEST_CASE("AC-32-2：重開的交界沒有突跳；輪詢之前連續改兩次只重開一次，改回原值不重開") {
    BufferingFixture f;
    f.device("a").continuityThreshold = 0.1;
    const QString path = QStringLiteral("sine.mem");
    f.sourceFactory->tracks[path] = {cd(), makeSine(44100 * 10)};
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.playFrom({TrackRef{path, 0}}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 300; }));

    f.service.setBuffering(1000, 0);
    f.service.setBuffering(500, 0);
    f.idle(200);
    CHECK(f.sessions().size() == 1);

    f.service.setBuffering(1000, 0);
    f.service.setBuffering(2000, 0);
    REQUIRE(f.drive([&] { return f.sessions().size() == 2; }));
    f.idle(300);
    CHECK(f.sessions().size() == 2);
    CHECK(f.service.snapshot().bufferFullMs == Approx(131072 * 1000.0 / 44100));
    CHECK(f.service.snapshot().underruns == 0);
    f.service.stop();
    CHECK(f.factory->last->capture().continuity().pcmJumps() == 0);
}

TEST_CASE("AC-32-2：裝置緩衝只有用得到它的輸出才重開；用不到的只存起來") {
    BufferingFixture f;
    const bool adjustable = GENERATE(true, false);
    CAPTURE(adjustable);
    f.device("a").adjustableBuffer = adjustable;
    f.playNoise();
    CHECK(f.opened() == std::vector<int>{0});
    f.service.setBuffering(500, 50);
    if (adjustable) {
        REQUIRE(f.drive([&] { return f.opened().size() == 2; }));
        CHECK(f.opened().back() == 50);
        f.idle(200);
        CHECK(f.opened().size() == 2);
    } else {
        f.idle(300);
        CHECK(f.opened().size() == 1);
        // 之後因為別的原因開裝置時才交給後端
        f.service.setBuffering(1000, 50);
        REQUIRE(f.drive([&] { return f.opened().size() == 2; }));
        CHECK(f.opened().back() == 50);
    }
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.snapshot().underruns == 0);
}

TEST_CASE("AC-32-2：停止與暫停中改了不做事，下一次播放才用新值；暫停後從原位置繼續") {
    BufferingFixture f;
    f.device("a").adjustableBuffer = true;
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.setBuffering(1000, 20);
    f.idle(100);
    CHECK(f.opened().empty());
    CHECK(f.service.state() == State::Stopped);

    f.playNoise(); // switchOutput 換了新的後端，設定仍在
    CHECK(f.opened() == std::vector<int>{20});
    CHECK(f.service.snapshot().bufferFullMs == Approx(65536 * 1000.0 / 44100));

    f.service.pause();
    REQUIRE(f.service.state() == State::Paused);
    const qint64 at = f.service.positionMs();
    f.service.setBuffering(2000, 100);
    f.idle(100);
    CHECK(f.opened().size() == 1);
    CHECK(f.service.state() == State::Paused);
    CHECK(f.service.positionMs() == at);

    f.service.play();
    f.service.waitForStart();
    CHECK(f.service.positionMs() == at);
    CHECK(f.opened() == std::vector<int>{20, 100});
    CHECK(f.service.snapshot().bufferFullMs == Approx(131072 * 1000.0 / 44100));
    f.idle(200);
    CHECK(f.opened().size() == 2);
}

TEST_CASE("AC-32-2：開檔途中改了，那次開檔照舊值做完，下一次輪詢再重開") {
    BufferingFixture f;
    f.device("a").adjustableBuffer = true;
    auto gate = std::make_shared<GatedFactory>(f.sourceFactory);
    f.sources.add(gate);
    const TrackRef track = f.add(QStringLiteral("t"), 20.0);
    gate->gatedPath = track.path;
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.playFrom({track}, 0);
    for (int i = 0; i < 5000 && !gate->opening.load(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const bool opening = gate->opening.load();
    f.service.setBuffering(2000, 50);
    gate->released = true;
    REQUIRE(opening);
    f.service.waitForStart();
    REQUIRE(f.service.state() == State::Playing);
    CHECK(f.opened() == std::vector<int>{0});
    CHECK(f.service.snapshot().bufferFullMs == Approx(32768 * 1000.0 / 44100));

    REQUIRE(f.drive([&] { return f.opened().size() == 2; }));
    CHECK(f.opened().back() == 50);
    CHECK(f.service.snapshot().bufferFullMs == Approx(131072 * 1000.0 / 44100));
    f.idle(200);
    CHECK(f.opened().size() == 2);
}

TEST_CASE("AC-32-6：快照帶出裝置緩衝的實際長度與退回；換首開檔途中與暫停保留，停止回到不知道") {
    BufferingFixture f;
    f.device("a").adjustableBuffer = true;
    f.device("a").reportedBufferMs = 48.5;
    f.device("a").fellBack = true;
    CHECK(f.service.snapshot().deviceBufferMs == -1);
    f.playNoise();
    CHECK(f.service.snapshot().deviceBufferMs == 48.5);
    CHECK(f.service.snapshot().deviceBufferFellBack);
    f.service.pause();
    CHECK(f.service.snapshot().deviceBufferMs == 48.5);
    CHECK(f.service.snapshot().deviceBufferFellBack);
    f.service.stop();
    CHECK(f.service.snapshot() == PlaybackSnapshot{});
}

TEST_CASE("AC-32-2：裝置緩衝很大時，重開與換格式前送的靜音蓋過兩個裝置緩衝") {
    // 事件驅動的裝置有兩個緩衝：最後有聲音的那個要等再要兩次資料才播完，
    // 只補一次就關會把它切掉（爆音，而且換格式時少掉曲尾）
    BufferingFixture f;
    f.device("a").periodFrames = 4410; // 100 毫秒
    const bool formatChange = GENERATE(false, true);
    CAPTURE(formatChange);
    AudioFormat other = cd();
    other.rate = 48000;
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.playFrom({f.add(QStringLiteral("t1"), formatChange ? 1.05 : 20.0),
                        f.add(QStringLiteral("t2"), 3.0, other)},
                       0);
    if (!formatChange) {
        REQUIRE(f.drive([&] { return f.service.positionMs() >= 500; }));
        f.service.setBuffering(1000, 0);
    }
    REQUIRE(f.drive([&] { return f.sessions().size() == 2; }));
    f.service.stop();
    const QByteArray first = f.sessions().at(0).data;
    CHECK(silentTail(first) >= 2 * 4410 * 4);
}

TEST_CASE("AC-32-2：經播放服務的 WASAPI 獨占：改裝置緩衝以新的週期重開；共享模式不重開") {
    const WasapiMode mode = GENERATE(WasapiMode::Exclusive, WasapiMode::Shared);
    const bool exclusive = mode == WasapiMode::Exclusive;
    CAPTURE(exclusive);
    Fixture f;
    auto device = std::make_shared<FakeDevice>();
    device->eventIntervalMs = 10;
    auto wasapi =
        std::make_shared<WasapiBackendFactory>(mode, std::make_shared<FakeEndpoints>(device));
    f.outputs.add(wasapi);
    REQUIRE(f.service.switchOutput({wasapi->name(), device->id, device->name}).hasValue());
    f.service.playFrom({f.add(QStringLiteral("t"), 20.0)}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 300; }));
    const auto periods = [&] {
        const std::lock_guard lock(device->mutex);
        return device->periods;
    };
    REQUIRE(periods().size() == 1);
    CHECK(f.service.snapshot().deviceBufferMs == Approx(exclusive ? 10.0 : 30.0));

    f.service.setBuffering(500, 20);
    if (exclusive) {
        REQUIRE(f.drive([&] { return periods().size() == 2; }));
        CHECK(periods().back() == 200000);
        f.service.waitForStart();
        CHECK(f.service.snapshot().deviceBufferMs == Approx(20.0));
        CHECK_FALSE(f.service.snapshot().deviceBufferFellBack);
        CHECK(f.service.snapshot().underruns == 0);
    } else {
        const qint64 at = f.service.positionMs();
        REQUIRE(f.drive([&] { return f.service.positionMs() >= at + 300; }));
        CHECK(periods().size() == 1);
    }
    f.service.stop();
}

TEST_CASE("AC-32-6：接續不同來源時（同一個裝置或重開），輸出狀態與升頻狀態和播放列同時換") {
    const bool sameDevice = GENERATE(true, false);
    CAPTURE(sameDevice);
    Fixture f;
    f.device("a").speed = 1.0;
    f.device("a").caps = capsTo192();
    if (sameDevice) {
        // 44.1 升頻到 176.4，下一首 88.2 也升頻到 176.4：不重開裝置
        f.processors.setRateConverter(std::make_shared<FakeRateConverter>(16, 176400));
    }
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.setBuffering(2000, 0);
    AudioFormat other = cd();
    other.rate = sameDevice ? 88200 : 48000;
    f.service.playFrom({f.add(QStringLiteral("t1"), 1.5), f.add(QStringLiteral("t2"), 2.0, other)},
                       0);
    int first = 0;
    int second = 0;
    int bad = 0;
    // 每次輪詢之後看：播放列的曲目（currentIndex）和輸出狀態、升頻狀態要是同一首
    REQUIRE(f.drive([&] {
        if (f.service.state() == State::Playing) {
            const bool onFirst = f.service.currentIndex() == 0;
            const quint32 rate = onFirst ? 44100 : other.rate;
            bad += f.service.outputStatus().sourceFormat.rate == rate &&
                           f.service.outputStatus().deviceFormat.rate ==
                               (sameDevice ? 176400 : rate) &&
                           f.service.rateConversion().sourceRate == rate
                       ? 0
                       : 1;
            (onFirst ? first : second) += 1;
        }
        return second > 20;
    }));
    CHECK(first > 20);
    // 一次輪詢裡先讀位置、再讀狀態：交界剛好落在兩者之間時那一次差一首，下一次就對了
    CHECK(bad <= 1);
    CHECK(f.factory->last->capture().sessions().size() == (sameDevice ? 1 : 2));
}
