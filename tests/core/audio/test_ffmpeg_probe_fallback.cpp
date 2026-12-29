// FFmpeg 9.0.2 把內容有 192 位元組週期的 WAV／AIFF 探測成 MPEG-TS（白名單外，開檔失敗）時，
// 音源依副檔名指定格式重開（AC-01-1）；副檔名和內容真的不符時照舊說明（AC-01-3）。
// 測試檔在測試時產生到 .localdata\tmp\ 底下。
#include "audio/ffmpeg_source.h"
#include "memory_source_helpers.h"
#include "signal_writer.h"

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>

#include <cmath>
#include <cstring>
#include <mutex>
#include <numbers>
#include <string>
#include <vector>

extern "C" {
#include <libavformat/avformat.h>
}

using auralis::AudioFormat;
using auralis::IAudioSource;
using auralis::core::FfmpegSourceFactory;
using auralis::test::encodeFile;
using auralis::test::makeNoise;

namespace {

constexpr int kRate = 48000;
constexpr int kFrames = kRate; // 1 秒

/// 每個案例一個資料夾，直接放在已存在的測試暫存資料夾底下：平行的測試同時建立同一個父資料夾時
/// mkpath 偶爾失敗（既有的不穩定測試就是這樣）。
QString caseDir(const char* name) {
    const QString dir =
        QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/ffmpeg-probe-fallback-") + name;
    QDir(dir).removeRecursively();
    REQUIRE(QDir().mkpath(dir));
    return dir;
}

void writeBytes(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    REQUIRE(file.write(bytes) == bytes.size());
}

/// 48 kHz、1 kHz 正弦、立體聲的第 i 個樣本（振幅 amplitude）。
double sine(int i, double amplitude) {
    return amplitude * std::sin(2.0 * std::numbers::pi * 1000.0 * i / kRate);
}

template <typename T> void append(QByteArray& out, T value) {
    out.append(reinterpret_cast<const char*>(&value), sizeof(value));
}

template <typename T> void appendBigEndian(QByteArray& out, T value) {
    unsigned char bytes[sizeof(T)];
    std::memcpy(bytes, &value, sizeof(T));
    for (size_t i = sizeof(T); i > 0; --i) {
        out.append(static_cast<char>(bytes[i - 1]));
    }
}

/// 64 位元浮點 WAV（IEEE_FLOAT），−60 dBFS：每 192 位元組出現一次 0x47（P-109 的重現條件）。
QByteArray floatWav() {
    QByteArray data;
    for (int i = 0; i < kFrames; ++i) {
        const double v = sine(i, 0.001);
        append(data, v);
        append(data, v);
    }
    QByteArray out("RIFF");
    append(out, static_cast<quint32>(4 + 8 + 16 + 8 + data.size()));
    out.append("WAVEfmt ");
    append(out, quint32{16});
    append(out, quint16{3}); // WAVE_FORMAT_IEEE_FLOAT
    append(out, quint16{2});
    append(out, quint32{kRate});
    append(out, quint32{kRate * 16});
    append(out, quint16{16});
    append(out, quint16{64});
    out.append("data");
    append(out, static_cast<quint32>(data.size()));
    return out + data;
}

/// 16 位元整數 AIFF，−3 dBFS：aiff 與 mpegts 都是 100 分，FFmpeg 無法決定而以 INVALIDDATA 失敗。
QByteArray intAiff() {
    QByteArray data;
    for (int i = 0; i < kFrames; ++i) {
        const auto v = static_cast<qint16>(std::lround(sine(i, std::pow(10.0, -3.0 / 20)) * 32767));
        appendBigEndian(data, v);
        appendBigEndian(data, v);
    }
    QByteArray comm;
    appendBigEndian(comm, qint16{2});
    appendBigEndian(comm, quint32{kFrames});
    appendBigEndian(comm, qint16{16});
    // 48000 的 80 位元延伸精度浮點：指數 16383 + 15、尾數 48000 << 48
    comm.append(QByteArray::fromHex("400EBB80000000000000"));
    QByteArray out("FORM");
    appendBigEndian(out, static_cast<quint32>(4 + 8 + comm.size() + 8 + 8 + data.size()));
    out.append("AIFFCOMM");
    appendBigEndian(out, static_cast<quint32>(comm.size()));
    out.append(comm);
    out.append("SSND");
    appendBigEndian(out, static_cast<quint32>(8 + data.size()));
    appendBigEndian(out, quint32{0});
    appendBigEndian(out, quint32{0});
    return out + data;
}

/// 不指定格式時 FFmpeg 探測開頭 2048 位元組的結果（確認重現條件還成立）。
std::string probedName(const QByteArray& bytes) {
    std::vector<unsigned char> buffer(2048 + AVPROBE_PADDING_SIZE, 0);
    std::memcpy(buffer.data(), bytes.constData(), 2048);
    AVProbeData probe{};
    probe.buf = buffer.data();
    probe.buf_size = 2048;
    probe.filename = "";
    int score = 0;
    const AVInputFormat* format = av_probe_input_format2(&probe, 1, &score);
    return format != nullptr ? format->name : "（無法決定）";
}

std::mutex g_messagesMutex;
QStringList g_messages;

void collectMessage(QtMsgType, const QMessageLogContext&, const QString& message) {
    const std::lock_guard lock(g_messagesMutex);
    g_messages.append(message);
}

/// 測試期間收下 Qt 的日誌訊息。
struct QtLogCapture {
    QtMessageHandler previous;
    QtLogCapture() {
        {
            const std::lock_guard lock(g_messagesMutex);
            g_messages.clear();
        }
        previous = qInstallMessageHandler(collectMessage);
    }
    ~QtLogCapture() { qInstallMessageHandler(previous); }
    QtLogCapture(const QtLogCapture&) = delete;
    QtLogCapture& operator=(const QtLogCapture&) = delete;
    qsizetype count(const QString& text) const {
        const std::lock_guard lock(g_messagesMutex);
        qsizetype n = 0;
        for (const QString& message : g_messages) {
            n += message.contains(text) ? 1 : 0;
        }
        return n;
    }
};

const QString kOverrideLog = QStringLiteral("依副檔名指定格式");

/// 開檔、讀完全部樣本，回傳交錯的 32 位元浮點樣本。
std::vector<float> decodeFloat(IAudioSource& source) {
    std::vector<float> samples;
    std::vector<float> chunk(4096 * 2);
    for (;;) {
        const auto got = source.read(reinterpret_cast<std::byte*>(chunk.data()), 4096);
        REQUIRE(got.hasValue());
        if (got.value() == 0) {
            return samples;
        }
        samples.insert(samples.end(), chunk.begin(), chunk.begin() + got.value() * 2);
    }
}

} // namespace

TEST_CASE("AC-01-1：被探測成 MPEG-TS 的 64 位元浮點 WAV 依副檔名重開，解出原本的樣本") {
    const QByteArray bytes = floatWav();
    // 重現條件：不指定格式時 FFmpeg 9.0.2 選 mpegts（升級到修好的版本後這行會失敗，屆時可拿掉）
    REQUIRE(probedName(bytes) == "mpegts");
    const QString path = caseDir("f64-wav") + QStringLiteral("/1kHz −60 dBFS 64 位元浮點.wav");
    writeBytes(path, bytes);

    const QtLogCapture log;
    FfmpegSourceFactory factory;
    auto source = factory.open(path);
    INFO((source.hasValue() ? std::string() : source.error().message.toStdString()));
    REQUIRE(source.hasValue());
    const AudioFormat format = source.value()->format();
    CHECK(format.rate == quint32{kRate});
    CHECK(format.channels == 2);
    CHECK(format.isFloat);
    const std::vector<float> samples = decodeFloat(*source.value());
    REQUIRE(samples.size() == size_t{kFrames} * 2);
    for (int i = 0; i < kFrames; ++i) {
        const auto expected = static_cast<float>(sine(i, 0.001));
        REQUIRE(samples[static_cast<size_t>(i) * 2] == expected);
        REQUIRE(samples[static_cast<size_t>(i) * 2 + 1] == expected);
    }
    CHECK(log.count(kOverrideLog) == 1);

    SECTION("同一個檔再開一次照樣能開，日誌只寫一次") {
        CHECK(factory.open(path).hasValue());
        CHECK(log.count(kOverrideLog) == 1);
    }
}

TEST_CASE("AC-01-1：aiff 與 MPEG-TS 同分而無法決定的 16 位元 AIFF 依副檔名重開") {
    const QByteArray bytes = intAiff();
    REQUIRE(probedName(bytes) == "（無法決定）");
    const QString path = caseDir("s16-aiff") + QStringLiteral("/1kHz −3 dBFS.aiff");
    writeBytes(path, bytes);

    FfmpegSourceFactory factory;
    auto source = factory.open(path);
    INFO((source.hasValue() ? std::string() : source.error().message.toStdString()));
    REQUIRE(source.hasValue());
    CHECK(source.value()->format().rate == quint32{kRate});
    CHECK(source.value()->format().bits == 16);
    CHECK_FALSE(source.value()->format().isFloat);
}

TEST_CASE("AC-32-1：探測誤判的 WAV、AIFF 從記憶體開也依副檔名重開，樣本和從檔案開相同") {
    const QString dir = caseDir("memory");
    FfmpegSourceFactory factory;
    writeBytes(dir + QStringLiteral("/f64.wav"), floatWav());
    writeBytes(dir + QStringLiteral("/s16.aiff"), intAiff());
    auralis::test::checkSameWithSeeks(factory, dir + QStringLiteral("/f64.wav"));
    auralis::test::checkSameWithSeeks(factory, dir + QStringLiteral("/s16.aiff"));
}

TEST_CASE("AC-01-3：Wave64 存成 .wav 時依副檔名重開也失敗，照舊說明內容不是 .wav") {
    const QString dir = caseDir("w64-as-wav");
    AudioFormat format;
    format.rate = 44100;
    format.bits = 16;
    format.container = 16;
    format.channels = 2;
    const QString path = dir + QStringLiteral("/其實是 w64.wav");
    const QString why = encodeFile(path, "pcm_s16le", "w64", format, makeNoise(format, 4410, 3));
    INFO(why.toStdString());
    REQUIRE(why.isEmpty());

    const QtLogCapture log;
    FfmpegSourceFactory factory;
    const auto source = factory.open(path);
    REQUIRE_FALSE(source.hasValue());
    CHECK(source.error().message.toStdString() == "檔案內容不是 .wav 格式，可能是 Sony Wave64");
    CHECK(log.count(kOverrideLog) == 0);
}

TEST_CASE("AC-01-1：一般的 WAV 與 FLAC 照舊開啟，不經過依副檔名重開") {
    const QString dir = caseDir("plain");
    AudioFormat format;
    format.rate = 44100;
    format.bits = 16;
    format.container = 16;
    format.channels = 2;
    const QByteArray pcm = makeNoise(format, 4410, 7);
    REQUIRE(encodeFile(dir + QStringLiteral("/a.wav"), "pcm_s16le", "wav", format, pcm).isEmpty());
    REQUIRE(encodeFile(dir + QStringLiteral("/a.flac"), "flac", "flac", format, pcm).isEmpty());

    const QtLogCapture log;
    FfmpegSourceFactory factory;
    CHECK(factory.open(dir + QStringLiteral("/a.wav")).hasValue());
    CHECK(factory.open(dir + QStringLiteral("/a.flac")).hasValue());
    CHECK(log.count(kOverrideLog) == 0);
}
