// 離線算圖（US-26 AC-26-2，T-147）：處理鏈的輸出寫成 WAV／DSF，不開裝置。
// WAV 和同一條處理鏈經 Capture 後端送出的資料逐位元相同；DSF 的標頭與位元序（LSB first、
// 每聲道 4096 位元組一個區塊）；升頻外掛出錯時結束、不留檔。
#include "core/audio/engine_helpers.h"
#include "core/audio/fake_dsd_converter.h"
#include "core/audio/fake_rate_converter.h"
#include "core/audio/signal_writer.h"
#include "offline_backend.h"
#include "offline_render.h"

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QtEndian>

#include <memory>

using auralis::AudioFormat;
using auralis::app::OfflineBackend;
using auralis::app::OfflineSink;
using auralis::app::renderTrack;
using auralis::core::CaptureBackend;
using auralis::core::EngineTrack;
using auralis::core::PlaybackEngine;
using auralis::core::ProcessorChainImpl;
using auralis::test::cd;
using auralis::test::dsdPattern;
using auralis::test::FakeDsdConverter;
using auralis::test::FakeRateConverter;
using auralis::test::fastCapture;
using auralis::test::makeNoise;
using auralis::test::MemorySource;
using auralis::test::startsWithThenSilence;

namespace {

QString freshDir(const QString& name) {
    const QString dir = QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/t-147/") + name;
    QDir(dir).removeRecursively();
    QDir().mkpath(dir);
    return QDir::toNativeSeparators(dir);
}

EngineTrack memoryTrack(const AudioFormat& format, const QByteArray& data) {
    EngineTrack track;
    track.source = std::make_unique<MemorySource>(format, data);
    return track;
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

template <typename T> T le(const QByteArray& bytes, qsizetype at) {
    REQUIRE(at + static_cast<qsizetype>(sizeof(T)) <= bytes.size());
    return qFromLittleEndian<T>(bytes.constData() + at);
}

/// WAV 的 data 區塊內容；fmt 區塊的開頭位置放進 fmtAt。
QByteArray wavData(const QByteArray& file, qsizetype& fmtAt) {
    REQUIRE(file.left(4) == "RIFF");
    REQUIRE(file.mid(8, 4) == "WAVE");
    REQUIRE(le<quint32>(file, 4) == file.size() - 8);
    qsizetype at = 12;
    fmtAt = -1;
    while (at + 8 <= file.size()) {
        const QByteArray id = file.mid(at, 4);
        const auto size = static_cast<qsizetype>(le<quint32>(file, at + 4));
        if (id == "fmt ") {
            fmtAt = at + 8;
        } else if (id == "data") {
            REQUIRE(at + 8 + size == file.size());
            return file.mid(at + 8, size);
        }
        at += 8 + size;
    }
    FAIL_CHECK("WAV 沒有 data 區塊");
    return {};
}

quint8 reverseBits(quint8 value) {
    quint8 out = 0;
    for (int bit = 0; bit < 8; ++bit) {
        if (value & (1 << bit)) {
            out = static_cast<quint8>(out | (0x80 >> bit));
        }
    }
    return out;
}

} // namespace

TEST_CASE("AC-26-2：離線算圖的 WAV 和同一條處理鏈送進裝置的資料逐位元相同（升頻＋音量）") {
    const QString dir = freshDir(QStringLiteral("wav"));
    const QString out = dir + QStringLiteral("\\out.wav");
    const QByteArray pcm = makeNoise(cd(), 44100, 147);
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>(64);
    chain.setRateConverter(converter);

    const auto rendered = renderTrack(memoryTrack(cd(), pcm), chain, 50, out);
    REQUIRE(rendered);
    const AudioFormat output = rendered.value().status.outputFormat;
    CHECK(output.rate == 352800);
    CHECK(output.bits == 24);
    CHECK(output.container == 32);
    CHECK_FALSE(rendered.value().status.bitPerfect);

    // 同一條處理鏈經 Capture 後端（裝置能力同離線後端）：曲目部分逐位元相同、之後只有補的靜音
    PlaybackEngine engine(chain);
    engine.setVolume(50);
    CaptureBackend capture(fastCapture());
    struct NullSink final : OfflineSink {
        auralis::Result<bool> begin(const AudioFormat&) override { return true; }
        bool write(const std::byte*, qint64) override { return true; }
        QString error() const override { return {}; }
    } nullSink;
    OfflineBackend caps(nullSink);
    capture.setDeviceCaps(caps.deviceCaps(2));
    REQUIRE(engine.play(memoryTrack(cd(), pcm), capture));
    REQUIRE(auralis::test::waitFinished(engine));

    qsizetype fmtAt = 0;
    const QByteArray file = readFile(out);
    const QByteArray data = wavData(file, fmtAt);
    // 輸入 1 秒 × 8 倍、加上 drain 吐出的 64 框延遲
    CHECK(data.size() == (352800 + 64) * output.bytesPerFrame());
    CHECK(rendered.value().frames == 352800 + 64);
    CHECK(startsWithThenSilence(capture.captured(), data));
    // 24-in-32：WAVE_FORMAT_EXTENSIBLE，容器 32、有效位元 24、PCM
    CHECK(le<quint16>(file, fmtAt) == 0xFFFE);
    CHECK(le<quint16>(file, fmtAt + 2) == 2);
    CHECK(le<quint32>(file, fmtAt + 4) == 352800);
    CHECK(le<quint16>(file, fmtAt + 14) == 32);
    CHECK(le<quint16>(file, fmtAt + 18) == 24);
    CHECK(le<quint32>(file, fmtAt + 24) == 1);
}

TEST_CASE("AC-26-2：處理器都不作用時 WAV 和輸入逐位元相同（16 位元 PCM 標頭）") {
    const QString out = freshDir(QStringLiteral("passthrough")) + QStringLiteral("\\out.wav");
    const QByteArray pcm = makeNoise(cd(), 10000, 26);
    ProcessorChainImpl chain;
    const auto rendered = renderTrack(memoryTrack(cd(), pcm), chain, 100, out);
    REQUIRE(rendered);
    CHECK(rendered.value().status.bitPerfect);
    qsizetype fmtAt = 0;
    const QByteArray file = readFile(out);
    CHECK(wavData(file, fmtAt) == pcm);
    CHECK(le<quint16>(file, fmtAt) == 1);
    CHECK(le<quint32>(file, fmtAt - 4) == 16);
    CHECK(le<quint16>(file, fmtAt + 14) == 16);
}

TEST_CASE("AC-26-2：轉換器輸出 DSD 時寫成 DSF：標頭、每聲道 4096 位元組的區塊、LSB first") {
    const QString out = freshDir(QStringLiteral("dsf")) + QStringLiteral("\\out.dsf");
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeDsdConverter>(5644800)); // DSD128
    const qint64 inputFrames = 22050;
    const auto rendered =
        renderTrack(memoryTrack(cd(), makeNoise(cd(), inputFrames, 9)), chain, 70, out);
    REQUIRE(rendered);
    const qint64 frames = inputFrames * 4; // DSD128 一框 32 位元：每個 44.1 kHz 框 4 框
    CHECK(rendered.value().frames == frames);
    CHECK(rendered.value().status.outputFormat.dsdRate == 5644800);

    const QByteArray file = readFile(out);
    const qint64 bytesPerChannel = frames * 4;
    const qint64 blocks = (bytesPerChannel + 4095) / 4096;
    const qint64 dataBytes = blocks * 4096 * 2;
    REQUIRE(file.size() == 92 + dataBytes);
    CHECK(file.left(4) == "DSD ");
    CHECK(le<quint64>(file, 4) == 28);
    CHECK(le<quint64>(file, 12) == static_cast<quint64>(file.size()));
    CHECK(le<quint64>(file, 20) == 0);
    CHECK(file.mid(28, 4) == "fmt ");
    CHECK(le<quint64>(file, 32) == 52);
    CHECK(le<quint32>(file, 40) == 1);       // 格式版本
    CHECK(le<quint32>(file, 44) == 0);       // DSD raw
    CHECK(le<quint32>(file, 48) == 2);       // 立體聲
    CHECK(le<quint32>(file, 52) == 2);       // 聲道數
    CHECK(le<quint32>(file, 56) == 5644800); // DSD 位元率
    CHECK(le<quint32>(file, 60) == 1);       // 每樣本 1 位元（LSB first）
    CHECK(le<quint64>(file, 64) == static_cast<quint64>(frames) * 32);
    CHECK(le<quint32>(file, 72) == 4096);
    CHECK(file.mid(80, 4) == "data");
    CHECK(le<quint64>(file, 84) == static_cast<quint64>(12 + dataBytes));

    // 核心的第 f 框、第 ch 聲道、第 b 位元組（MSB first）→ 那個聲道的第 f*4+b 個位元組（反轉位元）
    const auto* data = reinterpret_cast<const quint8*>(file.constData() + 92);
    qint64 mismatches = 0;
    for (qint64 f = 0; f < frames; ++f) {
        for (int ch = 0; ch < 2; ++ch) {
            for (int b = 0; b < 4; ++b) {
                const qint64 pos = f * 4 + b;
                const qint64 at = (pos / 4096 * 2 + ch) * 4096 + pos % 4096;
                mismatches += data[at] != reverseBits(dsdPattern(f, ch, b)) ? 1 : 0;
            }
        }
    }
    CHECK(mismatches == 0);
    // 最後一個區塊沒填滿的部分是 0
    for (int ch = 0; ch < 2; ++ch) {
        const qint64 blockStart = ((blocks - 1) * 2 + ch) * 4096;
        for (qint64 pos = bytesPerChannel % 4096; pos > 0 && pos < 4096; ++pos) {
            REQUIRE(data[blockStart + pos] == 0);
        }
    }
}

TEST_CASE("AC-26-2：輸出副檔名和處理鏈的輸出不符時失敗，不留檔") {
    const QString dir = freshDir(QStringLiteral("mismatch"));
    ProcessorChainImpl chain;
    chain.setRateConverter(std::make_shared<FakeDsdConverter>(2822400));
    const auto dsdToWav = renderTrack(memoryTrack(cd(), makeNoise(cd(), 4410, 1)), chain, 100,
                                      dir + QStringLiteral("\\out.wav"));
    REQUIRE_FALSE(dsdToWav);
    CHECK(dsdToWav.error().message.contains(QStringLiteral(".dsf")));
    ProcessorChainImpl plain;
    const auto pcmToDsf = renderTrack(memoryTrack(cd(), makeNoise(cd(), 4410, 1)), plain, 100,
                                      dir + QStringLiteral("\\out.dsf"));
    REQUIRE_FALSE(pcmToDsf);
    CHECK(QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty());
}

TEST_CASE("AC-26-2：升頻外掛中途出錯時結束碼非 0、不留半個輸出檔與暫存檔") {
    const QString dir = freshDir(QStringLiteral("converter-error"));
    const QString out = dir + QStringLiteral("\\out.wav");
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>();
    converter->failAfter = 20; // 先寫出一段（約 2 秒）才出錯
    chain.setRateConverter(converter);
    const auto rendered =
        renderTrack(memoryTrack(cd(), makeNoise(cd(), 44100 * 5, 3)), chain, 100, out);
    REQUIRE_FALSE(rendered);
    CHECK(rendered.error().message.contains(QStringLiteral("升頻外掛出錯")));
    CHECK_FALSE(QFile::exists(out));
    // 暫存檔也刪掉了
    CHECK(QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty());
}

TEST_CASE("AC-26-2：已存在的輸出檔在失敗時保持原樣（先寫暫存檔，成功才取代）") {
    const QString dir = freshDir(QStringLiteral("keep-old"));
    const QString out = dir + QStringLiteral("\\out.wav");
    {
        QFile old(out);
        REQUIRE(old.open(QIODevice::WriteOnly));
        old.write("舊的內容");
    }
    ProcessorChainImpl chain;
    auto converter = std::make_shared<FakeRateConverter>();
    converter->failAfter = 2;
    chain.setRateConverter(converter);
    REQUIRE_FALSE(renderTrack(memoryTrack(cd(), makeNoise(cd(), 44100, 3)), chain, 100, out));
    CHECK(readFile(out) == QByteArray("舊的內容"));
    CHECK(QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden).size() == 1);
}
