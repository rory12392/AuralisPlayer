// DSF／DFF 從記憶體開啟（US-32）：樣本、跳轉與錯誤都和從檔案開相同，開好之後不再碰檔案。
#include "dsd_file.h"
#include "dsd_fixtures.h"
#include "dsd_source.h"
#include "memory_source_helpers.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <limits>
#include <vector>

using auralis::FileContent;
using auralis::mod::out::DsdFile;
using auralis::mod::out::DsdSourceFactory;
using namespace auralis::test;

namespace {

/// 每個聲道 bytes 個隨機位元組的 DSF 或 DFF。
QByteArray makeSignal(bool dff, qsizetype bytes = 40000) {
    if (dff) {
        DffSpec spec;
        spec.data = randomBytes(bytes * 2, 3);
        return makeDff(spec);
    }
    DsfSpec spec;
    spec.channelData = {randomBytes(bytes, 1), randomBytes(bytes, 2)};
    return makeDsf(spec);
}

QString fileName(bool dff, const QString& base) {
    return base + (dff ? QStringLiteral(".dff") : QStringLiteral(".dsf"));
}

} // namespace

TEST_CASE("AC-32-1：DSF／DFF 從記憶體開的格式、長度、樣本與跳轉和從檔案開相同") {
    const bool dff = GENERATE(false, true);
    INFO((dff ? "DFF" : "DSF"));
    const QString dir = freshDsdDir(QStringLiteral("memory-same"));
    DsdSourceFactory factory;
    checkSameWithSeeks(factory,
                       writeFile(dir, fileName(dff, QStringLiteral("a")), makeSignal(dff)));
}

TEST_CASE("AC-32-1：DSF／DFF 從記憶體開好之後刪掉檔案，照樣讀完整首") {
    const bool dff = GENERATE(false, true);
    INFO((dff ? "DFF" : "DSF"));
    const QString dir = freshDsdDir(QStringLiteral("memory-removed"));
    const QByteArray bytes = makeSignal(dff);
    const QString path = writeFile(dir, fileName(dff, QStringLiteral("a")), bytes);
    DsdSourceFactory factory;
    auto fromFile = factory.open(path);
    const SourceOutcome expected = outcomeOf(fromFile);
    fromFile = auralis::Error{};

    auto content = contentOf(bytes);
    const std::weak_ptr<const FileContent> alive = content;
    auto source = factory.openContent(path, std::move(content));
    REQUIRE(source.hasValue());
    REQUIRE(QFile::remove(path));
    checkSame(expected, outcomeOf(source));
    CHECK_FALSE(alive.expired());
    source = auralis::Error{};
    CHECK(alive.expired());
}

TEST_CASE("AC-32-1：空的、截斷的、內容不符的 DSF／DFF，結果和從檔案開相同") {
    const bool dff = GENERATE(false, true);
    INFO((dff ? "DFF" : "DSF"));
    const QString dir = freshDsdDir(QStringLiteral("memory-errors"));
    const QByteArray bytes = makeSignal(dff);
    DsdSourceFactory factory;
    REQUIRE(factory.acceptsContent());
    for (const qsizetype size : {qsizetype{0}, qsizetype{1}, qsizetype{12}, qsizetype{79},
                                 qsizetype{100}, bytes.size() / 2, bytes.size() - 1}) {
        INFO("留 " << size << " 位元組");
        checkSameOpen(factory, writeFile(dir, fileName(dff, QStringLiteral("cut-%1").arg(size)),
                                         bytes.left(size)));
    }
    INFO("內容是另一種格式");
    CHECK_FALSE(checkSameOpen(factory, writeFile(dir, fileName(dff, QStringLiteral("other")),
                                                 makeSignal(!dff)))
                    .opened);
    CHECK_FALSE(factory.openContent(QStringLiteral("a.dsf"), nullptr).hasValue());
}

TEST_CASE("AC-32-1：DsdFile 從記憶體讀取的範圍檢查和讀檔相同") {
    const QByteArray bytes = randomBytes(1000, 4);
    const QString dir = freshDsdDir(QStringLiteral("memory-range"));
    auto opened = DsdFile::open(writeFile(dir, QStringLiteral("a.bin"), bytes));
    REQUIRE(opened.hasValue());
    const auto memory = DsdFile::fromContent(contentOf(bytes));
    REQUIRE(memory != nullptr);
    CHECK(memory->size() == opened.value()->size());
    struct Range {
        qint64 offset;
        qint64 length;
    };
    constexpr qint64 kMax = std::numeric_limits<qint64>::max();
    for (const Range r :
         {Range{0, 1000}, Range{990, 10}, Range{1000, 0}, Range{990, 11}, Range{1001, 0},
          Range{-1, 1}, Range{0, -1}, Range{1, kMax}, Range{kMax, 1}}) {
        INFO(r.offset << "＋" << r.length);
        QByteArray a(1000, '\0');
        QByteArray b(1000, '\0');
        CHECK(memory->readAt(r.offset, b.data(), r.length) ==
              opened.value()->readAt(r.offset, a.data(), r.length));
        CHECK((a == b));
    }
}

TEST_CASE("AC-32-1：DSF／DFF 從記憶體重複開關 200 次沒有洩漏") {
    DsdSourceFactory factory;
    const auto dsf = contentOf(makeSignal(false, 8000));
    const auto dff = contentOf(makeSignal(true, 8000));
    const auto cut = contentOf(makeSignal(false).left(50));
    std::vector<std::byte> buffer(1000 * 8);
    int opened = 0;
    const auto round = [&] {
        for (const auto& [name, content] :
             {std::pair{QStringLiteral("a.dsf"), dsf}, std::pair{QStringLiteral("a.dff"), dff},
              std::pair{QStringLiteral("cut.dsf"), cut}}) {
            auto source = factory.openContent(name, content);
            if (source) {
                ++opened;
                source.value()->read(buffer.data(), 1000);
            }
        }
    };
    for (int i = 0; i < 5; ++i) {
        round();
    }
    opened = 0;
    const HeapUse before = heapUse();
    for (int i = 0; i < 200; ++i) {
        round();
    }
    const HeapUse after = heapUse();
    CHECK(opened == 400);
    CHECK(after.blocks == before.blocks);
    CHECK(after.bytes == before.bytes);
    CHECK(dsf.use_count() == 1);
    CHECK(dff.use_count() == 1);
    CHECK(cut.use_count() == 1);
}
