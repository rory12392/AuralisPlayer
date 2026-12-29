// 記憶體播放的內容快取（US-32 AC-32-1）：辨識同一個檔、上限、記憶體不足、最多兩份、
// 兩條執行緒要同一個檔、放棄與關程式。
#include "memory_fixture.h"

#include "../library/library_fixtures.h"

#include <QDir>
#include <QFile>

#include <future>

namespace {

/// 一塊（4 MiB）多一點，讀一個檔要好幾塊。
constexpr qint64 kBlock = PlaybackContentCache::kBlockBytes;

QByteArray bytesOf(qint64 size, char fill) {
    return QByteArray(static_cast<qsizetype>(size), fill);
}

struct CacheRig {
    CacheRig() { cache.setReader(reader); }
    ~CacheRig() { reader->gate.release(); }

    static ContentRequest request(qint64 limit = 2 * kGiB) {
        ContentRequest made;
        made.limitBytes = limit;
        made.acceptsContent = true;
        return made;
    }
    QByteArray loaded(const QString& path) {
        const auto result = cache.load(path, request());
        REQUIRE(result.content != nullptr);
        return QByteArray(reinterpret_cast<const char*>(result.content->data()),
                          static_cast<qsizetype>(result.content->size()));
    }
    bool has(const QString& path) { return cache.find(path).content != nullptr; }

    std::shared_ptr<FakeDisk> disk = std::make_shared<FakeDisk>();
    std::shared_ptr<FakeReader> reader = std::make_shared<FakeReader>(disk);
    PlaybackContentCache cache;
};

const QString kA = QStringLiteral("C:\\音樂\\a.raw");
const QString kB = QStringLiteral("C:\\音樂\\b.raw");
const QString kC = QStringLiteral("C:\\音樂\\c.raw");

} // namespace

TEST_CASE("AC-32-1：路徑、大小、修改時間都相同就用同一份，改過就重讀") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(kBlock + 7, 'a'));
    CHECK(rig.loaded(kA) == bytesOf(kBlock + 7, 'a'));
    CHECK(rig.reader->openHandles == 0); // 讀完就關檔
    rig.disk->put(QStringLiteral("c:/音樂/x/../A.raw"), bytesOf(kBlock + 7, 'a'));
    CHECK(rig.loaded(QStringLiteral("c:/音樂/x/../A.raw")) == bytesOf(kBlock + 7, 'a'));
    CHECK(rig.reader->opens(QStringLiteral("c:/音樂/x/../A.raw")) == 0);
    CHECK(rig.reader->opens(kA) == 1);

    SECTION("修改時間變了") {
        rig.disk->put(kA, bytesOf(kBlock + 7, 'n'), 2);
        CHECK(rig.loaded(kA) == bytesOf(kBlock + 7, 'n'));
    }
    SECTION("大小變了") {
        rig.disk->put(kA, bytesOf(kBlock, 'n'));
        CHECK(rig.loaded(kA) == bytesOf(kBlock, 'n'));
    }
    CHECK(rig.reader->opens(kA) == 2);
    CHECK(rig.cache.heldCount() == 1);
}

TEST_CASE("AC-32-1：讀進來之後檔案被改名或刪掉，仍用記憶體裡的那份") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(100, 'a'));
    rig.loaded(kA);
    rig.disk->remove(kA);
    CHECK(rig.loaded(kA) == bytesOf(100, 'a'));
    CHECK(rig.reader->opens(kA) == 1);
}

TEST_CASE("AC-32-1：單檔剛好等於上限照讀，多一個位元組就不讀") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(1000, 'a'));
    rig.disk->put(kB, bytesOf(1001, 'b'));
    CHECK(rig.cache.load(kA, CacheRig::request(1000)).content != nullptr);
    const auto refused = rig.cache.load(kB, CacheRig::request(1000));
    CHECK(refused.content == nullptr);
    CHECK(refused.reason == MemoryFallback::TooLarge);
    CHECK(refused.size == 1001);
    CHECK(rig.reader->opens(kB) == 0);
    // 之後只看快取的一方拿得到同一個原因，不是「還沒讀完」；已經有的那份不受影響
    CHECK(rig.cache.find(kB).reason == MemoryFallback::TooLarge);
    CHECK(rig.has(kA));
    CHECK(rig.cache.find(kC).reason == MemoryFallback::NotReady);
}

TEST_CASE("AC-32-1：可用記憶體剛好夠檔案加 1 GiB 照讀，少一個位元組就不讀") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(1000, 'a'));
    rig.reader->available = 1000 + kGiB - 1;
    const auto refused = rig.cache.load(kA, CacheRig::request());
    CHECK(refused.content == nullptr);
    CHECK(refused.reason == MemoryFallback::LowMemory);
    CHECK(rig.reader->opens(kA) == 0);
    CHECK(rig.cache.heldCount() == 0);
    rig.reader->available = 1000 + kGiB;
    CHECK(rig.cache.load(kA, CacheRig::request()).content != nullptr);
}

TEST_CASE("AC-32-1：正在讀的那份還沒讀到的部分也算用掉的記憶體") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(3 * kBlock, 'a'));
    rig.disk->put(kB, bytesOf(kBlock, 'b'));
    rig.reader->gated = kA;
    rig.reader->gateAt = kBlock; // 讀完一塊，剩兩塊
    rig.reader->available = kGiB + 3 * kBlock;
    auto first =
        std::async(std::launch::async, [&] { return rig.cache.load(kA, CacheRig::request()); });
    REQUIRE(waitUntil([&] { return rig.reader->gate.entered.load(); }));
    // 系統回報的可用量已經扣掉讀進來的一塊；剩兩塊要留給 a，b 還差一個位元組
    rig.reader->available = kGiB + 3 * kBlock - 1;
    CHECK(rig.cache.load(kB, CacheRig::request()).reason == MemoryFallback::LowMemory);
    rig.reader->available = kGiB + 3 * kBlock;
    CHECK(rig.cache.load(kB, CacheRig::request()).content != nullptr);
    rig.reader->gate.release();
    CHECK(first.get().content != nullptr);
    // 讀完之後不再預留
    rig.disk->put(kC, bytesOf(kBlock, 'c'));
    rig.reader->available = kGiB + kBlock;
    CHECK(rig.cache.load(kC, CacheRig::request()).content != nullptr);
}

TEST_CASE("AC-32-1：配置不到記憶體算記憶體不足，之後照常能讀") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(1000, 'a'));
    rig.reader->failAllocate = true;
    CHECK(rig.cache.load(kA, CacheRig::request()).reason == MemoryFallback::LowMemory);
    CHECK(rig.cache.find(kA).reason == MemoryFallback::LowMemory);
    CHECK(rig.cache.heldCount() == 0);
    CHECK(rig.reader->openHandles == 0);
    rig.reader->failAllocate = false;
    CHECK(rig.loaded(kA) == bytesOf(1000, 'a'));
}

TEST_CASE("AC-32-1：音源不能從記憶體開時不查也不讀檔案") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(1000, 'a'));
    ContentRequest request = CacheRig::request();
    request.acceptsContent = false;
    CHECK(rig.cache.load(kA, request).reason == MemoryFallback::Unsupported);
    CHECK(rig.reader->stats == 0);
    CHECK(rig.reader->opens(kA) == 0);
}

TEST_CASE("AC-32-1：讀的時候檔案被改寫算讀檔失敗；寫完之後再讀是新的內容") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(3 * kBlock, 'a'));
    rig.reader->gated = kA;
    rig.reader->gateAt = kBlock;
    qint64 size = 3 * kBlock;
    SECTION("變短") {
        size = 2 * kBlock;
    }
    SECTION("變長") {
        size = 4 * kBlock;
    }
    SECTION("大小沒變") {}
    auto reading =
        std::async(std::launch::async, [&] { return rig.cache.load(kA, CacheRig::request()); });
    REQUIRE(waitUntil([&] { return rig.reader->gate.entered.load(); }));
    rig.disk->put(kA, bytesOf(size, 'n'), 2);
    rig.reader->gate.release();
    CHECK(reading.get().reason == MemoryFallback::ReadFailed);
    CHECK(rig.cache.heldCount() == 0);
    CHECK(rig.loaded(kA) == bytesOf(size, 'n'));
}

TEST_CASE("AC-32-1：讀不到、開不了、讀到一半失敗都算讀檔失敗，不留半份") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(3 * kBlock, 'a'));
    SECTION("找不到檔案") {
        rig.disk->remove(kA);
    }
    SECTION("開不了") {
        rig.reader->failOpen.insert(kA);
    }
    SECTION("讀到一半失敗") {
        rig.reader->failRead = kA;
        rig.reader->failReadAt = kBlock;
    }
    CHECK(rig.cache.load(kA, CacheRig::request()).reason == MemoryFallback::ReadFailed);
    CHECK(rig.cache.find(kA).reason == MemoryFallback::ReadFailed);
    CHECK(rig.cache.heldCount() == 0);
    CHECK(rig.reader->openHandles == 0);
}

TEST_CASE("AC-32-1：最多兩份，讀第三份之前先放掉最久沒用的，正在播的不放") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(100, 'a'));
    rig.disk->put(kB, bytesOf(100, 'b'));
    rig.disk->put(kC, bytesOf(100, 'c'));
    std::weak_ptr<const FileContent> a = rig.cache.load(kA, CacheRig::request()).content;
    std::weak_ptr<const FileContent> b = rig.cache.load(kB, CacheRig::request()).content;
    CHECK(rig.cache.heldCount() == 2);
    int aliveAtOpen = -1;
    rig.reader->onOpen = [&] {
        aliveAtOpen = (a.expired() ? 0 : 1) + (b.expired() ? 0 : 1);
    };
    ContentRequest request = CacheRig::request();
    SECTION("沒有指定要留的：a 比較久沒用") {
        CHECK(rig.cache.load(kC, request).content != nullptr);
        CHECK(a.expired());
        CHECK(rig.has(kB));
    }
    SECTION("a 剛剛又用過：放掉 b") {
        CHECK(rig.cache.load(kA, request).content != nullptr);
        CHECK(rig.cache.load(kC, request).content != nullptr);
        CHECK(rig.has(kA));
        CHECK(b.expired());
    }
    SECTION("a 正在播：放掉 b") {
        request.keepPath = kA;
        CHECK(rig.cache.load(kC, request).content != nullptr);
        CHECK(rig.has(kA));
        CHECK(b.expired());
    }
    CHECK(aliveAtOpen == 1); // 開始讀之前就放掉了，不是讀完才放
    CHECK(rig.has(kC));
    CHECK(rig.cache.heldCount() == 2);
}

TEST_CASE("AC-32-1：兩條執行緒要同一個檔只讀一次；讀到一半的對只看快取的一方是還沒有") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(2 * kBlock, 'a'));
    rig.reader->gated = kA;
    rig.reader->gateAt = kBlock;
    std::atomic<bool> preloadCancelled{false};
    ContentRequest preload = CacheRig::request();
    preload.cancelled = [&] {
        return preloadCancelled.load();
    };
    auto reading = std::async(std::launch::async, [&] { return rig.cache.load(kA, preload); });
    REQUIRE(waitUntil([&] { return rig.reader->gate.entered.load(); }));
    CHECK(rig.cache.find(kA).content == nullptr);
    CHECK(rig.cache.find(kA).reason == MemoryFallback::NotReady);
    CHECK(rig.cache.heldCount() == 1); // 正在讀的也算

    SECTION("等它讀完；有人在等時，讀的一方被取消也讀完") {
        auto waiting =
            std::async(std::launch::async, [&] { return rig.cache.load(kA, CacheRig::request()); });
        REQUIRE(waitUntil([&] { return rig.cache.waitingCount() == 1; }));
        preloadCancelled = true;
        rig.reader->gate.release();
        const auto result = waiting.get();
        CHECK(result.content != nullptr);
        CHECK(rig.reader->opens(kA) == 1);
        CHECK(rig.has(kA));
    }
    SECTION("等的一方換首了：馬上放棄，不等讀完") {
        std::atomic<bool> cancelled{false};
        ContentRequest request = CacheRig::request();
        request.cancelled = [&] {
            return cancelled.load();
        };
        auto waiting = std::async(std::launch::async, [&] { return rig.cache.load(kA, request); });
        REQUIRE(waitUntil([&] { return rig.cache.waitingCount() == 1; }));
        cancelled = true;
        REQUIRE(waiting.wait_for(std::chrono::seconds(5)) == std::future_status::ready);
        CHECK(waiting.get().cancelled);
        CHECK_FALSE(rig.reader->gate.released); // 讀的一方還停著
        rig.reader->gate.release();
        CHECK(reading.get().content != nullptr);
    }
}

TEST_CASE("AC-32-1：沒有人要了就在下一塊之前放棄，不留半份") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(4 * kBlock, 'a'));
    rig.reader->gated = kA;
    rig.reader->gateAt = kBlock;
    std::atomic<bool> cancelled{false};
    ContentRequest request = CacheRig::request();
    request.cancelled = [&] {
        return cancelled.load();
    };
    auto reading = std::async(std::launch::async, [&] { return rig.cache.load(kA, request); });
    REQUIRE(waitUntil([&] { return rig.reader->gate.entered.load(); }));
    SECTION("取消") {
        cancelled = true;
    }
    SECTION("關程式") {
        rig.cache.close();
    }
    rig.reader->gate.release();
    const auto result = reading.get();
    CHECK(result.cancelled);
    CHECK(result.content == nullptr);
    CHECK(rig.reader->reads == 2); // 停住的那一塊讀完就走，不讀第三塊
    CHECK(rig.cache.heldCount() == 0);
    CHECK(rig.reader->openHandles == 0);
}

TEST_CASE("AC-32-1：讀完最後一塊才發現沒有人要了：不留內容") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(2 * kBlock, 'a'));
    rig.reader->gated = kA;
    rig.reader->gateAt = kBlock; // 最後一塊
    std::atomic<bool> cancelled{false};
    ContentRequest request = CacheRig::request();
    request.cancelled = [&] {
        return cancelled.load();
    };
    auto reading = std::async(std::launch::async, [&] { return rig.cache.load(kA, request); });
    REQUIRE(waitUntil([&] { return rig.reader->gate.entered.load(); }));
    cancelled = true;
    rig.reader->gate.release();
    CHECK(reading.get().cancelled);
    CHECK(rig.reader->reads == 2);
    CHECK(rig.cache.heldCount() == 0);
}

TEST_CASE("AC-32-1：舊的那份過期而新的不讀時，舊的馬上釋放，不等下一次讀檔") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(100, 'a'));
    std::weak_ptr<const FileContent> old = rig.cache.load(kA, CacheRig::request()).content;
    REQUIRE_FALSE(old.expired());
    rig.disk->put(kA, bytesOf(200, 'b'), 2);
    CHECK(rig.cache.load(kA, CacheRig::request(150)).reason == MemoryFallback::TooLarge);
    CHECK(old.expired());
}

TEST_CASE("AC-32-1：放掉內容時可以留下正在播的，真的釋放在 collect()") {
    CacheRig rig;
    rig.disk->put(kA, bytesOf(100, 'a'));
    rig.disk->put(kB, bytesOf(100, 'b'));
    std::weak_ptr<const FileContent> a = rig.cache.load(kA, CacheRig::request()).content;
    std::weak_ptr<const FileContent> b = rig.cache.load(kB, CacheRig::request()).content;
    rig.cache.discard(kA);
    CHECK(rig.has(kA));
    CHECK_FALSE(rig.has(kB));
    CHECK_FALSE(b.expired()); // 呼叫 discard() 的可能是 UI 執行緒，不在那裡釋放大塊記憶體
    rig.cache.collect();
    CHECK(b.expired());
    rig.cache.discard();
    rig.cache.collect();
    CHECK(a.expired());
    CHECK(rig.cache.heldCount() == 0);
}

TEST_CASE("AC-32-1：真的檔案整個讀進來；讀的時候和讀完後都可以改名，長路徑也讀得到") {
    QString dir = auralis::test::freshTestDir(QStringLiteral("t-222-reader"));
    SECTION("一般路徑") {}
    SECTION("超過 260 字元") {
        for (int i = 0; i < 6; ++i) {
            dir += QStringLiteral("\\") + QString(50, QChar(u'長'));
        }
        REQUIRE(QDir().mkpath(QStringLiteral("\\\\?\\") + QDir::toNativeSeparators(dir)));
    }
    const QString path = QDir::toNativeSeparators(dir) + QStringLiteral("\\大檔.raw");
    const QString moved = path + QStringLiteral(".moved");
    const QString prefix = QStringLiteral("\\\\?\\");
    const QByteArray bytes = makeNoise(cd(), static_cast<int>(2 * kBlock / 4) + 5, 3);
    {
        QFile file(prefix + path);
        REQUIRE(file.open(QIODevice::WriteOnly));
        REQUIRE(file.write(bytes) == bytes.size());
    }
    FileContentReader reader;
    CHECK(reader.availableMemory() > 0);
    {
        auto opened = reader.open(path);
        REQUIRE(opened.hasValue());
        CHECK(opened.value()->stamp().value() == reader.stat(path).value());
        CHECK(opened.value()->stamp().value().size == bytes.size());
        REQUIRE(QFile::rename(prefix + path, prefix + moved)); // 開著的時候
        REQUIRE(QFile::rename(prefix + moved, prefix + path));
    }
    PlaybackContentCache cache;
    const auto loaded = cache.load(path, CacheRig::request());
    REQUIRE(loaded.content != nullptr);
    CHECK(QByteArray(reinterpret_cast<const char*>(loaded.content->data()),
                     static_cast<qsizetype>(loaded.content->size())) == bytes);
    CHECK_FALSE(reader.open(moved).hasValue());
    CHECK_FALSE(reader.stat(moved).hasValue());
    CHECK(cache.load(moved, CacheRig::request()).reason == MemoryFallback::ReadFailed);
    // 讀完就關檔：不共用也開得了
    CHECK(QFile::rename(prefix + path, prefix + moved));
}
