// FFmpeg 音源從記憶體開啟（US-32）：格式、樣本、跳轉與錯誤都和從檔案開相同，開好之後不再碰檔案，
// 重複開關不洩漏。測試檔在測試時產生到 .localdata\tmp\ 底下，MP3 用 tests/fixtures 的小檔。
#include "audio/ffmpeg_source.h"
#include "audio/ffmpeg_source_memory.h"
#include "memory_source_helpers.h"
#include "signal_writer.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <QTemporaryDir>

#include <cmath>
#include <limits>
#include <vector>

extern "C" {
#include <libavutil/error.h>
}

using auralis::AudioFormat;
using auralis::FileContent;
using auralis::core::FfmpegMemoryInput;
using auralis::core::FfmpegSourceFactory;
using namespace auralis::test;

namespace {

struct Encoding {
    const char* codec;
    const char* muxer;
    const char* suffix;
    quint16 bits;
    bool isFloat;
};

constexpr Encoding kFlac{"flac", "flac", "flac", 24, false};
constexpr Encoding kWav{"pcm_s16le", "wav", "wav", 16, false};
constexpr Encoding kAlac{"alac", "ipod", "m4a", 16, false};
constexpr Encoding kAac{"aac", "ipod", "m4a", 32, true};

QString writeFile(const QTemporaryDir& dir, const QString& name, const QByteArray& bytes) {
    QFile file(dir.filePath(name));
    REQUIRE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    REQUIRE(file.write(bytes) == bytes.size());
    return file.fileName();
}

/// 44.1 kHz 立體聲；有損的用正弦，其他用雜訊。
QString encode(const QTemporaryDir& dir, const Encoding& e, int frames = 44100) {
    AudioFormat format;
    format.rate = 44100;
    format.bits = e.bits;
    format.container = e.bits == 16 ? 16 : 32;
    format.channels = 2;
    format.isFloat = e.isFloat;
    QByteArray signal = makeNoise(format, frames, 5);
    if (e.isFloat) {
        auto* samples = reinterpret_cast<float*>(signal.data());
        for (int i = 0; i < frames; ++i) {
            samples[2 * i] = samples[2 * i + 1] =
                0.5f * static_cast<float>(std::sin(2.0 * 3.14159265358979 * 440.0 * i / 44100));
        }
    }
    const QString path =
        dir.filePath(QStringLiteral("%1.%2").arg(QLatin1String(e.codec), QLatin1String(e.suffix)));
    const QString why = encodeFile(path, e.codec, e.muxer, format, signal);
    INFO(why.toStdString());
    REQUIRE(why.isEmpty());
    return path;
}

QString mp3Fixture() {
    return QStringLiteral(AURALIS_FIXTURES "/audio/sine-440hz-1s.mp3");
}

QString tempPattern() {
    return QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/memory-XXXXXX");
}

} // namespace

TEST_CASE("AC-32-1：從記憶體開的格式、長度、整首樣本與跳轉後的樣本和從檔案開相同") {
    const auto e = GENERATE(kFlac, kWav, kAlac, kAac, Encoding{"aac", "adts", "aac", 32, true},
                            Encoding{"pcm_s24be", "aiff", "aiff", 24, false},
                            Encoding{"wavpack", "wv", "wv", 16, false},
                            Encoding{"vorbis", "ogg", "ogg", 32, true});
    INFO(e.codec << " ." << e.suffix);
    QTemporaryDir dir(tempPattern());
    REQUIRE(dir.isValid());
    FfmpegSourceFactory factory;
    checkSameWithSeeks(factory, encode(dir, e));
}

TEST_CASE("AC-32-1：MP3 從記憶體開的樣本與跳轉和從檔案開相同") {
    FfmpegSourceFactory factory;
    checkSameWithSeeks(factory, mp3Fixture());
}

TEST_CASE("AC-32-1：從記憶體開好之後刪掉檔案，照樣讀完整首並能跳轉") {
    const auto e = GENERATE(kFlac, kAac);
    INFO(e.codec);
    QTemporaryDir dir(tempPattern());
    REQUIRE(dir.isValid());
    const QString path = encode(dir, e);
    FfmpegSourceFactory factory;
    auto fromFile = factory.open(path);
    const SourceOutcome expected = outcomeOf(fromFile);
    // AAC 跳回開頭後的樣本和從頭解碼不完全相同（從檔案開也是），所以和檔案跳轉後的比
    SourceOutcome expectedAgain;
    REQUIRE(fromFile.value()->seek(0).hasValue());
    drainInto(*fromFile.value(), expectedAgain);
    fromFile = auralis::Error{};

    auto content = contentOf(fileBytes(path));
    const std::weak_ptr<const FileContent> alive = content;
    auto source = factory.openContent(path, std::move(content));
    REQUIRE(source.hasValue());
    REQUIRE(QFile::remove(path));
    checkSame(expected, outcomeOf(source));
    REQUIRE(source.value()->seek(0).hasValue());
    SourceOutcome again;
    drainInto(*source.value(), again);
    CHECK((again.samples == expectedAgain.samples));

    // 音源自己持有內容，關閉才放掉
    CHECK_FALSE(alive.expired());
    source = auralis::Error{};
    CHECK(alive.expired());
}

TEST_CASE("AC-32-1：path 只用來看副檔名，檔案不存在也能從記憶體開") {
    QTemporaryDir dir(tempPattern());
    REQUIRE(dir.isValid());
    const QByteArray bytes = fileBytes(encode(dir, kFlac));
    FfmpegSourceFactory factory;
    CHECK(factory.openContent(dir.filePath(QStringLiteral("沒有這個檔.flac")), contentOf(bytes))
              .hasValue());
}

TEST_CASE("AC-32-1：截斷的內容和截斷的檔案結果相同，不當掉") {
    const auto e = GENERATE(kFlac, kWav, kAlac, kAac, Encoding{"mp3", "", "mp3", 32, true});
    INFO(e.codec);
    QTemporaryDir dir(tempPattern());
    REQUIRE(dir.isValid());
    const QByteArray bytes =
        fileBytes(QLatin1String(e.codec) == QLatin1String("mp3") ? mp3Fixture() : encode(dir, e));
    FfmpegSourceFactory factory;
    for (const qsizetype size :
         {qsizetype{0}, qsizetype{1}, qsizetype{4}, qsizetype{12}, qsizetype{40}, qsizetype{100},
          qsizetype{3000}, bytes.size() / 2, bytes.size() - 1}) {
        INFO("留 " << size << " 位元組");
        const QString name = QStringLiteral("cut-%1.%2").arg(size).arg(QLatin1String(e.suffix));
        checkSameOpen(factory, writeFile(dir, name, bytes.left(size)));
    }
}

TEST_CASE("AC-32-1：內容不符、無法辨識、白名單外的格式，錯誤和從檔案開相同") {
    QTemporaryDir dir(tempPattern());
    REQUIRE(dir.isValid());
    FfmpegSourceFactory factory;
    REQUIRE(factory.acceptsContent());

    SECTION("Wave64 存成 .wav：說明內容是什麼") {
        const QString w64 = encode(dir, Encoding{"pcm_s16le", "w64", "w64", 16, false});
        const SourceOutcome file = checkSameOpen(
            factory, writeFile(dir, QStringLiteral("其實是 w64.wav"), fileBytes(w64)));
        CHECK(file.error.find("可能是 Sony Wave64") != std::string::npos);
    }
    SECTION("清單內容存成 .flac：不照清單開別的檔") {
        encode(dir, kWav);
        const SourceOutcome file =
            checkSameOpen(factory, writeFile(dir, QStringLiteral("evil.flac"),
                                             "ffconcat version 1.0\nfile 'pcm_s16le.wav'\n"));
        CHECK(file.error.find("檔案內容不是 .flac 格式") != std::string::npos);
    }
    SECTION("FLAC 存成 .mp3：照內容開") {
        CHECK(checkSameOpen(factory, writeFile(dir, QStringLiteral("其實是 flac.mp3"),
                                               fileBytes(encode(dir, kFlac))))
                  .opened);
    }
    SECTION("無法辨識") {
        CHECK_FALSE(checkSameOpen(factory, writeFile(dir, QStringLiteral("garbage.flac"),
                                                     QByteArray(4096, '\x5a')))
                        .opened);
    }
    SECTION("帶協定前綴的路徑") {
        const QString url = QStringLiteral("http://127.0.0.1/a.flac");
        auto fromFile = factory.open(url);
        auto fromMemory = factory.openContent(url, contentOf(fileBytes(encode(dir, kFlac))));
        REQUIRE_FALSE(fromFile.hasValue());
        checkSame(outcomeOf(fromFile), outcomeOf(fromMemory));
    }
}

TEST_CASE("AC-32-1：沒有內容（空指標）時回傳錯誤，不改成開檔") {
    QTemporaryDir dir(tempPattern());
    REQUIRE(dir.isValid());
    FfmpegSourceFactory factory;
    CHECK_FALSE(factory.openContent(encode(dir, kFlac), nullptr).hasValue());
}

TEST_CASE("AC-32-1：檔頭宣告的長度遠超過內容時，結果和從檔案開相同") {
    QTemporaryDir dir(tempPattern());
    REQUIRE(dir.isValid());
    FfmpegSourceFactory factory;

    SECTION("WAV 的 data 區塊") {
        QByteArray bytes = fileBytes(encode(dir, kWav));
        const qsizetype data = bytes.indexOf("data");
        REQUIRE(data > 0);
        bytes.replace(data + 4, 4, QByteArray::fromHex("f0ffff7f"));
        checkSameOpen(factory, writeFile(dir, QStringLiteral("big.wav"), bytes));
    }
    SECTION("MP4 裡接近 64 位元上限的區塊") {
        const QByteArray bytes = fileBytes(encode(dir, kAac));
        REQUIRE(bytes.mid(4, 4) == "ftyp");
        const qsizetype ftyp = static_cast<unsigned char>(bytes[3]);
        for (const char* size : {"7ffffffffffffff0", "7fffffffffffff00", "ffffffffffffffff"}) {
            INFO(size);
            const QByteArray box =
                QByteArray::fromHex("00000001") + "skip" + QByteArray::fromHex(size);
            checkSameOpen(factory, writeFile(dir, QStringLiteral("big.m4a"),
                                             bytes.left(ftyp) + box + bytes.mid(ftyp)));
        }
    }
}

TEST_CASE("AC-32-1：記憶體 IO 的讀取與搜尋不超出內容，超出結尾是 EOF") {
    const AudioFormat format{.rate = 44100, .bits = 16, .container = 16, .channels = 2};
    const QByteArray bytes = makeNoise(format, 25000, 9); // 100000 位元組
    const auto input = FfmpegMemoryInput::create(contentOf(bytes));
    REQUIRE(input != nullptr);
    AVIOContext* io = input->io();
    CHECK(avio_size(io) == bytes.size());

    QByteArray got(bytes.size() + 10, '\0');
    auto* dest = reinterpret_cast<unsigned char*>(got.data());
    CHECK(avio_read(io, dest, static_cast<int>(got.size())) == bytes.size());
    CHECK((got.left(bytes.size()) == bytes));
    CHECK(avio_read(io, dest, 1) == AVERROR_EOF);

    CHECK(avio_seek(io, 99990, SEEK_SET) == 99990);
    CHECK(avio_read(io, dest, 100) == 10);
    CHECK((got.left(10) == bytes.right(10)));

    for (const int64_t past : {int64_t{100000} + 1000000, std::numeric_limits<int64_t>::max()}) {
        INFO("搜尋到 " << past);
        CHECK(avio_seek(io, 0, SEEK_SET) == 0);
        CHECK(avio_seek(io, past, SEEK_SET) == past);
        CHECK(avio_read(io, dest, 100) == AVERROR_EOF);
    }
    CHECK(avio_seek(io, -1, SEEK_SET) < 0);
    CHECK(avio_seek(io, 0, SEEK_SET) == 0);
    CHECK(avio_read(io, dest, 10) == 10);
    CHECK((got.left(10) == bytes.left(10)));

    const auto empty = FfmpegMemoryInput::create(contentOf({}));
    REQUIRE(empty != nullptr);
    CHECK(avio_size(empty->io()) == 0);
    CHECK(avio_read(empty->io(), dest, 1) == AVERROR_EOF);
}

TEST_CASE("AC-32-1：從記憶體重複開關 200 次（含每一種開檔失敗）沒有洩漏") {
    QTemporaryDir dir(tempPattern());
    REQUIRE(dir.isValid());
    struct Item {
        QString path;
        std::shared_ptr<const FileContent> content;
        bool opens;
    };
    const QByteArray flac = fileBytes(encode(dir, kFlac, 8820));
    const QByteArray aac = fileBytes(encode(dir, kAac, 8820));
    const QByteArray w64 = fileBytes(encode(dir, Encoding{"pcm_s16le", "w64", "w64", 16, false}));
    const std::vector<Item> items = {
        {QStringLiteral("a.flac"), contentOf(flac), true},
        {QStringLiteral("a.m4a"), contentOf(aac), true},
        // 探測失敗 → 依副檔名重開也失敗 → 再探測一次內容是什麼
        {QStringLiteral("w64.wav"), contentOf(w64), false},
        // 探測成功、讀檔頭失敗
        {QStringLiteral("cut.m4a"), contentOf(aac.left(aac.size() / 2)), false},
        // 開檔成功、找不到音訊串流
        {QStringLiteral("garbage.flac"), contentOf(QByteArray(4096, '\x5a')), false},
        {QStringLiteral("empty.mp3"), contentOf({}), false},
    };
    FfmpegSourceFactory factory;
    std::vector<std::byte> buffer(4096 * 8);
    int unexpected = 0;
    const auto round = [&] {
        for (const Item& item : items) {
            auto source = factory.openContent(item.path, item.content);
            unexpected += source.hasValue() == item.opens ? 0 : 1;
            if (source) {
                source.value()->seek(4000);
                source.value()->read(buffer.data(), 4096);
            }
        }
    };
    // 先跑幾輪，讓只配置一次的東西（日誌、FFmpeg 的表）就位
    for (int i = 0; i < 5; ++i) {
        round();
    }
    const HeapUse before = heapUse();
    for (int i = 0; i < 200; ++i) {
        round();
    }
    const HeapUse after = heapUse();
    CHECK(unexpected == 0);
    CHECK(after.blocks == before.blocks);
    CHECK(after.bytes == before.bytes);
    for (const Item& item : items) {
        INFO(item.path.toStdString());
        CHECK(item.content.use_count() == 1);
    }
#ifdef _DEBUG
    // 確認量得到 FFmpeg 的配置：開著一個音源時區塊數要變多
    const auto open = factory.openContent(items[0].path, items[0].content);
    CHECK(heapUse().blocks > before.blocks + 10);
#endif
}
