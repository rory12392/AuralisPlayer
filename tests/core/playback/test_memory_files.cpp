// 記憶體播放用真的音檔（US-32 AC-32-1）：FLAC、DSF、一個整軌檔的兩個 CUE 分軌。讀完後把檔案改名，
// 照樣播下去、沒有再讀，送出的資料和關閉時逐位元相同。
#include "output_fixture.h"

#include "../audio/dop_test_sink.h"
#include "../audio/stall_source.h"
#include "../library/library_fixtures.h"
#include "../waveform/waveform_fixtures.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>

using auralis::core::FileContentReader;
using auralis::test::encodeFile;
using auralis::test::flushToDisk;
using auralis::test::freshTestDir;
using auralis::test::waitUntil;
using Item = auralis::LowInterferenceStatus::Item;

namespace {

/// 真的讀檔，另外數開了幾次、讀了幾塊。
class CountingReader final : public FileContentReader {
public:
    auralis::Result<std::unique_ptr<File>> open(const QString& path) override {
        ++opens;
        auto opened = FileContentReader::open(path);
        if (!opened) {
            return opened.error();
        }
        return std::unique_ptr<File>(std::make_unique<Counted>(std::move(opened).value(), reads));
    }
    std::atomic<int> opens{0};
    std::atomic<int> reads{0};

private:
    class Counted final : public File {
    public:
        Counted(std::unique_ptr<File> inner, std::atomic<int>& reads)
            : m_inner(std::move(inner)), m_reads(reads) {}
        auralis::Result<Stamp> stamp() override { return m_inner->stamp(); }
        auralis::Result<qint64> read(std::byte* dest, qint64 bytes) override {
            ++m_reads;
            return m_inner->read(dest, bytes);
        }

    private:
        std::unique_ptr<File> m_inner;
        std::atomic<int>& m_reads;
    };
};

/// 照原本的工廠開，另外數從記憶體開好幾次。
class CountingFactory final : public auralis::ISourceFactory {
public:
    explicit CountingFactory(std::shared_ptr<auralis::ISourceFactory> inner)
        : m_inner(std::move(inner)) {}
    QString name() const override { return m_inner->name(); }
    QStringList extensions() const override { return m_inner->extensions(); }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>> open(const QString& path) override {
        return m_inner->open(path);
    }
    bool acceptsContent() const override { return m_inner->acceptsContent(); }
    auralis::Result<std::unique_ptr<auralis::IAudioSource>>
    openContent(const QString& path, std::shared_ptr<const auralis::FileContent> content) override {
        auto opened = m_inner->openContent(path, std::move(content));
        ++contentOpens;
        return opened;
    }
    std::atomic<int> contentOpens{0};

private:
    std::shared_ptr<auralis::ISourceFactory> m_inner;
};

/// 播 first（從第 33 秒）接 second，播到第二首的第 1 秒；audio 是會被改名的音訊檔。
struct Run {
    QByteArray sent;
    int opens = 0;
};
Run playPair(bool memory, const TrackRef& first, const TrackRef& second, const QStringList& audio) {
    Fixture f;
    SourceRegistryImpl sources; // 真的 FFmpeg 音源
    sources.add(auralis::test::dsdFactory());
    const auto factory = std::make_shared<CountingFactory>(sources.find(audio.first()));
    sources.add(factory);
    f.outputs.setDsdSink(std::make_shared<auralis::test::StatelessDopSink>());
    PlaybackServiceImpl service{sources, f.outputs, f.processors, 17};
    auto reader = std::make_shared<CountingReader>();
    service.contentCache().setReader(reader);
    auto capture = std::make_unique<CaptureBackend>(fastCapture());
    CaptureBackend* backend = capture.get();
    service.setOutputBackend(std::move(capture));
    service.setMemoryPlayback(memory, qint64{2} << 30);
    const auto drive = [&](const std::function<bool()>& condition) {
        return waitUntil([&] {
            QCoreApplication::processEvents();
            service.poll();
            service.waitForStart();
            return condition();
        });
    };
    service.playFrom({first, second}, 0);
    service.waitForStart();
    REQUIRE(service.state() == State::Playing);
    const auto ready = [&] {
        return std::all_of(audio.begin(), audio.end(), [&](const QString& path) {
            return service.contentCache().find(path).content != nullptr;
        });
    };
    if (memory) {
        REQUIRE(drive(ready));
        CHECK(service.snapshot().lowInterference.memoryPlayback == Item::On);
    }
    service.pause();
    service.seek(33000);
    const int opened = factory->contentOpens;
    service.play();
    service.waitForStart();
    REQUIRE(service.state() == State::Playing);
    if (memory) {
        // .cue 每次開都會確認音訊檔還在：等這首與下一首都開好才改名
        REQUIRE(waitUntil([&] { return factory->contentOpens >= opened + 2; }));
        for (const QString& path : audio) {
            REQUIRE(QFile::rename(path, path + QStringLiteral(".moved")));
        }
    }
    const int reads = reader->reads;
    REQUIRE(drive([&] { return service.currentIndex() == 1 && service.positionMs() >= 1000; }));
    CHECK(service.engine().underruns() == 0);
    CHECK((service.snapshot().lowInterference.memoryPlayback == Item::On) == memory);
    CHECK(reader->reads == reads);
    service.stop();
    if (memory) {
        for (const QString& path : audio) {
            REQUIRE(QFile::rename(path + QStringLiteral(".moved"), path));
        }
    }
    return {backend->captured(), reader->opens};
}

void checkSameAsOff(const TrackRef& first, const TrackRef& second, const QStringList& audio) {
    const Run on = playPair(true, first, second, audio);
    const Run off = playPair(false, first, second, audio);
    const qsizetype common = std::min(on.sent.size(), off.sent.size());
    REQUIRE(common > 0);
    CHECK(on.sent.left(common) == off.sent.left(common));
    CHECK(on.opens == audio.size()); // 每個音訊檔一次
    CHECK(off.opens == 0);
}

void writeNoiseFlac(const QString& path, int seconds, quint32 seed) {
    const QString why =
        encodeFile(path, "flac", "flac", cd(), makeNoise(cd(), 44100 * seconds, seed));
    INFO(why.toStdString());
    REQUIRE(why.isEmpty());
    REQUIRE(flushToDisk(path));
}

} // namespace

TEST_CASE("AC-32-1：FLAC 讀完後改名，接續播放和關閉時逐位元相同，沒有再讀") {
    const QString dir = freshTestDir(QStringLiteral("t-222-flac"));
    const QString a = dir + QStringLiteral("\\a.flac");
    const QString b = dir + QStringLiteral("\\b.flac");
    writeNoiseFlac(a, 34, 1);
    writeNoiseFlac(b, 34, 2);
    checkSameAsOff({a, 0}, {b, 0}, {a, b});
}

TEST_CASE("AC-32-1：DSF 讀完後改名，接續播放和關閉時逐位元相同，沒有再讀") {
    const QString dir = freshTestDir(QStringLiteral("t-222-dsf"));
    const QString a = dir + QStringLiteral("\\a.dsf");
    const QString b = dir + QStringLiteral("\\b.dsf");
    const auto write = [](const QString& path, quint8 seed) {
        std::vector<auralis::test::DsdSegment> segments;
        for (int i = 0; i < 34 * 4; ++i) {
            segments.push_back({0.25, static_cast<quint8>(seed + i)});
        }
        auralis::test::writeDsdSegments(path, 1, segments);
        REQUIRE(flushToDisk(path));
    };
    write(a, 1);
    write(b, 101);
    checkSameAsOff({a, 0}, {b, 0}, {a, b});
}

TEST_CASE("AC-32-1：整軌檔的兩個 CUE 分軌只讀一次，改名後照樣接下去，和關閉時逐位元相同") {
    const QString dir = freshTestDir(QStringLiteral("t-222-cue"));
    const QString album = dir + QStringLiteral("\\album.flac");
    const QString cue = dir + QStringLiteral("\\album.cue");
    writeNoiseFlac(album, 68, 3);
    auralis::test::writeBytes(cue, "FILE \"album.flac\" WAVE\r\n"
                                   "  TRACK 01 AUDIO\r\n    INDEX 01 00:00:00\r\n"
                                   "  TRACK 02 AUDIO\r\n    INDEX 01 00:34:00\r\n");
    checkSameAsOff({cue, 1}, {cue, 2}, {album});
}
