// 單例 SignalStatus 的路徑和原因不互相矛盾（P-182，T-234）：換首開檔途中，核心快照的路徑是引擎
// 停下當時的、原因是上一次輪詢的。前兩項用真的 PlaybackService 重現，其餘用假服務驗調和的規則；
// 另外驗升頻外掛名稱與不升頻的原因。
#include "../core/playback/gated_factory.h"

#include "fake_playback_service.h"
#include "shell/signal_status_controller.h"

#include <catch2/catch_test_macros.hpp>

using auralis::PlaybackSnapshot;
using auralis::RateConversionStatus;
using auralis::test::FakePlaybackService;
using auralis::ui::SignalStatusController;

namespace {

const QString kEq = QStringLiteral("等化器");

/// 播放中可以開關的處理器。
class SwitchFactory final : public auralis::IProcessorFactory {
public:
    QString name() const override { return kEq; }
    std::unique_ptr<auralis::IProcessor> create() override {
        return std::make_unique<Processor>(active);
    }
    std::atomic<bool> active{false};

private:
    class Processor final : public auralis::IProcessor {
    public:
        explicit Processor(std::atomic<bool>& active) : m_active(active) {}
        void prepare(const AudioFormat&) override {}
        bool isActive() const noexcept override { return m_active.load(); }
        QString reason() const override { return kEq; }
        void process(double*, qint64, int) noexcept override {}

    private:
        std::atomic<bool>& m_active;
    };
};

/// 播 a，改處理器的開關後不輪詢就按下一首，b 卡在開檔。
struct OpeningFixture : Fixture {
    OpeningFixture() {
        sources.add(gate);
        processors.add(eq);
        device("a").speed = 1.0; // 不會自己預開下一首
        REQUIRE(service.switchOutput(choice("a")).hasValue());
    }
    ~OpeningFixture() { gate->released = true; }

    TrackRef silence(const QString& name) {
        const QString path = name + QStringLiteral(".mem");
        const AudioFormat format = cd();
        sourceFactory->tracks[path] = {
            format,
            QByteArray(static_cast<qsizetype>(format.rate) * 20 * format.bytesPerFrame(), '\0')};
        return TrackRef{path, 0};
    }
    void playThenSwitch(bool before, bool after) {
        eq->active = before;
        const TrackRef a = silence(QStringLiteral("a"));
        const TrackRef b = silence(QStringLiteral("b"));
        gate->gatedPath = b.path;
        service.playFrom({a, b}, 0);
        REQUIRE(drive([&] { return service.outputStatus().bitPerfect == !before; }));
        status.addViewer();
        REQUIRE(status.bitPerfect() == !before);
        status.removeViewer();
        eq->active = after;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        service.next();
        for (int i = 0; i < 5000 && !gate->opening.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(gate->opening.load());
        status.addViewer();
    }

    std::shared_ptr<GatedFactory> gate = std::make_shared<GatedFactory>(sourceFactory);
    std::shared_ptr<SwitchFactory> eq = std::make_shared<SwitchFactory>();
    SignalStatusController status{service};
};

} // namespace

TEST_CASE("P-182：剛打開等化器就換首，開檔途中不會同時顯示等化器和位元完美") {
    OpeningFixture f;
    f.playThenSwitch(false, true);
    CHECK(f.status.processors() == QStringList{kEq});
    CHECK(f.status.reasons() == QStringList{kEq});
    CHECK_FALSE(f.status.bitPerfect());
}

TEST_CASE("P-182：剛關掉等化器就換首，開檔途中原因裡沒有已經關掉的等化器") {
    OpeningFixture f;
    f.playThenSwitch(true, false);
    CHECK(f.status.processors().isEmpty());
    CHECK(f.status.reasons().isEmpty());
    CHECK(f.status.bitPerfect());
}

TEST_CASE("P-182：補上的處理器排在 DSD 轉 PCM 之後，其他原因照原本順序") {
    FakePlaybackService service;
    SignalStatusController status(service);
    PlaybackSnapshot& snapshot = service.snapshotValue;
    snapshot.state = PlaybackSnapshot::State::Playing;
    snapshot.path[PlaybackSnapshot::Decode] = {false, cd(), QStringLiteral("DSD 轉 PCM")};
    snapshot.path[PlaybackSnapshot::Dsp] = {false, cd(), kEq};
    snapshot.processors = {kEq};
    snapshot.bitPerfect = false;
    snapshot.reasons = {QStringLiteral("DSD 轉 PCM"), QStringLiteral("共享模式")};
    status.addViewer();
    CHECK(status.reasons() ==
          QStringList{QStringLiteral("DSD 轉 PCM"), kEq, QStringLiteral("共享模式")});
    CHECK_FALSE(status.bitPerfect());
}

TEST_CASE("AC-31-2：重新調變時處理器排在三個速率那一項之後，快照短暫不一致時也一樣") {
    FakePlaybackService service;
    SignalStatusController status(service);
    const QString change = QStringLiteral("DSD64 → PCM 352.8 kHz → DSD256（重新調變）");
    const QString volume = QStringLiteral("音量 50%");
    service.setDsd(QStringLiteral("remodulatedDop"), {kEq});
    PlaybackSnapshot& snapshot = service.snapshotValue;
    snapshot.state = PlaybackSnapshot::State::Playing;
    const auto reasons = [&](const QStringList& given) {
        snapshot.reasons = given;
        snapshot.bitPerfect = given.isEmpty();
        status.addViewer(); // 第一個觀看者馬上讀一次
        status.removeViewer();
        CHECK_FALSE(status.bitPerfect());
        return status.reasons();
    };
    // 一致：原樣交出
    CHECK(reasons({change, kEq, volume}) == QStringList{change, kEq, volume});
    // 原因還沒有剛打開的等化器
    CHECK(reasons({change, volume}) == QStringList{change, kEq, volume});
    CHECK(reasons({change}) == QStringList{change, kEq});
    // 原因是上一首（位元完美）的：補成同一句，不拆成「DSD 轉 PCM」與「DSD256」
    CHECK(reasons({}) == QStringList{change, kEq});
    // 原因裡還有已經關掉的等化器
    CHECK(reasons({change, kEq}) == QStringList{change, kEq});
    service.setDsd(QStringLiteral("remodulatedDop"));
    CHECK(reasons({change, kEq, volume}) == QStringList{change, volume});
    CHECK(reasons({}) == QStringList{change});
}

TEST_CASE("P-182：PCM 轉 DSD 補上的處理器照舊排在最前面") {
    FakePlaybackService service;
    SignalStatusController status(service);
    PlaybackSnapshot& snapshot = service.snapshotValue;
    snapshot.state = PlaybackSnapshot::State::Playing;
    snapshot.path[PlaybackSnapshot::Dsp] = {false, cd(), kEq};
    snapshot.path[PlaybackSnapshot::Modulation] = {false, AudioFormat{0, 1, 32, 2, false, 5644800},
                                                   QStringLiteral("DSD128")};
    snapshot.processors = {kEq};
    snapshot.bitPerfect = false;
    snapshot.reasons = {QStringLiteral("PCM 轉 DSD（調變）")};
    status.addViewer();
    CHECK(status.reasons() == QStringList{kEq, QStringLiteral("PCM 轉 DSD（調變）")});
    status.removeViewer();
    snapshot.bitPerfect = true;
    snapshot.reasons.clear();
    status.addViewer();
    CHECK(status.reasons() == QStringList{kEq, QStringLiteral("DSD128")});
}

TEST_CASE("P-182：路徑有升頻卻說位元完美時，以路徑為準；一致的快照原樣交出") {
    FakePlaybackService service;
    SignalStatusController status(service);
    PlaybackSnapshot& snapshot = service.snapshotValue;
    snapshot.state = PlaybackSnapshot::State::Playing;
    snapshot.path[PlaybackSnapshot::RateConversion] = {false, cd(),
                                                       QStringLiteral("44.1 → 352.8 kHz")};
    status.addViewer();
    CHECK_FALSE(status.bitPerfect());
    CHECK(status.reasons() == QStringList{QStringLiteral("44.1 → 352.8 kHz")});
    status.removeViewer();

    // 核心的原因多了「升頻 」兩個字，不是矛盾，不可以重複補
    snapshot.bitPerfect = false;
    snapshot.reasons = {QStringLiteral("升頻 44.1 → 352.8 kHz"), QStringLiteral("音量 50%")};
    status.addViewer();
    CHECK(status.reasons() == snapshot.reasons);
}

TEST_CASE("AC-37-4：升頻外掛名稱與這首不升頻的原因，改變時發 changed") {
    FakePlaybackService service;
    SignalStatusController status(service);
    int changes = 0;
    QObject::connect(&status, &SignalStatusController::changed, &status, [&] { ++changes; });
    status.addViewer();
    CHECK(status.upsampler().isEmpty());
    CHECK(status.upsampleSkipped().isEmpty());
    status.removeViewer();

    QString name = QStringLiteral("測試升頻");
    status.setUpsamplerSource([&] { return name; });
    service.rateConversionValue.state = RateConversionStatus::State::NotHigher;
    status.addViewer();
    CHECK(changes == 1);
    CHECK(status.upsampler() == name);
    CHECK(status.upsampleSkipped() == QStringLiteral("notHigher"));
    status.removeViewer();

    service.rateConversionValue.state = RateConversionStatus::State::Converting;
    status.addViewer();
    CHECK(status.upsampleSkipped().isEmpty());
    status.removeViewer();
    service.rateConversionValue.state = RateConversionStatus::State::Dsd;
    status.addViewer();
    CHECK(status.upsampleSkipped() == QStringLiteral("dsd"));
}
