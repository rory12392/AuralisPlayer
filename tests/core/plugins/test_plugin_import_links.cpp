// 匯入時建資料夾與寫檔不跟進連結（T-207，P-150，US-25；不修改使用者的音樂檔）。
// 連結只建在測試暫存資料夾裡，另一邊也在同一個暫存資料夾裡，不指到使用者的資料夾。
#include "library_fixtures.h"
#include "plugin_fixtures.h"

#include "platform/remove_tree.h"

#include <catch2/catch_test_macros.hpp>

#include <QDirIterator>
#include <QFileInfo>

#include <windows.h>

using auralis::core::copyFileNoFollow;
using auralis::core::removeTreeNoFollow;
using namespace auralis::test;

namespace {

constexpr qint64 kLimit = 1024 * 1024;

QString native(const QString& path) {
    return QDir::toNativeSeparators(path);
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// 外掛資料夾外面的資料夾（代表使用者的音樂資料夾）；unchanged 看有沒有多出、少掉或改掉任何東西。
struct Outside {
    QString path;
    QStringList before;

    explicit Outside(const QString& name)
        : path(native(QStringLiteral(AURALIS_TEST_TMP "/plugins/%1-outside").arg(name))) {
        removeTreeNoFollow(QStringLiteral(AURALIS_TEST_TMP "/plugins"), path);
        writeBytes(path + QStringLiteral("\\keep.txt"), "留著");
        writeBytes(path + QStringLiteral("\\sub\\keep2.txt"), "留著");
        before = contents();
    }

    QStringList contents() const {
        QStringList result;
        QDirIterator it(path, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QFileInfo info = it.nextFileInfo();
            // 資料夾讀出來是空的
            result.append(info.filePath() + QLatin1Char('|') +
                          QString::fromUtf8(readFile(info.filePath())));
        }
        result.sort();
        return result;
    }
    bool unchanged() const { return contents() == before; }
};

/// 開著 path（連結時是連結本身），不讓別人刪或改名；解構時關閉。
struct Held {
    HANDLE handle;

    explicit Held(const QString& path)
        : handle(CreateFileW(native(path).toStdWString().c_str(), GENERIC_READ,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                             FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)) {
        REQUIRE(handle != INVALID_HANDLE_VALUE);
    }
    ~Held() { CloseHandle(handle); }
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;
};

} // namespace

TEST_CASE("AC-25-2：匯入途中暫存資料夾是 junction 時不寫到另一邊（P-150）") {
    // 開頭的連結檢查只看 plugins 與 .staging；<id>.tmp 是連結而且清不掉，等於檢查之後才被換成連結
    PluginFixture fixture(QStringLiteral("import-junction"));
    const Outside outside(QStringLiteral("import-junction"));
    const QString id = QStringLiteral("third-race");
    bool official = false;
    SECTION("第三方") {}
    SECTION("官方") {
        official = true;
        fixture.official.push_back({id, sha256Hex(fakePluginDll(QStringLiteral("ok")))});
    }
    const QString path = PluginFixture::writeFolder(
        fixture.dataDir + QStringLiteral("/download/") + id,
        QJsonDocument(PluginFixture::manifest(id, QStringLiteral("race.dll"))).toJson(),
        QStringLiteral("ok"), QStringLiteral("race.dll"));
    const QString temp =
        fixture.pluginsDir + QStringLiteral("/.staging/") + id + QStringLiteral(".tmp");
    makeJunction(native(temp), outside.path);
    auto manager = fixture.manager();
    {
        const Held held(temp);
        const auto result = manager.importPlugin(path, !official);
        REQUIRE_FALSE(result.hasValue());
        CHECK(result.error().message.contains(QStringLiteral("無法複製外掛")));
    }
    CHECK(outside.unchanged());
    CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir + QStringLiteral("/trust.json")));
    // 連結放開之後照常匯入，另一邊還是沒動
    CHECK(manager.importPlugin(path, !official).hasValue());
    CHECK(outside.unchanged());
}

TEST_CASE("AC-25-2：不跟進連結的複製：中間任何一層是 junction 時不建資料夾也不寫檔（P-150）") {
    PluginFixture fixture(QStringLiteral("copy-junction"));
    const Outside outside(QStringLiteral("copy-junction"));
    const QString source = native(fixture.dataDir + QStringLiteral("/source.bin"));
    writeBytes(source, "內容");
    const QString plugins = fixture.dataDir + QStringLiteral("/plugins");
    const QString link = plugins + QStringLiteral("/.staging");
    makeJunction(native(link), outside.path);
    CHECK(copyFileNoFollow(fixture.dataDir, source, link + QStringLiteral("/new.bin"), kLimit) ==
          -1);
    CHECK(copyFileNoFollow(fixture.dataDir, source, link + QStringLiteral("/a/b/new.bin"),
                           kLimit) == -1);
    CHECK(copyFileNoFollow(fixture.dataDir, source, link + QStringLiteral("/sub/new.bin"),
                           kLimit) == -1);
    // 目的檔本身是連結：不寫進它指的地方
    CHECK(copyFileNoFollow(fixture.dataDir, source, link, kLimit) == -1);
    CHECK(outside.unchanged());
}

TEST_CASE("AC-25-2：不跟進連結的複製：建好上層資料夾，已存在時不覆寫，超過上限不留檔（P-150）") {
    PluginFixture fixture(QStringLiteral("copy-basic"));
    const QString source = native(fixture.dataDir + QStringLiteral("/source.bin"));
    // 比一次讀的緩衝區大，最後一段不滿
    const QByteArray bytes = QByteArray(200 * 1024, 'x') + "結尾";
    writeBytes(source, bytes);
    const QString target = fixture.dataDir + QStringLiteral("/plugins/.staging/a.tmp/.x/檔 1.bin");
    CHECK(copyFileNoFollow(fixture.dataDir, source, target, bytes.size()) == bytes.size());
    CHECK(readFile(target) == bytes);
    writeBytes(source, "別的");
    CHECK(copyFileNoFollow(fixture.dataDir, source, target, kLimit) == -1);
    CHECK(readFile(target) == bytes);

    writeBytes(source, bytes);
    const QString over = fixture.dataDir + QStringLiteral("/plugins/over.bin");
    CHECK(copyFileNoFollow(fixture.dataDir, source, over, bytes.size() - 1) == -1);
    CHECK_FALSE(QFileInfo::exists(over));
    CHECK(copyFileNoFollow(fixture.dataDir, source + QStringLiteral(".none"), over, kLimit) == -1);
    CHECK_FALSE(QFileInfo::exists(over));
    // 不在起點底下
    CHECK(copyFileNoFollow(fixture.pluginsDir, source, fixture.dataDir + QStringLiteral("/up.bin"),
                           kLimit) == -1);
    CHECK_FALSE(QFileInfo::exists(fixture.dataDir + QStringLiteral("/up.bin")));
    // 空檔也照樣建
    writeBytes(source, {});
    CHECK(copyFileNoFollow(fixture.dataDir, source, over, kLimit) == 0);
    CHECK(QFileInfo::exists(over));
    CHECK(readFile(source).isEmpty());
}
