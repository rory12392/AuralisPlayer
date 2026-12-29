// 從目前位置重開時，淡出與停裝置在背景執行緒做、UI 執行緒不等（T-250）：裝置一次要 100 毫秒時，
// 等淡出、靜音與停止要 0.3 秒以上。聲音照舊沒有突跳、沒有欠載、從原位置繼續；拖曳處理器設定時
// 兩次重開之間照常播一段。
#include "restart_fixture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <numbers>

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

/// 只在建立時讀設定的處理器：漏掉最後一次重開時，用的就不是最後的設定。
class SettingFactory final : public auralis::IProcessorFactory {
public:
    QString name() const override { return QStringLiteral("設定"); }
    std::unique_ptr<auralis::IProcessor> create() override {
        return std::make_unique<Processor>(*this, setting.load());
    }
    std::atomic<int> setting{0};
    /// 最近一次處理時用的設定。
    std::atomic<int> used{0};

private:
    class Processor final : public auralis::IProcessor {
    public:
        Processor(SettingFactory& owner, int value) : m_owner(owner), m_value(value) {}
        void prepare(const AudioFormat&) override {}
        bool isActive() const noexcept override { return true; }
        QString reason() const override { return QStringLiteral("設定"); }
        void process(double*, qint64, int) noexcept override { m_owner.used = m_value; }

    private:
        SettingFactory& m_owner;
        int m_value;
    };
};

/// 有聲音的樣本框的時間（毫秒）。
qint64 audibleMs(const CaptureBackend::Session& session) {
    const int frameBytes = session.format.bytesPerFrame();
    qint64 frames = 0;
    for (qsizetype at = 0; at + frameBytes <= session.data.size(); at += frameBytes) {
        const char* frame = session.data.constData() + at;
        frames += std::any_of(frame, frame + frameBytes, [](char c) { return c != 0; }) ? 1 : 0;
    }
    return frames * 1000 / session.format.rate;
}

} // namespace

TEST_CASE("AC-20-3、AC-21-6、AC-32-2：重開時輪詢不等淡出；交界沒有突跳、沒有欠載、從原位置繼續") {
    const Restart kind = GENERATE(Restart::Buffering, Restart::ConverterOn, Restart::ConverterError,
                                  Restart::ProcessorRedo);
    CAPTURE(static_cast<int>(kind));
    RestartFixture f(kind, makeSine(44100 * 20));
    f.playTwo();
    QSignalSpy started(&f.service, &PlaybackServiceImpl::playStarted);
    const qint64 at = f.restartInFlight();
    WARN("第 " << static_cast<int>(kind) << " 種重開：poll() " << f.pollMs << " ms");
    CHECK(at >= 300);
    CHECK(started.isEmpty());

    f.finishRestart();
    CHECK(f.service.state() == State::Playing);
    CHECK(f.device("a").opens == 2);
    CHECK(f.service.positionMs() == at);
    REQUIRE(started.size() == 1);
    CHECK(started.at(0).at(0).toBool()); // 接著同一次播放
    REQUIRE(f.drive([&] { return f.service.positionMs() >= at + 300; }));
    CHECK(f.service.currentIndex() == 0);
    CHECK(f.service.snapshot().underruns == 0);
    CHECK(f.device("a").opens == 2);
    CHECK(f.device("a").loudCloses == 0);
    CHECK(f.inUseChanges == Changes{true});
    f.service.stop();
    CHECK(f.factory->last->capture().continuity().pcmJumps() == 0);
}

TEST_CASE("AC-21-6：連續拖曳處理器設定 2 秒，兩次重開之間照常播一段，最後一次的設定一定生效") {
    RestartFixture f(Restart::ProcessorRedo);
    auto factory = std::make_shared<SettingFactory>();
    f.processors.add(factory, 200);
    f.playTwo();

    double longest = 0;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < until) {
        ++factory->setting;
        f.processors.requestRedo();
        const auto begin = std::chrono::steady_clock::now();
        QCoreApplication::processEvents(); // 重開的結果在這裡處理，不用 waitForStart() 等
        f.service.poll();
        const std::chrono::duration<double, std::milli> took =
            std::chrono::steady_clock::now() - begin;
        longest = std::max(longest, took.count());
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    REQUIRE(f.drive([&] { return factory->used == factory->setting; }));
    f.service.waitForStart();
    CHECK(f.service.state() == State::Playing);
    CHECK(f.service.snapshot().underruns == 0);
    CHECK(f.device("a").loudCloses == 0);
    f.service.stop();

    const auto sessions = f.factory->last->capture().sessions();
    // 第一段是拖曳之前就在播的，最後一段是拖曳之後的：中間每一段都要聽得到
    REQUIRE(sessions.size() >= 3);
    qint64 shortest = audibleMs(sessions.at(1));
    for (qsizetype i = 1; i + 1 < sessions.size(); ++i) {
        shortest = std::min(shortest, audibleMs(sessions.at(i)));
    }
    WARN("拖曳 2 秒：重開 " << sessions.size() - 1 << " 次，中間最短的一段有聲音 " << shortest
                            << " ms，UI 執行緒單次最久 " << longest << " ms");
    CHECK(shortest >= 100);
}
