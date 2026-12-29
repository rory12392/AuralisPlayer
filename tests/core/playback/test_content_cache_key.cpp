// 記憶體播放的快取怎麼認同一個檔（US-32 AC-32-1，T-261）：大小寫的規則和 Windows 比較檔名相同。
// 換到另一個檔時放棄預讀的那一半在 test_memory_handover.cpp。
#include "memory_fixture.h"

#include <catch2/generators/catch_generators.hpp>

namespace {

/// U+212A（克耳文符號）：轉小寫會變成 k，但檔案系統當成和 K、k 不同的字元。
const QString kKelvin = QStringLiteral("C:\\音樂\\\u212A.raw");

struct KeyRig {
    KeyRig() { cache.setReader(reader); }

    QByteArray loaded(const QString& path) {
        ContentRequest request;
        request.limitBytes = kGiB;
        request.acceptsContent = true;
        const auto result = cache.load(path, request);
        REQUIRE(result.content != nullptr);
        return QByteArray(reinterpret_cast<const char*>(result.content->data()),
                          static_cast<qsizetype>(result.content->size()));
    }

    std::shared_ptr<FakeDisk> disk = std::make_shared<FakeDisk>();
    std::shared_ptr<FakeReader> reader = std::make_shared<FakeReader>(disk);
    PlaybackContentCache cache;
};

} // namespace

TEST_CASE("AC-32-1：檔名只差 U+212A 與 K 的是兩個檔，大小與修改時間相同也各自拿到自己的內容") {
    const QString plain =
        GENERATE(QStringLiteral("C:\\音樂\\K.raw"), QStringLiteral("C:\\音樂\\k.raw"));
    CAPTURE(plain.toStdString());
    KeyRig rig;
    rig.disk->put(kKelvin, QByteArray(100, 'a'));
    rig.disk->put(plain, QByteArray(100, 'b'));
    CHECK(rig.loaded(kKelvin) == QByteArray(100, 'a'));
    CHECK(rig.cache.find(plain).content == nullptr);
    CHECK(rig.loaded(plain) == QByteArray(100, 'b'));
    CHECK(rig.loaded(kKelvin) == QByteArray(100, 'a'));
    CHECK(rig.reader->opens(kKelvin) == 1);
    CHECK(rig.reader->opens(plain) == 1);
    CHECK(rig.cache.heldCount() == 2);
}

TEST_CASE("AC-32-1：檔名只差 U+017F 與 S 的是兩個檔（Unicode 的大寫相同，檔案系統分得開）") {
    const QString longS = QStringLiteral("C:\\Music\\\u017F.raw");
    const QString plain =
        GENERATE(QStringLiteral("C:\\Music\\S.raw"), QStringLiteral("C:\\Music\\s.raw"));
    KeyRig rig;
    rig.disk->put(longS, QByteArray(100, 'a'));
    rig.disk->put(plain, QByteArray(100, 'b'));
    CHECK(rig.loaded(longS) == QByteArray(100, 'a'));
    CHECK(rig.loaded(plain) == QByteArray(100, 'b'));
}

TEST_CASE("AC-32-1：只差一般大小寫的路徑是同一個檔，只讀一次") {
    struct Pair {
        QString first;
        QString second;
    };
    const Pair pairs[] = {
        {QStringLiteral("C:\\Music\\A.flac"), QStringLiteral("c:\\music\\a.flac")},
        {QStringLiteral("C:\\Music\\É.flac"), QStringLiteral("C:\\Music\\é.flac")},
        {QStringLiteral("C:\\Music\\Я.flac"), QStringLiteral("C:\\Music\\я.flac")}};
    for (const Pair& pair : pairs) {
        CAPTURE(pair.first.toStdString());
        KeyRig rig;
        rig.disk->put(pair.first, QByteArray(100, 'a'));
        rig.disk->put(pair.second, QByteArray(100, 'a'));
        CHECK(rig.loaded(pair.first) == QByteArray(100, 'a'));
        CHECK(rig.loaded(pair.second) == QByteArray(100, 'a'));
        CHECK(rig.reader->opens(pair.first) == 1);
        CHECK(rig.reader->opens(pair.second) == 0);
        CHECK(rig.cache.heldCount() == 1);
    }
}
