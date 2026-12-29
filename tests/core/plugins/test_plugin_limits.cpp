// 外掛大小上限的邊界（剛好可以、多一個位元組不行），讀、複製與載入 DLL 時也不超過（T-213，US-25）。
// 大檔用稀疏檔：只有大小，不占磁碟。
#include "plugin_fixtures.h"

#include "plugins/plugin_loader.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QFileInfo>

#include <windows.h>
#include <winioctl.h>

namespace auralis::core {

/// 直接呼叫已確認之後的那一步，重現「算完清單之後檔案才變大」。
struct PluginManagerTestAccess {
    static Result<bool> importThirdParty(PluginManager& manager, const QString& sourceDir,
                                         const PluginManifest& manifest,
                                         const PluginFileHashes& source,
                                         const PluginSizeLimits& limits) {
        return manager.importThirdParty(sourceDir, manifest, source, limits);
    }
};

} // namespace auralis::core

using auralis::core::hashPluginFolder;
using auralis::core::kMaxPluginFileBytes;
using auralis::core::kMaxPluginFolderBytes;
using auralis::core::loadPluginDll;
using auralis::core::PluginFileHashes;
using auralis::core::PluginLoadResult;
using auralis::core::PluginManagerTestAccess;
using auralis::core::PluginRegistryImpl;
using auralis::core::PluginSizeLimits;
using auralis::core::PluginStatus;
using auralis::core::readPluginManifest;
using namespace auralis::test;

// 正式的值：單檔 256 MiB、整個資料夾 1 GiB
static_assert(PluginSizeLimits{}.fileBytes == 256LL * 1024 * 1024);
static_assert(PluginSizeLimits{}.folderBytes == 1024LL * 1024 * 1024);

namespace {

constexpr qint64 kKiB = 1024;

std::wstring nativePath(const QString& path) {
    return QDir::toNativeSeparators(path).toStdWString();
}

/// 只有大小、不占磁碟的檔案（內容都是 0）。
void writeSparse(const QString& path, qint64 size) {
    const HANDLE file =
        CreateFileW(nativePath(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    REQUIRE(file != INVALID_HANDLE_VALUE);
    DWORD bytes = 0;
    LARGE_INTEGER end{};
    end.QuadPart = size;
    const bool ok =
        DeviceIoControl(file, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &bytes, nullptr) &&
        SetFilePointerEx(file, end, nullptr, FILE_BEGIN) && SetEndOfFile(file);
    CloseHandle(file);
    REQUIRE(ok);
}

void writeBytes(const QString& path, qint64 size) {
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write(QByteArray(size, 'x')) == size);
}

/// 列資料夾時看到的大小是 listed、真的讀到的是 actual 的檔案：NTFS 的資料夾項目只在從那個名稱
/// 開檔時才更新，從另一個硬連結變大時還是舊的。等於「列出之後才變大」，但每次都重現得到。
void writeGrown(const QString& path, const QString& otherName, qint64 listed, qint64 actual) {
    writeBytes(path, listed);
    REQUIRE(CreateHardLinkW(nativePath(otherName).c_str(), nativePath(path).c_str(), nullptr));
    QFile other(otherName);
    REQUIRE(other.open(QIODevice::WriteOnly | QIODevice::Append));
    REQUIRE(other.write(QByteArray(actual - listed, 'y')) == actual - listed);
    other.close();
    WIN32_FIND_DATAW found{};
    const HANDLE find = FindFirstFileW(nativePath(path).c_str(), &found);
    REQUIRE(find != INVALID_HANDLE_VALUE);
    FindClose(find);
    REQUIRE(found.nFileSizeLow == static_cast<DWORD>(listed));
}

/// 空的外掛資料夾（在 fixture 的暫存裡）。
QString emptyFolder(const PluginFixture& fixture) {
    const QString folder = fixture.dataDir + QStringLiteral("/download/big");
    REQUIRE(QDir().mkpath(folder));
    return folder;
}

/// 排在最前面、1 個位元組、讀不到的檔案：大小檢查通過才會走到「讀不到 a.bin」，不必讀完大檔。
struct LockedFirst {
    HANDLE handle;
    explicit LockedFirst(const QString& folder) {
        const QString path = folder + QStringLiteral("/a.bin");
        writeBytes(path, 1);
        handle = CreateFileW(nativePath(path).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0,
                             nullptr);
        REQUIRE(handle != INVALID_HANDLE_VALUE);
    }
    ~LockedFirst() { CloseHandle(handle); }
    LockedFirst(const LockedFirst&) = delete;
    LockedFirst& operator=(const LockedFirst&) = delete;
};

QString errorOf(const auralis::Result<PluginFileHashes>& result) {
    return result.hasValue() ? QString() : result.error().message;
}

} // namespace

TEST_CASE("AC-25-2：單檔剛好 256 MiB 可以確認，多一個位元組不行") {
    PluginFixture fixture(QStringLiteral("limit-file"));
    const QString folder = emptyFolder(fixture);
    const LockedFirst first(folder);
    writeSparse(folder + QStringLiteral("/z.bin"), kMaxPluginFileBytes);
    CHECK(errorOf(hashPluginFolder(folder)).startsWith(QStringLiteral("讀不到 a.bin")));
    writeSparse(folder + QStringLiteral("/z.bin"), kMaxPluginFileBytes + 1);
    CHECK(errorOf(hashPluginFolder(folder)) ==
          QStringLiteral("外掛的檔案 z.bin 超過 256 MiB，不能確認"));
}

TEST_CASE("AC-25-2：整個資料夾剛好 1 GiB 可以確認，多一個位元組不行") {
    PluginFixture fixture(QStringLiteral("limit-folder"));
    const QString folder = emptyFolder(fixture);
    const LockedFirst first(folder); // 1 個位元組，也算在總大小裡
    for (int i = 0; i < 3; ++i) {
        writeSparse(folder + QStringLiteral("/y%1.bin").arg(i), kMaxPluginFileBytes);
    }
    const qint64 rest = kMaxPluginFolderBytes - 3 * kMaxPluginFileBytes - 1;
    writeSparse(folder + QStringLiteral("/z.bin"), rest);
    CHECK(errorOf(hashPluginFolder(folder)).startsWith(QStringLiteral("讀不到 a.bin")));
    writeSparse(folder + QStringLiteral("/z.bin"), rest + 1);
    CHECK(errorOf(hashPluginFolder(folder)) ==
          QStringLiteral("外掛資料夾的檔案加起來超過 1 GiB，不能確認"));
}

TEST_CASE("AC-25-2：剛好在上限時整個資料夾讀得完；列出之後才變大的檔案，讀到上限就停") {
    PluginFixture fixture(QStringLiteral("limit-read"));
    const QString folder = emptyFolder(fixture);
    const QString outside = fixture.dataDir + QStringLiteral("/other-name.bin");
    const PluginSizeLimits limits{100 * kKiB, 150 * kKiB};
    writeBytes(folder + QStringLiteral("/a.bin"), 100 * kKiB);
    SECTION("剛好") {
        writeBytes(folder + QStringLiteral("/b.bin"), 50 * kKiB);
        const auto hashes = hashPluginFolder(folder, limits);
        REQUIRE(hashes.hasValue());
        CHECK(hashes.value().size() == 2);
    }
    SECTION("單檔變大") {
        REQUIRE(QFile::remove(folder + QStringLiteral("/a.bin")));
        writeGrown(folder + QStringLiteral("/b.bin"), outside, 1, 100 * kKiB + 1);
        CHECK(errorOf(hashPluginFolder(folder, limits)) ==
              QStringLiteral("b.bin 超過外掛的大小上限"));
    }
    SECTION("每個檔都沒超過，加起來變大") {
        writeGrown(folder + QStringLiteral("/b.bin"), outside, 1, 50 * kKiB + 1);
        CHECK(errorOf(hashPluginFolder(folder, limits)) ==
              QStringLiteral("b.bin 超過外掛的大小上限"));
    }
}

TEST_CASE("AC-25-2：匯入時剛好在上限可以複製；確認之後才變大的，複製到上限就停、不留下檔案") {
    PluginFixture fixture(QStringLiteral("limit-import"));
    const QString id = QStringLiteral("third-limit");
    const QString path = PluginFixture::writeFolder(
        fixture.dataDir + QStringLiteral("/download/") + id,
        QJsonDocument(PluginFixture::manifest(id, QStringLiteral("plug.dll"))).toJson(), {}, {});
    const QString folder = QFileInfo(path).absolutePath();
    const qint64 manifestBytes = QFileInfo(path).size();
    REQUIRE(manifestBytes < 10 * kKiB);
    writeBytes(folder + QStringLiteral("/a.bin"), 100 * kKiB);
    writeBytes(folder + QStringLiteral("/plug.dll"), 40 * kKiB);
    const auto manifest = readPluginManifest(path);
    REQUIRE(manifest.hasValue());
    const auto confirmed = hashPluginFolder(folder);
    REQUIRE(confirmed.hasValue());
    PluginSizeLimits limits{100 * kKiB, 140 * kKiB + manifestBytes};
    bool fits = false;
    SECTION("剛好") {
        fits = true;
    }
    SECTION("單檔變大") {
        writeBytes(folder + QStringLiteral("/a.bin"), 100 * kKiB + 1);
        limits.folderBytes = kMaxPluginFolderBytes;
    }
    SECTION("每個檔都沒超過，加起來變大") {
        writeBytes(folder + QStringLiteral("/plug.dll"), 40 * kKiB + 1);
    }
    auto manager = fixture.manager();
    const auto result = PluginManagerTestAccess::importThirdParty(manager, folder, manifest.value(),
                                                                  confirmed.value(), limits);
    REQUIRE(result.hasValue() == fits);
    const QString staging = fixture.pluginsDir + QStringLiteral("/.staging/");
    if (!fits) {
        // 停在複製；沒有上限的話會整個複製完才發現內容不同
        CHECK(result.error().message.startsWith(QStringLiteral("無法複製外掛到")));
    }
    CHECK(QFileInfo::exists(staging + id + QStringLiteral("/plug.dll")) == fits);
    CHECK_FALSE(QFileInfo::exists(staging + id + QStringLiteral(".tmp")));
    CHECK(QFileInfo::exists(fixture.pluginsDir + QStringLiteral("/trust.json")) == fits);
}

TEST_CASE("AC-25-1：DLL 超過大小上限時不載入，原因寫檔名與上限；剛好在上限照常比對") {
    PluginFixture fixture(QStringLiteral("limit-load"));
    const QString id = QStringLiteral("fake-official");
    fixture.install(id, QStringLiteral("ok"),
                    PluginFixture::manifest(id, QStringLiteral("plug.dll")));
    const QString dll = fixture.pluginsDir + QLatin1Char('/') + id + QStringLiteral("/plug.dll");
    writeSparse(dll, kMaxPluginFileBytes + 1);
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    const auto list = manager.list();
    const PluginStatus* status = findStatus(list, id);
    REQUIRE(status != nullptr);
    CHECK(status->state == PluginStatus::State::LoadFailed);
    CHECK(status->reason == QStringLiteral("外掛的 DLL plug.dll 超過 256 MiB，不能載入"));

    writeSparse(dll, kMaxPluginFileBytes);
    CHECK(loadPluginDll(dll, QByteArray(64, '0')).kind == PluginLoadResult::Kind::HashMismatch);
}
