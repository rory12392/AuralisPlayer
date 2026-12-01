// 處理器的重做要求經 PlaybackService（AC-21-6，T-142）：PCM 由引擎自己收回緩衝重做、不重開裝置；
// 經取樣率轉換器與 DSD 轉 PCM 的曲目（濾波狀態移不回去）從目前位置重開，拖曳時兩次重開至少隔
// 0.25 秒；DoP 等 DSD 直通不經處理器，不做事。
#include "output_fixture.h"

#include "../audio/fake_rate_converter.h"

#include <catch2/catch_test_macros.hpp>

#include <cstring>

using auralis::test::capsTo192;
using auralis::test::FakeRateConverter;

namespace {

/// 假的 DSD 包裝器：每個 DSD 樣本框照搬成一個 24-in-32 的 PCM 樣本框。
/// reason 空字串時當成 DoP（直通），非空時當成轉 PCM。
class TestSink final : public auralis::DsdSink {
public:
    explicit TestSink(QString reason) : m_reason(std::move(reason)) {}
    QString name() const override { return m_reason.isEmpty() ? QStringLiteral("DoP") : m_reason; }
    auralis::Result<AudioFormat> open(const auralis::DsdFormat& format) override {
        m_frameBytes = format.bytesPerFrame();
        AudioFormat out;
        out.rate = format.dsdRate / 32;
        out.bits = 24;
        out.container = 32;
        out.channels = format.channels;
        return out;
    }
    qint64 maxOutputFrames(qint64 dsdFrames) const noexcept override { return dsdFrames; }
    qint64 convert(const std::byte* dsd, qint64 dsdFrames, std::byte* out) noexcept override {
        std::memcpy(out, dsd, static_cast<std::size_t>(dsdFrames * m_frameBytes));
        return dsdFrames;
    }
    QString reason() const override { return m_reason; }

private:
    QString m_reason;
    int m_frameBytes = 0;
};

TrackRef addDsd(Fixture& f, const QString& name, double seconds) {
    AudioFormat format;
    format.dsdRate = 2822400;
    format.bits = 1;
    format.container = 32;
    format.channels = 2;
    const QString path = name + QStringLiteral(".mem");
    const auto frames = static_cast<qsizetype>(format.dsdRate / 32 * seconds);
    f.sourceFactory->tracks[path] = {format, QByteArray(frames * format.bytesPerFrame(), '\x69')};
    return TrackRef{path, 0};
}

struct RedoFixture : Fixture {
    RedoFixture() { REQUIRE(service.switchOutput(choice("a")).hasValue()); }
    qsizetype sessions() const { return factory->last->capture().sessions().size(); }
    /// 一直輪詢 ms 毫秒（期間不該發生的事情才有機會發生）。
    void idle(int ms) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        drive([&] { return std::chrono::steady_clock::now() >= until; });
    }
};

} // namespace

TEST_CASE("AC-21-6：PCM 曲目的重做要求由引擎收回緩衝處理，不重開裝置") {
    RedoFixture f;
    const TrackRef track = f.add(QStringLiteral("pcm"), 3.0);
    f.service.playFrom({track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 300; }));
    f.processors.requestRedo();
    f.idle(300);
    CHECK(f.service.state() == State::Playing);
    CHECK(f.sessions() == 1);
}

TEST_CASE("AC-21-6：經轉換器的曲目，重做要求改成從目前位置重開；拖曳時兩次重開至少隔 0.25 秒") {
    RedoFixture f;
    f.device("a").caps = capsTo192();
    f.processors.setRateConverter(std::make_shared<FakeRateConverter>(16, 176400));
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    const TrackRef track = f.add(QStringLiteral("t"), 4.0);
    f.service.playFrom({track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 1000; }));
    REQUIRE(f.service.rateConversion().state == auralis::RateConversionStatus::State::Converting);
    const qint64 at = f.service.positionMs();
    const auto requested = std::chrono::steady_clock::now();
    f.processors.requestRedo();
    REQUIRE(f.drive([&] { return f.sessions() == 2; }));
    const auto restartMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                               std::chrono::steady_clock::now() - requested)
                               .count();
    WARN("經轉換器：重做要求到重開完成 " << restartMs << " ms");
    CHECK(restartMs < 200);
    CHECK(f.service.state() == State::Playing);
    // 從要求時的位置附近繼續（輪詢的間隔加上判斷的時間）
    CHECK(std::abs(f.service.positionMs() - at) <= 300);
    CHECK(f.service.rateConversion().state == auralis::RateConversionStatus::State::Converting);

    // 拖曳：0.1 秒內接連要求，只在間隔到了之後再重開一次
    for (int i = 0; i < 10; ++i) {
        f.processors.requestRedo();
        f.idle(10);
    }
    CHECK(f.sessions() == 2);
    REQUIRE(f.drive([&] { return f.sessions() == 3; }, 1000));
    f.idle(400);
    CHECK(f.sessions() == 3);
    f.service.stop();
}

TEST_CASE("AC-21-6：DSD 轉 PCM 的曲目從目前位置重開；DoP 直通時不做事") {
    RedoFixture f;
    const TrackRef track = addDsd(f, QStringLiteral("dsd"), 4.0);

    f.outputs.setDsdSink(std::make_shared<TestSink>(QString()));
    f.service.playFrom({track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 300; }));
    f.processors.requestRedo();
    f.idle(300);
    CHECK(f.sessions() == 1);
    f.service.stop();

    f.outputs.setDsdSink(std::make_shared<TestSink>(QStringLiteral("DSD 轉 PCM")));
    f.service.playFrom({track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 300; }));
    const qsizetype before = f.sessions();
    f.processors.requestRedo();
    REQUIRE(f.drive([&] { return f.sessions() == before + 1; }));
    CHECK(f.service.state() == State::Playing);
    f.service.stop();
}

TEST_CASE("AC-21-6：暫停中的重做要求不重開，繼續播放時處理器照新設定建立") {
    RedoFixture f;
    f.device("a").caps = capsTo192();
    f.processors.setRateConverter(std::make_shared<FakeRateConverter>(16, 176400));
    REQUIRE(f.service.switchOutput(f.choice("a")).hasValue());
    const TrackRef track = f.add(QStringLiteral("t"), 4.0);
    f.service.playFrom({track}, 0);
    REQUIRE(f.drive([&] { return f.service.positionMs() >= 300; }));
    f.service.pause();
    f.processors.requestRedo();
    f.service.play();
    REQUIRE(f.drive([&] { return f.service.state() == State::Playing; }));
    const qsizetype resumed = f.sessions();
    f.idle(400);
    // 繼續播放本身重開一次，之後不再因為暫停中的要求重開
    CHECK(f.sessions() == resumed);
    f.service.stop();
}
