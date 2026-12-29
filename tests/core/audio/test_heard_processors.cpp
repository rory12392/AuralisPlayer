// 處理器清單、位元完美與原因跟著正在聽到的曲目換（AC-32-6，T-227）：接續時處理器在解碼端
// 就重建，status() 要等送進裝置的資料越過交界才換成下一首的；換清單到放新標記之間、換格式重開
// 裝置時也不能回報空的或別首的。正在解碼的那首照舊即時跟上設定。
#include "engine_helpers.h"
#include "signal_writer.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <atomic>
#include <deque>
#include <map>
#include <set>

using auralis::AudioFormat;
using auralis::TrackRef;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::cd;
using auralis::test::makeNoise;
using auralis::test::MemorySource;

namespace {

QString trackName(const TrackRef& track) {
    return QStringLiteral("%1#%2").arg(track.path).arg(track.subsong);
}

/// 依曲目決定作不作用的處理器（像 ReplayGain：有標籤的才作用），原因帶曲目名稱，
/// 回報了別首的看得出來。
class TrackProcessor final : public auralis::IProcessor {
public:
    explicit TrackProcessor(const std::set<QString>& tagged) : m_tagged(tagged) {}
    void prepare(const AudioFormat&) override {}
    void prepareTrack(const AudioFormat&, const TrackRef& track) override {
        m_name = trackName(track);
        m_active = m_tagged.contains(m_name);
    }
    bool isActive() const noexcept override { return m_active; }
    QString reason() const override { return QStringLiteral("增益 ") + m_name; }
    void process(double*, qint64, int) noexcept override {}

private:
    const std::set<QString>& m_tagged;
    QString m_name;
    bool m_active = false;
};

class TrackFactory final : public auralis::IProcessorFactory {
public:
    QString name() const override { return QStringLiteral("track"); }
    std::unique_ptr<auralis::IProcessor> create() override {
        return std::make_unique<TrackProcessor>(tagged);
    }
    std::set<QString> tagged;
};

/// 播放中可以開關的處理器（像等化器），記下處理過第幾首。
struct Switch {
    std::atomic<bool> on{false};
    std::atomic<int> created{0};
    std::atomic<int> processedBy{0};
};

class SwitchFactory final : public auralis::IProcessorFactory {
public:
    explicit SwitchFactory(Switch& shared) : m_shared(shared) {}
    QString name() const override { return QStringLiteral("switch"); }
    std::unique_ptr<auralis::IProcessor> create() override {
        class Processor final : public auralis::IProcessor {
        public:
            Processor(Switch& shared, int number) : m_shared(shared), m_number(number) {}
            void prepare(const AudioFormat&) override {}
            bool isActive() const noexcept override { return m_shared.on.load(); }
            QString reason() const override { return QStringLiteral("開關"); }
            void process(double*, qint64, int) noexcept override {
                m_shared.processedBy.store(m_number);
            }

        private:
            Switch& m_shared;
            int m_number;
        };
        return std::make_unique<Processor>(m_shared, ++m_shared.created);
    }

private:
    Switch& m_shared;
};

/// 開裝置要一段時間的 Capture（真的裝置重開約幾十到幾百毫秒）：換格式時處理器已經換掉、
/// 標記還是前一首的空窗才夠長，讀得到。
class SlowOpenBackend final : public auralis::IOutputBackend {
public:
    explicit SlowOpenBackend(CaptureBackend& inner) : m_inner(inner) {}
    QString name() const override { return m_inner.name(); }
    auralis::Result<AudioFormat> open(const AudioFormat& requested) override {
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
        return m_inner.open(requested);
    }
    auralis::Result<bool> start(auralis::IRenderSource& source) override {
        return m_inner.start(source);
    }
    void stop() noexcept override { m_inner.stop(); }
    void close() noexcept override { m_inner.close(); }

private:
    CaptureBackend& m_inner;
};

class ListProvider final : public auralis::core::NextTrackProvider {
public:
    std::optional<EngineTrack> nextTrack() override {
        if (tracks.empty()) {
            return std::nullopt;
        }
        EngineTrack next = std::move(tracks.front());
        tracks.pop_front();
        return next;
    }
    std::deque<EngineTrack> tracks;
};

EngineTrack makeTrack(const AudioFormat& format, double seconds, quint64 token, TrackRef ref) {
    EngineTrack track;
    track.source = std::make_unique<MemorySource>(
        format, makeNoise(format, static_cast<int>(format.rate * seconds), 7));
    track.token = token;
    track.track = std::move(ref);
    return track;
}

CaptureBackend::Options realTime() {
    CaptureBackend::Options options;
    options.maxCaptureSeconds = 1;
    return options;
}

template <typename Condition> bool waitFor(const Condition& condition) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!condition() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return condition();
}

/// 另一條執行緒連續讀 status()，和每首該有的清單比對。
class StatusReader {
public:
    StatusReader(const PlaybackEngine& engine, std::map<quint64, QStringList> expected)
        : m_engine(engine), m_expected(std::move(expected)), m_thread([this] { run(); }) {}
    ~StatusReader() { stop(); }
    void stop() {
        m_done = true;
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }
    /// 以下在 stop() 之後讀。
    std::map<quint64, int> seen;
    int mismatched = 0;   ///< 前後讀到同一個 token，清單卻不是那首的
    int foreign = 0;      ///< 不是任何一首的完整清單
    int inconsistent = 0; ///< 同一次讀到的清單、原因、位元完美互相矛盾

private:
    void run() {
        while (!m_done) {
            const quint64 before = m_engine.position().token;
            const PlaybackEngine::Status status = m_engine.status();
            const quint64 after = m_engine.position().token;
            const bool known =
                std::any_of(m_expected.begin(), m_expected.end(),
                            [&](const auto& entry) { return entry.second == status.processors; });
            foreign += known ? 0 : 1;
            const bool consistent = status.reasons == status.processors &&
                                    status.bitPerfect == status.processors.isEmpty();
            inconsistent += consistent ? 0 : 1;
            if (before == after && before != 0) {
                seen[before] += 1;
                mismatched += status.processors == m_expected.at(before) ? 0 : 1;
            }
        }
    }

    const PlaybackEngine& m_engine;
    std::map<quint64, QStringList> m_expected;
    std::atomic<bool> m_done{false};
    std::thread m_thread;
};

void checkReader(const StatusReader& reader, std::initializer_list<quint64> tokens) {
    for (const quint64 token : tokens) {
        CAPTURE(token);
        CHECK(reader.seen.contains(token));
        CHECK((reader.seen.contains(token) && reader.seen.at(token) > 20));
    }
    CHECK(reader.mismatched == 0);
    CHECK(reader.foreign == 0);
    CHECK(reader.inconsistent == 0);
}

} // namespace

TEST_CASE("AC-32-6：處理器狀態不同的兩首接續，位元完美、原因與處理器在聽到下一首時才換") {
    const int ahead = GENERATE(500, 2000);
    const bool firstTagged = GENERATE(true, false);
    const bool reopen = GENERATE(false, true);
    CAPTURE(ahead, firstTagged, reopen);
    const AudioFormat second = reopen ? AudioFormat{48000, 24, 32, 2, false, 0} : cd();
    const TrackRef a{QStringLiteral("a"), 0};
    const TrackRef b{QStringLiteral("b"), 0};
    auto factory = std::make_shared<TrackFactory>();
    factory->tagged = {trackName(firstTagged ? a : b)};
    const QStringList list{QStringLiteral("增益 ") + trackName(firstTagged ? a : b)};
    const std::map<quint64, QStringList> expected{{1, firstTagged ? list : QStringList()},
                                                  {2, firstTagged ? QStringList() : list}};
    ProcessorChainImpl chain;
    chain.add(factory, 100);
    PlaybackEngine engine(chain);
    engine.setDecodeAheadMs(ahead);
    ListProvider provider;
    provider.tracks.push_back(makeTrack(second, 0.6, 2, b));
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(realTime());
    SlowOpenBackend backend(capture);

    const auto started = engine.play(makeTrack(cd(), 1.0, 1, a), backend);
    REQUIRE(started.hasValue());
    CHECK(started.value().processors == expected.at(1));
    CHECK(started.value().bitPerfect == expected.at(1).isEmpty());
    StatusReader reader(engine, expected);
    const bool finished = waitFor([&] { return engine.isFinished(); });
    reader.stop();
    engine.stop();
    REQUIRE(finished);
    CHECK(capture.sessions().size() == (reopen ? 2 : 1));
    checkReader(reader, {1, 2});
}

TEST_CASE("AC-32-6：CUE 同檔兩軌接續時，處理器狀態在聽到下一軌時才換") {
    const bool firstTagged = GENERATE(true, false);
    CAPTURE(firstTagged);
    const TrackRef a{QStringLiteral("album"), 1};
    const TrackRef b{QStringLiteral("album"), 2};
    auto factory = std::make_shared<TrackFactory>();
    factory->tagged = {trackName(firstTagged ? a : b)};
    const QStringList list{QStringLiteral("增益 ") + trackName(firstTagged ? a : b)};
    ProcessorChainImpl chain;
    chain.add(factory, 100);
    PlaybackEngine engine(chain);
    engine.setDecodeAheadMs(2000);
    EngineTrack first = makeTrack(cd(), 2.0, 1, a);
    first.endFrame = 44100;
    EngineTrack next = makeTrack(cd(), 2.0, 2, b);
    next.startFrame = 44100;
    next.endFrame = 44100 + 30000;
    ListProvider provider;
    provider.tracks.push_back(std::move(next));
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(realTime());
    REQUIRE(engine.play(std::move(first), capture).hasValue());
    const std::map<quint64, QStringList> expected{{1, firstTagged ? list : QStringList()},
                                                  {2, firstTagged ? QStringList() : list}};
    StatusReader reader(engine, expected);
    const bool finished = waitFor([&] { return engine.isFinished(); });
    reader.stop();
    engine.stop();
    REQUIRE(finished);
    checkReader(reader, {1, 2});
}

TEST_CASE("AC-32-6：單曲循環接續時，處理器狀態一直是這首的，不出現空的") {
    const TrackRef a{QStringLiteral("a"), 0};
    auto factory = std::make_shared<TrackFactory>();
    factory->tagged = {trackName(a)};
    const QStringList list{QStringLiteral("增益 ") + trackName(a)};
    ProcessorChainImpl chain;
    chain.add(factory, 100);
    PlaybackEngine engine(chain);
    engine.setDecodeAheadMs(500);
    ListProvider provider;
    provider.tracks.push_back(makeTrack(cd(), 0.5, 2, a));
    provider.tracks.push_back(makeTrack(cd(), 0.5, 3, a));
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(realTime());
    REQUIRE(engine.play(makeTrack(cd(), 0.5, 1, a), capture).hasValue());
    StatusReader reader(engine, {{1, list}, {2, list}, {3, list}});
    const bool finished = waitFor([&] { return engine.isFinished(); });
    reader.stop();
    engine.stop();
    REQUIRE(finished);
    checkReader(reader, {1, 2, 3});
}

TEST_CASE("AC-32-6：接續前後各跳轉一次，處理器狀態一直是正在聽的那首的") {
    const bool firstTagged = GENERATE(true, false);
    CAPTURE(firstTagged);
    const TrackRef a{QStringLiteral("a"), 0};
    const TrackRef b{QStringLiteral("b"), 0};
    auto factory = std::make_shared<TrackFactory>();
    factory->tagged = {trackName(firstTagged ? a : b)};
    const QStringList list{QStringLiteral("增益 ") + trackName(firstTagged ? a : b)};
    const QStringList listA = firstTagged ? list : QStringList();
    const QStringList listB = firstTagged ? QStringList() : list;
    ProcessorChainImpl chain;
    chain.add(factory, 100);
    PlaybackEngine engine(chain);
    engine.setDecodeAheadMs(500);
    ListProvider provider;
    provider.tracks.push_back(makeTrack(cd(), 8.0, 2, b));
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(realTime());
    REQUIRE(engine.play(makeTrack(cd(), 8.0, 1, a), capture).hasValue());
    StatusReader reader(engine, {{1, listA}, {2, listB}});
    // 第一首還在解碼：跳到離結尾 1 秒，之後照常接到第二首
    const bool soughtFirst = engine.seek(44100 * 7);
    const QStringList afterFirst = engine.status().processors;
    const bool joined = waitFor([&] { return engine.position().token == 2; });
    const bool soughtSecond = engine.seek(44100 * 7);
    const QStringList afterSecond = engine.status().processors;
    const bool finished = waitFor([&] { return engine.isFinished(); });
    reader.stop();
    engine.stop();
    CHECK(soughtFirst);
    CHECK(afterFirst == listA);
    REQUIRE(joined);
    CHECK(soughtSecond);
    CHECK(afterSecond == listB);
    REQUIRE(finished);
    checkReader(reader, {1, 2});
}

TEST_CASE("AC-32-6：播放中開關處理器，正在解碼的那首立刻跟上，已經解碼完的那首不變") {
    Switch shared;
    ProcessorChainImpl chain;
    chain.add(std::make_shared<SwitchFactory>(shared), 200);
    ListProvider provider; // 要活得比引擎久
    PlaybackEngine engine(chain);
    engine.setDecodeAheadMs(2000);
    provider.tracks.push_back(makeTrack(cd(), 8.0, 2, {QStringLiteral("b"), 0}));
    engine.setNextTrackProvider(&provider);
    CaptureBackend capture(realTime());
    REQUIRE(engine.play(makeTrack(cd(), 5.0, 1, {QStringLiteral("a"), 0}), capture).hasValue());
    const QStringList on{QStringLiteral("開關")};
    const auto toggle = [&](bool value) {
        shared.on = value;
        chain.requestRedo();
    };
    // 第一首還在解碼（預填約 3 秒，還有約 2 秒沒解）：每次改了馬上讀就是新的
    CHECK(engine.status().bitPerfect);
    toggle(true);
    CHECK(engine.status().processors == on);
    CHECK_FALSE(engine.status().bitPerfect);
    toggle(false);
    CHECK(engine.status().processors.isEmpty());
    CHECK(engine.status().bitPerfect);
    toggle(true);
    CHECK(engine.status().processors == on);
    // 第二首的處理器開始處理：第一首已經解碼完、還在聽，那些資料是開著時處理的
    REQUIRE(waitFor([&] { return shared.processedBy.load() == 2; }));
    toggle(false);
    const PlaybackEngine::Status heard = engine.status();
    REQUIRE(engine.position().token == 1);
    CHECK(heard.processors == on);
    CHECK(heard.reasons == on);
    CHECK_FALSE(heard.bitPerfect);
    // 聽到第二首：照目前的設定，之後的開關又立刻跟上
    REQUIRE(waitFor([&] { return engine.position().token == 2; }));
    CHECK(engine.status().processors.isEmpty());
    CHECK(engine.status().bitPerfect);
    toggle(true);
    CHECK(engine.status().processors == on);
    engine.stop();
}
