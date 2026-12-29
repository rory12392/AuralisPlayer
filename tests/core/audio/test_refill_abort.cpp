// 填緩衝到一半時停止或再跳轉（AC-32-2，T-221）：解碼超前 2000 毫秒而轉換很慢時，停止與新的跳轉
// 不等整個緩衝填完；提早離開之後欠載計數照樣恢復，不會冒出假的欠載，也不會之後都不計。
// 轉換器、處理器與音源由測試決定何時放行，用呼叫次數判斷，不靠時間差。
#include "engine_helpers.h"
#include "fake_rate_converter.h"
#include "volume_probe.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <atomic>
#include <climits>
#include <functional>
#include <thread>

using auralis::AudioFormat;
using auralis::RateConvertResult;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::capsTo192;
using auralis::test::cd;
using auralis::test::FakeRateConverter;
using auralis::test::fastCapture;
using auralis::test::ListProvider;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::sleepMs;

namespace {

/// 2000 毫秒的緩衝要轉約 30 個區塊才填得滿；離開得夠早時只差正在轉的那一個。
constexpr int kFewCalls = 4;

bool waitFor(const std::function<bool()>& condition) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!condition() && std::chrono::steady_clock::now() < deadline) {
        sleepMs(1);
    }
    return condition();
}

/// 等跳轉後的緩衝真的填滿、回到邊播邊補。最低水位要填滿過才會再記錄，量到就是填滿了；
/// 只看目前的水位會在最後幾個區塊還沒填時就放行，那時補的靜音本來就不算欠載。
bool waitRefilled(PlaybackEngine& engine) {
    engine.takeLowestBufferMs(); // 清掉跳轉之前量到的
    int writes = 0;
    return waitFor([&] {
        writes += engine.takeLowestBufferMs() >= 0 ? 1 : 0;
        return writes >= 3;
    });
}

/// 轉到第 limit 個區塊就停住等測試放行的轉換器。
class GatedConverter final : public auralis::RateConverter {
public:
    QString name() const override { return m_inner.name(); }
    std::optional<AudioFormat> outputFormat(const AudioFormat& source,
                                            const auralis::DeviceCaps& caps) override {
        return m_inner.outputFormat(source, caps);
    }
    auralis::Result<bool> prepare(const AudioFormat& input, const AudioFormat& output) override {
        if (++m_prepares == gateAtPrepare) {
            limit = calls + 1;
        }
        return m_inner.prepare(input, output);
    }
    RateConvertResult process(const double* in, qint64 inFrames, double* out,
                              qint64 outCapacity) noexcept override {
        while (calls.load() >= limit.load()) {
            blocked = true;
            sleepMs(1);
        }
        blocked = false;
        ++calls;
        sleepMs(3);
        return m_inner.process(in, inFrames, out, outCapacity);
    }
    qint64 latencyFrames() const noexcept override { return 0; }
    RateConvertResult drain(double* out, qint64 capacity) noexcept override {
        return m_inner.drain(out, capacity);
    }
    void reset() noexcept override {
        previousResetCalls = lastResetCalls.load();
        lastResetCalls = calls.load();
        ++resets;
        if (gateAfterReset.exchange(false)) {
            limit = calls + 1;
        }
        m_inner.reset();
    }
    QString lastError() const override { return m_inner.lastError(); }

    std::atomic<int> calls{0};
    std::atomic<int> limit{INT_MAX};
    std::atomic<bool> blocked{false};
    std::atomic<bool> gateAfterReset{false};
    int gateAtPrepare = 0;
    /// 每次跳轉都會 reset()：最近兩次當時轉過幾個區塊。
    std::atomic<int> resets{0};
    std::atomic<int> previousResetCalls{0};
    std::atomic<int> lastResetCalls{0};

private:
    FakeRateConverter m_inner{0, 192000};
    int m_prepares = 0;
};

/// 引擎、慢的轉換器、2000 毫秒的解碼超前。
struct Rig {
    explicit Rig(CaptureBackend::Options options = {}) : capture(options) {
        chain.setRateConverter(converter);
        capture.setDeviceCaps(capsTo192());
        engine.setDecodeAheadMs(2000);
    }
    ~Rig() {
        converter->limit = INT_MAX;
        engine.stop();
    }
    void play(double seconds) {
        const QByteArray data = makeNoise(cd(), static_cast<int>(44100 * seconds), 3);
        REQUIRE(engine.play(std::make_unique<MemorySource>(cd(), data), capture).hasValue());
        REQUIRE(waitFor([&] { return engine.renderedFrames() > 0; }));
    }
    /// 填到一半停住時，在另一條執行緒停止（或停止前的淡出）；回傳要求之後還轉了幾個區塊。
    int callsAfterStop(bool fade) {
        const int before = converter->calls;
        std::thread stopper([&] {
            if (fade) {
                engine.fadeOut();
            }
            engine.stop();
        });
        sleepMs(200); // 停止的要求先送到，再放行
        converter->limit = INT_MAX;
        stopper.join();
        return converter->calls - before;
    }

    std::shared_ptr<GatedConverter> converter = std::make_shared<GatedConverter>();
    ProcessorChainImpl chain;
    CaptureBackend capture;
    PlaybackEngine engine{chain};
};

/// 第 gateAt 次建立處理器時停住（換曲接續時引擎在解碼執行緒建立）。
class GatedFactory final : public auralis::IProcessorFactory {
public:
    QString name() const override { return QStringLiteral("停住"); }
    std::unique_ptr<auralis::IProcessor> create() override {
        if (++m_created == gateAt) {
            blocked = true;
            while (!released.load()) {
                sleepMs(1);
            }
        }
        return std::make_unique<Processor>();
    }
    int gateAt = 2;
    std::atomic<bool> blocked{false};
    std::atomic<bool> released{false};

private:
    class Processor final : public auralis::IProcessor {
    public:
        void prepare(const AudioFormat&) override {}
        bool isActive() const noexcept override { return false; }
        QString reason() const override { return {}; }
        void process(double*, qint64, int) noexcept override {}
    };
    std::atomic<int> m_created{0};
};

/// 測試可以讓 read() 停住的音源（模擬很慢的硬碟）。
class HeldSource final : public auralis::IAudioSource {
public:
    HeldSource(QByteArray data, std::atomic<bool>& hold) : m_inner(cd(), data), m_hold(hold) {}
    AudioFormat format() const override { return m_inner.format(); }
    qint64 lengthFrames() const override { return m_inner.lengthFrames(); }
    auralis::Result<qint64> read(std::byte* dest, qint64 maxFrames) override {
        while (m_hold.load()) {
            sleepMs(1);
        }
        return m_inner.read(dest, maxFrames);
    }
    auralis::Result<qint64> seek(qint64 frame) override { return m_inner.seek(frame); }

private:
    MemorySource m_inner;
    std::atomic<bool>& m_hold;
};

} // namespace

TEST_CASE("AC-32-2：跳轉後填緩衝到一半就停止，不等填滿，也沒有假的欠載") {
    const bool fade = GENERATE(false, true);
    CAPTURE(fade);
    Rig rig;
    rig.play(30.0);
    rig.converter->gateAfterReset = true;
    REQUIRE(rig.engine.seek(44100 * 10));
    REQUIRE(waitFor([&] { return rig.converter->blocked.load(); }));
    CHECK(rig.callsAfterStop(fade) <= kFewCalls);
    CHECK(rig.engine.underruns() == 0);
}

TEST_CASE("AC-32-2：換格式後預填到一半就停止，不等填滿，也不啟動裝置") {
    const bool fade = GENERATE(false, true);
    CAPTURE(fade);
    ListProvider provider; // 要活得比引擎久
    Rig rig;
    rig.converter->gateAtPrepare = 2;
    AudioFormat other = cd();
    other.rate = 48000;
    provider.tracks.push_back(EngineTrack{
        std::make_unique<MemorySource>(other, makeNoise(other, 48000 * 20, 4)), 0, -1, 2});
    rig.engine.setNextTrackProvider(&provider);
    rig.play(0.5);
    REQUIRE(waitFor([&] { return rig.converter->blocked.load(); }));
    CHECK(rig.callsAfterStop(fade) <= kFewCalls);
    CHECK(rig.engine.underruns() == 0);
    const auto sessions = rig.capture.sessions();
    REQUIRE(sessions.size() == 2);
    CHECK(sessions[1].format.rate == 192000);
    CHECK(sessions[1].data.isEmpty());
}

TEST_CASE("AC-32-2：連續跳轉時後一次不等前一次填滿；填滿後沒有假的欠載，真的欠載照樣計") {
    Rig rig(fastCapture());
    rig.play(60.0);
    rig.converter->gateAfterReset = true;
    REQUIRE(rig.engine.seek(44100 * 10));
    REQUIRE(waitFor([&] { return rig.converter->blocked.load(); }));
    REQUIRE(rig.engine.seek(44100 * 30));
    rig.converter->limit = INT_MAX;
    REQUIRE(waitFor([&] { return rig.converter->resets.load() == 2; }));
    CHECK(rig.converter->lastResetCalls - rig.converter->previousResetCalls <= kFewCalls);
    REQUIRE(waitRefilled(rig.engine));
    CHECK(rig.engine.position().frames >= 176400 * 30);
    CHECK(rig.engine.underruns() == 0);

    rig.converter->limit = rig.converter->calls.load();
    CHECK(waitFor([&] { return rig.engine.underruns() > 0; }));
}

TEST_CASE("AC-32-2：為了新的跳轉提早離開、那次跳轉又因為換曲而放棄時，欠載計數照樣恢復") {
    std::atomic<bool> hold{false};
    auto gate = std::make_shared<GatedFactory>();
    ProcessorChainImpl chain;
    chain.add(gate, 200);
    ListProvider provider; // 要活得比引擎久
    PlaybackEngine engine(chain);
    CaptureBackend capture;
    provider.tracks.push_back(
        EngineTrack{std::make_unique<HeldSource>(makeNoise(cd(), 44100 * 20, 4), hold), 0, -1, 2});
    engine.setNextTrackProvider(&provider);
    REQUIRE(
        engine.play(std::make_unique<MemorySource>(cd(), makeNoise(cd(), 44100 * 2, 3)), capture)
            .hasValue());
    // 跳到曲尾：填緩衝時接到下一首，在建立處理器的地方停住
    REQUIRE(engine.seek(44100 * 2 - 4410));
    const bool blocked = waitFor([&] { return gate->blocked.load(); });
    const bool accepted = engine.seek(44100);
    gate->released = true;
    REQUIRE(blocked);
    REQUIRE(accepted);
    REQUIRE(waitFor([&] { return engine.position().token == 2; }));
    REQUIRE(waitRefilled(engine));
    CHECK(engine.underruns() == 0);

    hold = true;
    CHECK(waitFor([&] { return engine.underruns() > 0; }));
    hold = false;
    engine.stop();
}
