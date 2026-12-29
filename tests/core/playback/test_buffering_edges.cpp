// 緩衝大小在換曲或播完的那一刻改變（AC-32-2，T-221）：不重播上一首的結尾、不多開一次裝置，
// 播完了就不重開。測試在兩次輪詢之間等到那一刻才改，不靠時間差。
#include "output_fixture.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <QSignalSpy>

using Catch::Approx;

namespace {

struct EdgeFixture : Fixture {
    EdgeFixture() { device("a").speed = 1.0; }

    // 回傳型別用 auto 推導，要放在使用它的函式前面（MSVC 14.52 會報 C3779）
    auto sessions() const { return factory->last->capture().sessions(); }

    /// 開始播兩首（內容不同），播到 500 毫秒。
    void playTwo(const AudioFormat& second) {
        const QString path = QStringLiteral("t2.mem");
        next = makeNoise(second, static_cast<int>(second.rate * 20), 8);
        sourceFactory->tracks[path] = {second, next};
        REQUIRE(service.switchOutput(choice("a")).hasValue());
        service.playFrom({add(QStringLiteral("t1"), 1.0), TrackRef{path, 0}}, 0);
        REQUIRE(drive([&] { return service.positionMs() >= 500; }));
        REQUIRE(sessions().size() == 1);
    }
    /// 不輪詢，等到 condition 成立；每等一次先做 step。
    bool waitWithoutPoll(
        const std::function<bool()>& condition, const std::function<void()>& step = [] {}) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (!condition() && std::chrono::steady_clock::now() < deadline) {
            step();
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        return condition();
    }

    QByteArray next;
};

} // namespace

TEST_CASE("AC-32-2：兩次輪詢之間換了曲又改緩衝，從正在聽的下一首重開，不重播上一首的結尾") {
    EdgeFixture f;
    QSignalSpy started(&f.service, &PlaybackServiceImpl::playStarted);
    f.playTwo(cd());
    const quint64 first = f.service.engine().position().token;
    REQUIRE(f.waitWithoutPoll([&] {
        const auto position = f.service.engine().position();
        return position.token != first && position.frames >= 4410;
    }));
    CHECK(f.service.currentIndex() == 0); // 播放服務還不知道換曲了

    f.service.setBuffering(1000, 0);
    REQUIRE(f.drive([&] { return f.sessions().size() == 2; }));
    CHECK(f.service.currentIndex() == 1);
    CHECK(f.service.positionMs() >= 100);
    const qint64 at = f.service.positionMs();
    REQUIRE(f.drive([&] { return f.service.positionMs() >= at + 200; }));
    // 第一首、自動換到第二首、接著同一次播放
    REQUIRE(started.size() == 3);
    CHECK_FALSE(started.at(1).at(0).toBool());
    CHECK(started.at(2).at(0).toBool());
    CHECK(f.service.snapshot().underruns == 0);

    f.service.stop();
    const auto all = f.sessions();
    REQUIRE(all.size() == 2);
    CHECK(f.next.indexOf(all[1].data.left(4096)) >= 4410 * 4);
}

TEST_CASE("AC-32-2：換格式前這首已經送完時改緩衝，直接以新值開下一首，不多開一次裝置") {
    EdgeFixture f;
    AudioFormat other = cd();
    other.rate = 48000;
    f.playTwo(other);
    auto& device = f.device("a");
    device.grantedFrames = device.requestedFrames.load();
    // 裝置一次只往前走一個緩衝：這首一送完就停住，換格式前的靜音還沒送夠
    REQUIRE(f.waitWithoutPoll([&] { return f.service.engine().position().ended; },
                              [&] {
                                  if (device.requestedFrames + 441 > device.grantedFrames) {
                                      device.grantedFrames += 441;
                                  }
                              }));
    f.service.setBuffering(1000, 0);
    f.service.poll();
    // 引擎在背景停（T-250）：開始關裝置之後才放行，解碼執行緒不會先自己換格式重開
    REQUIRE(f.waitWithoutPoll([&] { return device.closing.load(); }));
    device.grantedFrames = -1;
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 200; }));
    CHECK(f.service.currentIndex() == 1);
    CHECK(f.sessions().size() == 2);
    CHECK(f.service.snapshot().bufferFullMs == Approx(65536 * 1000.0 / 48000));
    CHECK(f.service.snapshot().underruns == 0);
    f.service.stop();
    const auto all = f.sessions();
    REQUIRE(all.size() == 2);
    CHECK(all[1].format.rate == 48000);
    CHECK(all[1].data.startsWith(f.next.left(4096)));
}

TEST_CASE("AC-32-2：最後一首剛播完就改緩衝，照常結束，不重開也不重播") {
    EdgeFixture f;
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    f.service.playFrom({f.add(QStringLiteral("t"), 1.0)}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 200; }));
    REQUIRE(f.waitWithoutPoll([&] { return f.service.engine().isFinished(); }));
    f.service.setBuffering(1000, 0);
    REQUIRE(f.drive([&] { return f.service.state() == State::Stopped; }));
    CHECK(f.sessions().size() == 1);
    CHECK(f.device("a").openedWith.size() == 1);
}
