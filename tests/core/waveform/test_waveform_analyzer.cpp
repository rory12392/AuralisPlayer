// 波形輪廓的分析（AC-37-5，T-235）：已知音檔的輪廓、CUE 分軌只算自己那段、DSD 的位元密度、
// 取消、損毀與截斷的檔案，以及分析不寫入音樂資料夾。
#include "../audio/engine_helpers.h"
#include "cue_fixtures.h"
#include "library_fixtures.h"
#include "waveform_fixtures.h"

#include "audio/source_registry_impl.h"
#include "waveform/waveform_analyzer.h"

#include <catch2/catch_test_macros.hpp>

#include <QCryptographicHash>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#include <filesystem>
#include <limits>

using namespace auralis;
using namespace auralis::core;
using namespace auralis::test;

namespace {

const auto kNever = [] {
    return false;
};

QByteArray peaksOf(const TrackRef& track) {
    SourceRegistryImpl sources;
    sources.add(dsdFactory());
    const auto source = sources.openTrack(track);
    REQUIRE(source.hasValue());
    const auto peaks = analyzeWaveform(*source.value(), kNever);
    REQUIRE(peaks.hasValue());
    REQUIRE(peaks.value().size() == kWaveformPoints);
    return peaks.value();
}

QByteArray peaksOfPcm(const AudioFormat& format, const QByteArray& pcm) {
    MemorySource source(format, pcm);
    const auto peaks = analyzeWaveform(source, kNever);
    REQUIRE(peaks.hasValue());
    REQUIRE(peaks.value().size() == kWaveformPoints);
    return peaks.value();
}

/// 宣告的長度可以和實際交出的不同的音源。
class DeclaredLength final : public IAudioSource {
public:
    DeclaredLength(qint64 declared, double seconds)
        : m_inner(cd(), segmentsPcm(cd(), {{seconds, 0.5}})), m_declared(declared) {}
    AudioFormat format() const override { return m_inner.format(); }
    qint64 lengthFrames() const override { return m_declared; }
    Result<qint64> read(std::byte* dest, qint64 maxFrames) override {
        return m_inner.read(dest, maxFrames);
    }
    Result<qint64> seek(qint64 frame) override { return m_inner.seek(frame); }

private:
    MemorySource m_inner;
    qint64 m_declared;
};

/// 資料夾裡每個項目的路徑、大小、修改時間與內容雜湊。
QStringList folderState(const QString& folder) {
    QStringList state;
    QDirIterator entries(folder, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot,
                         QDirIterator::Subdirectories);
    while (entries.hasNext()) {
        const QFileInfo info = entries.nextFileInfo();
        QByteArray hash;
        if (QFile file(info.filePath()); info.isFile() && file.open(QIODevice::ReadOnly)) {
            hash = QCryptographicHash::hash(file.readAll(), QCryptographicHash::Sha256).toHex();
        }
        // 直接問檔案本身：列舉資料夾得到的時間是 NTFS 晚一點才更新的那一份
        const auto modified = std::filesystem::last_write_time(info.filesystemFilePath());
        state << QStringLiteral("%1|%2|%3|%4")
                     .arg(info.filePath())
                     .arg(info.size())
                     .arg(modified.time_since_epoch().count())
                     .arg(QString::fromLatin1(hash));
    }
    state.sort();
    return state;
}

} // namespace

TEST_CASE("AC-37-5：靜音、固定振幅與前半大後半小的 FLAC，輪廓和已知的振幅相同") {
    const QString dir = freshTestDir(QStringLiteral("t-235-known"));
    for (const auto& [rate, bits] : {std::pair{44100, 16}, std::pair{96000, 24}}) {
        INFO(rate << " Hz / " << bits << " bit");
        const AudioFormat format =
            pcmFormat(static_cast<quint32>(rate), static_cast<quint16>(bits));
        const QString path = dir + QStringLiteral("\\%1.flac").arg(rate);
        writeSegmentsFlac(path, format, segmentsPcm(format, {{2.0, 0.0}}));
        CHECK(peaksNear(peaksOf({path, 0}), 0, kWaveformPoints, 0.0, 0));

        writeSegmentsFlac(path, format, segmentsPcm(format, {{2.0, 0.5}}));
        CHECK(peaksNear(peaksOf({path, 0}), 0, kWaveformPoints, 0.5));

        writeSegmentsFlac(path, format, segmentsPcm(format, {{1.5, 0.8}, {1.5, 0.2}}));
        const QByteArray peaks = peaksOf({path, 0});
        CHECK(peaksNear(peaks, 0, 500, 0.8));
        CHECK(peaksNear(peaks, 501, kWaveformPoints, 0.2));
    }
}

TEST_CASE("AC-37-5：每一點都是那一段的峰值，多聲道取最大的聲道，滿刻度與超過滿刻度是 255") {
    // 只有右聲道、只在第 300 點中間有一個樣本
    const AudioFormat format = pcmFormat(100000, 16);
    QByteArray pcm = segmentsPcm(format, {{10.0, 0.0}});
    auto* samples = reinterpret_cast<qint16*>(pcm.data());
    samples[(300 * 1000 + 500) * 2 + 1] = std::numeric_limits<qint16>::min();
    const QByteArray peaks = peaksOfPcm(format, pcm);
    CHECK(static_cast<unsigned char>(peaks.at(300)) == 255);
    CHECK(peaksNear(peaks, 0, 300, 0.0, 0));
    CHECK(peaksNear(peaks, 301, kWaveformPoints, 0.0, 0));

    // 浮點可以超過 1，NaN 不影響
    const AudioFormat floating = pcmFormat(44100, 32, true);
    pcm = segmentsPcm(floating, {{1.0, 0.25}, {1.0, 3.0}});
    reinterpret_cast<float*>(pcm.data())[100] = std::numeric_limits<float>::quiet_NaN();
    const QByteArray floatPeaks = peaksOfPcm(floating, pcm);
    CHECK(peaksNear(floatPeaks, 0, 500, 0.25));
    CHECK(peaksNear(floatPeaks, 500, kWaveformPoints, 1.0, 0));
}

TEST_CASE("AC-37-5：CUE 分軌的輪廓只算自己那一段") {
    const QString dir = freshTestDir(QStringLiteral("t-235-cue"));
    // 三軌的起點是 0、2 秒、3 又 37/75 秒，每軌不同振幅
    const AudioFormat format = pcmFormat(44100, 16);
    const double second = kSampleTrackStart[1] / 75.0;
    const double third = kSampleTrackStart[2] / 75.0;
    writeSegmentsFlac(
        dir + QStringLiteral("\\album.flac"), format,
        segmentsPcm(format,
                    {{second, 0.2}, {third - second, 0.9}, {kSampleAudioSeconds - third, 0.4}}));
    const QString cue = dir + QStringLiteral("\\album.cue");
    writeBytes(cue, cueFixture(QStringLiteral("utf8-bom.cue")));
    CHECK(peaksNear(peaksOf({cue, 1}), 0, kWaveformPoints, 0.2));
    CHECK(peaksNear(peaksOf({cue, 2}), 0, kWaveformPoints, 0.9));
    CHECK(peaksNear(peaksOf({cue, 3}), 0, kWaveformPoints, 0.4));
}

TEST_CASE("AC-37-5：DSD 由 1 的比例算振幅，DSD64 與 DSD128 相同") {
    const QString dir = freshTestDir(QStringLiteral("t-235-dsd"));
    for (const int multiple : {1, 2}) {
        INFO("DSD" << 64 * multiple);
        const QString path = dir + QStringLiteral("\\%1.dsf").arg(multiple);
        // 0x69 是一半 1（靜音）；0x5D 是 5/8（−6 dB，0.5）；0x77 是 6/8（0 dB）
        writeDsdSegments(path, multiple, {{1.0, 0x69}, {1.0, 0x5D}, {1.0, 0x77}, {1.0, 0x69}});
        const QByteArray peaks = peaksOf({path, 0});
        CHECK(peaksNear(peaks, 0, 249, 0.0, 0));
        CHECK(peaksNear(peaks, 251, 499, 0.5));
        CHECK(peaksNear(peaks, 501, 749, 1.0, 0));
        CHECK(peaksNear(peaks, 752, kWaveformPoints, 0.0, 0));
    }
}

TEST_CASE("AC-37-5：長度不知道或是 0、檔案被截斷時沒有輪廓，不回傳半套") {
    CHECK_FALSE(analyzeWaveform(*std::make_unique<DeclaredLength>(-1, 1.0), kNever).hasValue());
    CHECK_FALSE(analyzeWaveform(*std::make_unique<DeclaredLength>(0, 1.0), kNever).hasValue());
    // 宣告 2 秒、實際 1 秒
    DeclaredLength truncated(88200, 1.0);
    CHECK_FALSE(analyzeWaveform(truncated, kNever).hasValue());
    // 有損格式的長度差一點點照樣可以用
    DeclaredLength slightlyShort(44100 + 1152 / 2, 1.0);
    CHECK(analyzeWaveform(slightlyShort, kNever).hasValue());
}

TEST_CASE("AC-37-5：取消時很快停下，結果是空的") {
    MemorySource source(cd(), segmentsPcm(cd(), {{60.0, 0.5}}));
    int checks = 0;
    const auto peaks = analyzeWaveform(source, [&checks] { return ++checks == 4; });
    REQUIRE(peaks.hasValue());
    CHECK(peaks.value().isEmpty());
    CHECK(checks == 4);
    // 60 秒的音訊檢查了幾十次：每次檢查之間不到 1 秒的音訊
    MemorySource whole(cd(), segmentsPcm(cd(), {{60.0, 0.5}}));
    checks = 0;
    REQUIRE(analyzeWaveform(whole, [&checks] {
                ++checks;
                return false;
            }).hasValue());
    CHECK(checks > 60);
}

TEST_CASE("AC-37-5：損毀的檔案沒有輪廓；分析完音樂資料夾裡的檔案一個都沒變") {
    const QString dir = freshTestDir(QStringLiteral("t-235-readonly"));
    buildSampleLibrary(dir);
    writeBytes(dir + QStringLiteral("\\album.cue"), cueFixture(QStringLiteral("utf8-bom.cue")));
    const AudioFormat format = pcmFormat(44100, 16);
    writeSegmentsFlac(dir + QStringLiteral("\\album.flac"), format,
                      segmentsPcm(format, {{5.0, 0.5}}));
    // 後半截掉的 FLAC
    QFile whole(dir + QStringLiteral("\\album.flac"));
    REQUIRE(whole.open(QIODevice::ReadOnly));
    const QByteArray bytes = whole.readAll();
    whole.close();
    writeBytes(dir + QStringLiteral("\\cut.flac"), bytes.left(bytes.size() / 2));
    const QStringList before = folderState(dir);

    SourceRegistryImpl sources;
    sources.add(dsdFactory());
    const auto analyze = [&sources](const TrackRef& track) {
        const auto source = sources.openTrack(track);
        return source.hasValue() && analyzeWaveform(*source.value(), kNever).hasValue();
    };
    CHECK_FALSE(analyze({dir + QStringLiteral("\\壞掉\\壞掉.flac"), 0}));
    CHECK_FALSE(analyze({dir + QStringLiteral("\\cut.flac"), 0}));
    CHECK(analyze({dir + QStringLiteral("\\專輯 A\\01.flac"), 0}));
    CHECK(analyze({dir + QStringLiteral("\\DSD\\d.dsf"), 0}));
    CHECK(analyze({dir + QStringLiteral("\\DSD\\e.dff"), 0}));
    CHECK(analyze({dir + QStringLiteral("\\album.cue"), 2}));
    // 分成一行一項比，失敗時看得到是哪個檔案
    const QStringList after = folderState(dir);
    REQUIRE(after.size() == before.size());
    for (qsizetype i = 0; i < after.size(); ++i) {
        CHECK(after.at(i).toStdString() == before.at(i).toStdString());
    }
}
