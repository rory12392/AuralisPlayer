// 狀態快照的緩衝水位（US-32 AC-32-6、US-37 AC-37-4，T-211）：最低水位跟著真的變慢下降，
// 刻意排空（跳轉、音量、換格式、換首）不算；換格式時別的執行緒讀快照不會讀到壞值。
#include "snapshot_fixture.h"

#include "audio/playback_engine_snapshot.h"

#include <catch2/generators/catch_generators.hpp>

#include <deque>
#include <utility>
#include <vector>

using auralis::core::EngineTrack;
using auralis::core::PlaybackEngine;

namespace {

/// 1 倍速時緩衝約 743 毫秒、一個區塊約 93 毫秒：平常的最低水位約 640 毫秒，
/// 重做留下的約 100 毫秒，跳轉與換格式是 0。
constexpr double kFalseLowMs = 300;

/// 啟動時先取走 500 毫秒才返回（模擬裝置緩衝很大的後端），之後和 1 倍速的 Capture 相同。
class GreedyStartBackend final : public auralis::IOutputBackend {
public:
    QString name() const override { return m_inner.name(); }
    auralis::Result<AudioFormat> open(const AudioFormat& requested) override {
        m_format = requested;
        return m_inner.open(requested);
    }
    auralis::Result<bool> start(auralis::IRenderSource& source) override {
        const qint64 frames = m_format.rate / 2;
        std::vector<std::byte> taken(static_cast<std::size_t>(frames * m_format.bytesPerFrame()));
        source.render(taken.data(), frames);
        ++starts;
        return m_inner.start(source);
    }
    void stop() noexcept override { m_inner.stop(); }
    void close() noexcept override { m_inner.close(); }

    int starts = 0;

private:
    CaptureBackend m_inner;
    AudioFormat m_format;
};

} // namespace

TEST_CASE("AC-32-6：開播與換格式時裝置啟動取走的第一口不算最低水位") {
    class OneMore final : public auralis::core::NextTrackProvider {
    public:
        std::optional<EngineTrack> nextTrack() override { return std::exchange(track, {}); }
        std::optional<EngineTrack> track;
    };
    AudioFormat other = cd();
    other.rate = 96000;
    const auto source = [](const AudioFormat& format) {
        return std::make_unique<MemorySource>(
            format, makeNoise(format, static_cast<int>(format.rate * 3 / 2), 7));
    };
    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    GreedyStartBackend backend;
    OneMore provider;
    provider.track.emplace();
    provider.track->source = source(other);
    engine.setNextTrackProvider(&provider);
    REQUIRE(engine.play(source(cd()), backend).hasValue());

    // 兩次啟動之後各自的最低水位：重新填滿後才開始記錄，都不會是取走第一口的低點
    std::vector<double> lowest;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!engine.isFinished() && std::chrono::steady_clock::now() < deadline) {
        const double level = engine.takeLowestBufferMs();
        if (level >= 0) {
            lowest.push_back(level);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    REQUIRE(engine.isFinished());
    engine.stop();
    CHECK(backend.starts == 2);
    REQUIRE_FALSE(lowest.empty());
    CHECK(*std::min_element(lowest.begin(), lowest.end()) > kFalseLowMs);
}

TEST_CASE("AC-32-6：音源變慢時最低水位跟著降，恢復後不回升；滿水位不超過 100%") {
    SnapshotFixture f;
    f.service.playFrom({f.add(QStringLiteral("t"), 8.0)}, 0);
    REQUIRE(f.measured());
    const double before = f.service.snapshot().bufferLowestMs;
    CHECK(before > kFalseLowMs);

    REQUIRE(f.holdUntil([&] { return f.service.snapshot().bufferMs < 400; }));
    REQUIRE(f.drive([&] { return f.service.snapshot().bufferLowestMs < 420; }));
    const double lowest = f.service.snapshot().bufferLowestMs;
    CHECK(lowest > 0);
    CHECK(f.service.snapshot().underruns == 0);

    REQUIRE(f.drive([&] { return f.service.snapshot().bufferMs > before - 50; }));
    const PlaybackSnapshot recovered = f.service.snapshot();
    CHECK(recovered.bufferLowestMs <= lowest);
    CHECK(recovered.bufferFullMs > 700);
    CHECK(recovered.bufferMs <= recovered.bufferFullMs);
    REQUIRE(recovered.bufferHistoryMs.size() == 1);
    CHECK(recovered.bufferHistoryMs.constFirst() == recovered.bufferLowestMs);
}

TEST_CASE("AC-32-6：真的欠載時最低水位是 0，次數和引擎一致") {
    SnapshotFixture f;
    f.service.playFrom({f.add(QStringLiteral("t"), 8.0)}, 0);
    REQUIRE(f.measured());
    REQUIRE(f.holdUntil([&] { return f.service.engine().underruns() >= 3; }));
    REQUIRE(f.drive([&] { return f.service.snapshot().bufferMs > kFalseLowMs; }));
    // 水位是即時值，次數在輪詢時才更新：最後一次輪詢之後可能又欠載過
    f.service.poll();
    const PlaybackSnapshot snapshot = f.service.snapshot();
    CHECK(snapshot.underruns == f.service.engine().underruns());
    CHECK(snapshot.bufferLowestMs == 0);
    CHECK(snapshot.bufferHistoryMs == QList<double>{0});
}

TEST_CASE("AC-32-6：跳轉、改音量、換格式、換首、曲尾都不會讓最低水位變成假的低點") {
    enum class Drain { Seek, Volume, AutoNextFormat, ManualNext };
    const Drain drain =
        GENERATE(Drain::Seek, Drain::Volume, Drain::AutoNextFormat, Drain::ManualNext);
    SnapshotFixture f;
    AudioFormat other = cd();
    other.rate = 48000;
    const double firstSeconds = drain == Drain::AutoNextFormat ? 1.5 : 6.0;
    f.service.playFrom(
        {f.add(QStringLiteral("t1"), firstSeconds), f.add(QStringLiteral("t2"), 2.0, other)}, 0);
    REQUIRE(f.measured());

    switch (drain) {
    case Drain::Seek:
        f.service.seek(3000);
        break;
    case Drain::Volume:
        f.service.setVolume(40);
        break;
    case Drain::ManualNext:
        f.service.next();
        break;
    case Drain::AutoNextFormat:
        break;
    }
    // 全程記下最低水位（含第二首曲尾沒有下一首的排空）：停止後快照就沒有值了
    double lowest = 1e9;
    double lowestLevel = 1e9;
    const auto watch = [&] {
        const PlaybackSnapshot snapshot = f.service.snapshot();
        if (snapshot.state == SnapshotState::Playing) {
            CHECK(snapshot.underruns == 0);
            lowest = std::min(lowest, snapshot.bufferLowestMs);
            lowestLevel = std::min(lowestLevel, snapshot.bufferMs);
        }
    };
    if (drain == Drain::Seek || drain == Drain::Volume) {
        const qint64 until = f.service.snapshot().playedMs + 1500;
        REQUIRE(f.drive([&] {
            watch();
            return f.service.snapshot().playedMs >= until;
        }));
    } else {
        REQUIRE(f.drive([&] {
            watch();
            return f.service.state() == State::Stopped;
        }));
        CHECK(lowestLevel < 100); // 真的排空過
    }
    CHECK(lowest > kFalseLowMs);
}

TEST_CASE("AC-37-4：換格式接續時另一條執行緒連續讀快照，不當掉、不讀到壞值") {
    /// 44.1 與 96 kHz 交替的短曲目：每首都要換掉緩衝重開裝置。
    class Alternating final : public auralis::core::NextTrackProvider {
    public:
        std::optional<EngineTrack> nextTrack() override {
            if (count >= 12) {
                return std::nullopt;
            }
            EngineTrack track;
            track.source = make(++count);
            track.token = static_cast<quint64>(count);
            return track;
        }
        static std::unique_ptr<auralis::IAudioSource> make(int index) {
            AudioFormat format = cd();
            format.rate = index % 2 == 0 ? 44100 : 96000;
            return std::make_unique<MemorySource>(
                format, makeNoise(format, static_cast<int>(format.rate / 10), 7));
        }
        int count = 0;
    };

    ProcessorChainImpl chain;
    PlaybackEngine engine(chain);
    CaptureBackend backend(fastCapture());
    Alternating provider;
    engine.setNextTrackProvider(&provider);

    std::atomic<bool> done{false};
    std::atomic<bool> ready{false};
    int reads = 0;
    int bad = 0;
    std::thread reader([&] {
        while (!ready.load()) {
            std::this_thread::yield();
        }
        while (!done.load()) {
            PlaybackSnapshot snapshot;
            const auto status = engine.status();
            auralis::core::fillSignalPath(snapshot, status);
            const auto level = engine.bufferLevel();
            const quint32 rate = status.sourceFormat.rate;
            const bool pathOk = (rate == 44100 || rate == 96000) &&
                                status.outputFormat.rate == rate &&
                                snapshot.path[PlaybackSnapshot::Output].format.rate == rate;
            // 「滿」只可能是這兩種格式的緩衝長度
            const bool fullOk = std::abs(level.fullMs - 32768 * 1000.0 / 44100) < 0.01 ||
                                std::abs(level.fullMs - 65536 * 1000.0 / 96000) < 0.01;
            const bool levelOk = level.currentMs >= 0 && level.currentMs <= level.fullMs;
            bad += pathOk && fullOk && levelOk ? 0 : 1;
            ++reads;
        }
    });
    const auto started = engine.play(Alternating::make(0), backend);
    ready = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (started && !engine.isFinished() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    done = true;
    reader.join();
    REQUIRE(started.hasValue());
    CHECK(engine.isFinished());
    engine.stop();
    CHECK(backend.sessions().size() == 13);
    CHECK(reads > 1000);
    CHECK(bad == 0);
    CHECK(engine.bufferLevel().currentMs == -1);
}
