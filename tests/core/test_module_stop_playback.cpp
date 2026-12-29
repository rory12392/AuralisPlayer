// 播放中收掉模組（T-260，US-32）：模組的 stop() 之前播放就要真的停下來，解碼、開始播放、
// 準備下一首與預讀的執行緒之後都不能再碰模組註冊的東西；收完之後也不能再開始播放。
#include "library/migration_test_helpers.h"
#include "library/migrator.h"
#include "modules/module_manager.h"
#include "playback/next_track_fixture.h"

#include <QTemporaryDir>

using auralis::core::CoreServices;
using auralis::core::ModuleManager;
using auralis::core::ModuleRegistration;

namespace {

/// 測試與假模組共用的紀錄：模組停了之後才被呼叫、或模組停的時候還沒回來的，都算 lateCalls。
struct Probe {
    std::atomic<bool> stopping{false}; ///< 測試馬上要呼叫 stopAll()
    std::atomic<bool> stopped{false};  ///< 模組的 stop() 開始了
    std::atomic<bool> held{false};
    std::atomic<int> inside{0}; ///< 停在 hold() 裡的呼叫
    std::atomic<int> prepared{0};
    std::atomic<int> lateCalls{0};
    std::function<void(auralis::ModuleHost&)> onStop;

    void touch() {
        if (stopped.load()) {
            ++lateCalls;
        }
    }
    /// 模擬很慢的硬碟：停到測試要收模組為止，再多留一下。核心沒有等這個呼叫回來的話，模組的
    /// stop() 會在這段時間裡開始；有等的話一定不會，和電腦忙不忙無關。
    void hold() {
        ++inside;
        held = true;
        waitUntil([this] { return stopping.load(); }, 10000);
        waitUntil([this] { return stopped.load(); }, 500);
        --inside;
    }
    void stop() {
        stopped = true;
        lateCalls += inside.load();
    }
};

/// 模組工廠是函式指標（不能帶狀態），所以放在這裡；每個測試自己設定。
Probe* g_probe = nullptr;

class ProbeProcessor final : public auralis::IProcessor {
public:
    explicit ProbeProcessor(Probe& probe) : m_probe(probe) {}
    void prepare(const AudioFormat&) override {}
    void prepareTrack(const AudioFormat&, const TrackRef&) override {
        ++m_probe.prepared;
        m_probe.touch();
    }
    bool isActive() const noexcept override { return true; }
    QString reason() const override { return QStringLiteral("測試"); }
    void process(double*, qint64, int) noexcept override { m_probe.touch(); }

private:
    Probe& m_probe;
};

class ProbeProcessorFactory final : public auralis::IProcessorFactory {
public:
    explicit ProbeProcessorFactory(Probe& probe) : m_probe(probe) {}
    QString name() const override { return QStringLiteral("測試"); }
    std::unique_ptr<auralis::IProcessor> create() override {
        m_probe.touch();
        return std::make_unique<ProbeProcessor>(m_probe);
    }

private:
    Probe& m_probe;
};

/// 模組的音源：副檔名 .held 的開檔停在 hold()；.pre 的停在預讀問它收不收內容的時候。
class HeldSources final : public auralis::ISourceFactory {
public:
    HeldSources(Probe& probe, bool content) : m_probe(probe), m_content(content) {}
    QString name() const override { return QStringLiteral("測試音源"); }
    QStringList extensions() const override {
        return {m_content ? QStringLiteral("pre") : QStringLiteral("held")};
    }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>> open(const QString&) override {
        if (!m_content) {
            m_probe.hold();
        }
        return std::unique_ptr<auralis::IAudioSource>(
            std::make_unique<MemorySource>(cd(), makeNoise(cd(), 44100, 3)));
    }
    bool acceptsContent() const override {
        if (m_content) {
            m_probe.hold();
        }
        return false;
    }

private:
    Probe& m_probe;
    const bool m_content;
};

class ProbeModule final : public auralis::IModule {
public:
    auralis::ModuleInfo info() const override { return {QStringLiteral("PROBE"), {}, {}}; }
    void start(auralis::ModuleHost& host) override {
        m_host = &host;
        host.processors().add(std::make_shared<ProbeProcessorFactory>(*g_probe), 100);
        host.sources().add(std::make_shared<HeldSources>(*g_probe, false));
        host.sources().add(std::make_shared<HeldSources>(*g_probe, true));
    }
    void stop() noexcept override {
        g_probe->stop();
        if (g_probe->onStop) {
            g_probe->onStop(*m_host);
        }
    }

private:
    auralis::ModuleHost* m_host = nullptr;
};

/// 核心服務加一個假模組；輸出是 Capture，不碰真的裝置。
struct StopFixture {
    StopFixture() {
        g_probe = &probe;
        services.databasePath = databasePath;
        services.sources.add(files);
        services.playback.setOutputBackend(std::make_unique<TestBackend>(device));
        QObject::connect(&services.playback, &PlaybackServiceImpl::engineInUseChanged,
                         &services.playback, [this](bool inUse) {
                             if (!inUse) {
                                 events << QStringLiteral("引擎停好，裝置關著：%1").arg(closed());
                             }
                         });
        QObject::connect(&services.playback, &PlaybackService::stateChanged, &services.playback,
                         [this](State state) {
                             if (state == State::Stopped) {
                                 events << QStringLiteral("停止");
                             }
                         });
        manager.startAll();
    }

    /// 測試資料庫（播放紀錄要寫）；QCoreApplication 也在這裡建好。
    static QString newDatabase(const QTemporaryDir& dir) {
        const Fixture app;
        const QString path = dir.filePath(QStringLiteral("library.db"));
        REQUIRE(auralis::core::migrateDatabase(path).hasValue());
        return path;
    }
    TrackRef add(const char* name, double seconds) {
        const QString path = QString::fromLatin1(name) + QStringLiteral(".mem");
        const int frames = static_cast<int>(44100 * seconds);
        files->tracks[path] = {cd(), makeNoise(cd(), frames, static_cast<quint32>(name[0]))};
        return TrackRef{path, 0};
    }
    void play(const QList<TrackRef>& list) {
        services.playback.playFrom(list, 0);
        services.playback.waitForStart();
        REQUIRE(services.playback.state() == State::Playing);
    }
    bool closed() const { return device.opens.load() == device.closes.load(); }
    void stopAll() {
        probe.stopping = true;
        manager.stopAll();
    }

    Probe probe;
    QStringList events;
    DeviceState device;
    std::shared_ptr<MemoryFactory> files = std::make_shared<MemoryFactory>();
    QTemporaryDir dir{auralis::test::testRoot() + QStringLiteral("/module-stop-XXXXXX")};
    QString databasePath = newDatabase(dir);
    CoreServices services;
    ModuleManager manager{services,
                          dir.filePath(QStringLiteral("settings.ini")),
                          {{QStringLiteral("PROBE"), []() -> std::unique_ptr<auralis::IModule> {
                                return std::make_unique<ProbeModule>();
                            }}}};
};

} // namespace

TEST_CASE("US-32：一直換曲時收掉模組，之後不再呼叫模組的處理器") {
    StopFixture f;
    f.services.playback.setRepeatMode(RepeatMode::All); // 不會自己播完
    f.play({f.add("a", 0.05), f.add("b", 0.05), f.add("c", 0.05)});
    REQUIRE(waitUntil([&] { return f.probe.prepared.load() >= 6; }));
    // 播放還在跑的話在這裡等到它呼叫處理器；停好了就不用等
    f.probe.onStop = [&](auralis::ModuleHost&) {
        waitUntil([&] { return f.probe.lateCalls.load() > 0 || f.closed(); });
    };
    f.stopAll();
    CHECK(f.probe.lateCalls.load() == 0);
    CHECK(f.closed());
    CHECK(f.services.playback.state() == State::Stopped);
}

TEST_CASE("US-32：收模組時等開始播放、準備下一首與預讀的執行緒用完模組的音源") {
    StopFixture f;
    PlaybackServiceImpl& playback = f.services.playback;
    SECTION("正在開要播的那首") {
        playback.playFrom({TrackRef{QStringLiteral("a.held"), 0}}, 0);
    }
    SECTION("正在開下一首") {
        f.play({f.add("a", 5.0), TrackRef{QStringLiteral("b.held"), 0}});
    }
    SECTION("正在預讀下一首") {
        f.device.speed = 1.0; // 第一首剩 30 秒以上：引擎還不會要下一首
        f.play({f.add("a", 60.0), TrackRef{QStringLiteral("b.pre"), 0}});
        playback.setMemoryPlayback(true, qint64{1} << 30);
    }
    REQUIRE(waitUntil([&] { return f.probe.held.load(); }));
    f.stopAll();
    CHECK(f.probe.lateCalls.load() == 0);
    CHECK(f.closed());
    CHECK(playback.state() == State::Stopped);
}

TEST_CASE("US-32：收掉模組之後不能再開始播放，等開始播放的呼叫也不會卡住") {
    StopFixture f;
    const QList<TrackRef> list{f.add("a", 5.0), f.add("b", 5.0)};
    f.play(list);
    PlaybackServiceImpl& playback = f.services.playback;
    f.probe.onStop = [&](auralis::ModuleHost& host) {
        host.playback().play();
    };
    f.stopAll();
    const int opens = f.device.opens.load();
    playback.playFrom(list, 1);
    playback.next();
    playback.play();
    playback.seek(1000);
    playback.setMemoryPlayback(true, qint64{1} << 30);
    playback.waitForStart();
    QCoreApplication::processEvents();
    CHECK(playback.state() == State::Stopped);
    CHECK(f.device.opens.load() == opens);
    CHECK(f.closed());
    CHECK(f.probe.lateCalls.load() == 0);
}

TEST_CASE("AC-25-3：收模組時引擎停好才發訊號，模組停之前就看得到停止；重複收不再發") {
    StopFixture f;
    f.play({f.add("a", 60.0)});
    f.probe.onStop = [&](auralis::ModuleHost&) {
        f.events << QStringLiteral("收模組");
    };
    f.stopAll();
    f.stopAll();
    CHECK(f.events == QStringList{QStringLiteral("引擎停好，裝置關著：1"), QStringLiteral("停止"),
                                  QStringLiteral("收模組")});
}

TEST_CASE("AC-30-6：播放中收掉模組再關閉程式，播放紀錄只有一筆，是實際聽的時間") {
    const Fixture app; // 只借它建立 QCoreApplication
    const QTemporaryDir keep(auralis::test::testRoot() + QStringLiteral("/module-played-XXXXXX"));
    const QString path = StopFixture::newDatabase(keep);
    qint64 listened = 0;
    {
        StopFixture f;
        f.services.databasePath = path; // 寫進比核心服務活得久的資料庫
        f.play({f.add("a", 4.0)});
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (f.services.playHistory.listenedMs() < 2600 &&
               std::chrono::steady_clock::now() < deadline) {
            QCoreApplication::processEvents();
            f.services.playback.poll();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        listened = f.services.playHistory.listenedMs();
        f.stopAll();
        CHECK(f.services.playHistory.listenedMs() == listened);
    }
    REQUIRE(listened >= 2600);
    const auto rows =
        auralis::test::allRows(path, QStringLiteral("SELECT listened_ms FROM play_events"));
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].at(0).toLongLong() == listened);
}
