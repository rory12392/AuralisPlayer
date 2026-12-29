// 確認的就是匯入的、. 開頭的檔案、大小上限、刪標記失敗要再試（T-207，US-25）。
#include "plugin_fixtures.h"

#include "plugins/plugin_loader.h"

#include <catch2/catch_test_macros.hpp>

#include <QFile>
#include <QFileInfo>

#include <windows.h>
#include <winioctl.h>

using auralis::core::hashPluginFolder;
using auralis::core::kMaxPluginFileBytes;
using auralis::core::PluginConfirmation;
using auralis::core::PluginCrashGuard;
using auralis::core::pluginFolderDigest;
using auralis::core::PluginRegistryImpl;
using auralis::core::PluginStatus;
using auralis::core::PluginTrust;
using auralis::core::readPluginTrust;
using auralis::core::sha256OfFile;
using namespace auralis::test;

namespace {

void writeFile(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    REQUIRE(file.open(QIODevice::WriteOnly));
    REQUIRE(file.write(bytes) == bytes.size());
}

QByteArray readFile(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// 只有大小、不占磁碟的檔案（稀疏檔，內容都是 0）。
void writeSparse(const QString& path, qint64 size) {
    const HANDLE file = CreateFileW(QDir::toNativeSeparators(path).toStdWString().c_str(),
                                    GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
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

QByteArray manifestJson(const QString& id) {
    return QJsonDocument(PluginFixture::manifest(id, QStringLiteral("plug.dll"))).toJson();
}

/// 下載位置的第三方外掛，回傳 plugin.json 的路徑。
QString downloaded(const PluginFixture& fixture, const QString& id) {
    return PluginFixture::writeFolder(fixture.dataDir + QStringLiteral("/download/") + id,
                                      manifestJson(id), QStringLiteral("ok"),
                                      QStringLiteral("plug.dll"));
}

PluginTrust trustOf(const PluginFixture& fixture) {
    return readPluginTrust(fixture.pluginsDir + QStringLiteral("/trust.json"));
}

PluginStatus load(const PluginFixture& fixture, const QString& id) {
    auto manager = fixture.manager();
    PluginRegistryImpl registry;
    manager.loadAll(registry);
    const auto list = manager.list();
    const PluginStatus* status = findStatus(list, id);
    REQUIRE(status != nullptr);
    return *status;
}

QStringList g_messages;
void collectMessage(QtMsgType, const QMessageLogContext&, const QString& text) {
    g_messages.append(text);
}

} // namespace

TEST_CASE("AC-25-2：確認後內容沒變時匯入，確認紀錄就是檢視時的那一份（P-140）") {
    PluginFixture fixture(QStringLiteral("confirm-same"));
    const QString id = QStringLiteral("third-same");
    const QString path = downloaded(fixture, id);
    auto manager = fixture.manager();
    const auto info = manager.inspectPlugin(path);
    REQUIRE(info.hasValue());
    REQUIRE(info.value().importable);
    const auto files = hashPluginFolder(QFileInfo(path).absolutePath());
    REQUIRE(files.hasValue());
    CHECK(info.value().digest == pluginFolderDigest(files.value()));
    const auto result =
        manager.importPlugin(path, PluginConfirmation{info.value().id, info.value().digest});
    REQUIRE(result.hasValue());
    CHECK(pluginFolderDigest(trustOf(fixture).plugins.value(id)) == info.value().digest);
    CHECK(load(fixture, id).state == PluginStatus::State::Enabled);
}

TEST_CASE("AC-25-2：確認後外掛被改了就拒絕匯入，什麼都不寫（P-140）") {
    PluginFixture fixture(QStringLiteral("confirm-changed"));
    const QString id = QStringLiteral("third-shown");
    const QString path = downloaded(fixture, id);
    const QString folder = QFileInfo(path).absolutePath();
    fixture.official.push_back(
        {QStringLiteral("fake-official"), sha256Hex(fakePluginDll(QStringLiteral("ok")))});
    auto manager = fixture.manager();
    const auto info = manager.inspectPlugin(path);
    REQUIRE(info.hasValue());
    PluginConfirmation confirmed{info.value().id, info.value().digest};
    SECTION("DLL 換掉") {
        REQUIRE(QFile::remove(folder + QStringLiteral("/plug.dll")));
        REQUIRE(QFile::copy(fakePluginDll(QStringLiteral("error")),
                            folder + QStringLiteral("/plug.dll")));
    }
    SECTION("多了一個檔案") {
        writeFile(folder + QStringLiteral("/dep.dll"), "x");
    }
    SECTION("換成別的外掛的 id") {
        writeFile(path, manifestJson(QStringLiteral("third-other")));
    }
    SECTION("換成官方外掛的 id") {
        writeFile(path, manifestJson(QStringLiteral("fake-official")));
    }
    SECTION("內容沒變但 id 不是確認的那個") {
        confirmed.id = QStringLiteral("third-other");
    }
    SECTION("沒有帶摘要") {
        confirmed.digest.clear();
    }
    const auto result = manager.importPlugin(path, confirmed);
    REQUIRE_FALSE(result.hasValue());
    CHECK(result.error().message == QStringLiteral("外掛在確認之後被改了，請再匯入一次"));
    CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir));
}

TEST_CASE("AC-25-2：檢視顯示的 plugin.json 不是資料夾裡的那一份時不能匯入（P-140）") {
    PluginFixture fixture(QStringLiteral("confirm-manifest"));
    const QString id = QStringLiteral("third-real");
    const QString path = downloaded(fixture, id);
    // 讀說明檔之後、算清單之前被換掉：用另一個檔名的說明檔重現「顯示的和算進清單的不同」
    const QString shown = QFileInfo(path).absolutePath() + QStringLiteral("/shown.json");
    writeFile(shown, manifestJson(QStringLiteral("third-shown")));
    auto manager = fixture.manager();
    const auto info = manager.inspectPlugin(shown);
    REQUIRE(info.hasValue());
    CHECK_FALSE(info.value().importable);
    CHECK(info.value().digest.isEmpty());
    CHECK_FALSE(manager.importPlugin(shown, true).hasValue());
    CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir));
}

TEST_CASE("AC-25-2：重新確認時內容和確認的不同就拒絕，確認紀錄不變（P-140）") {
    PluginFixture fixture(QStringLiteral("confirm-reconfirm"));
    const QString id = QStringLiteral("third-again");
    fixture.install(id, QStringLiteral("ok"),
                    PluginFixture::manifest(id, QStringLiteral("plug.dll")), false);
    REQUIRE(fixture.trust(id));
    const QString folder = fixture.pluginsDir + QLatin1Char('/') + id;
    writeFile(folder + QStringLiteral("/dep.txt"), "第一次改");
    const QByteArray before = readFile(fixture.pluginsDir + QStringLiteral("/trust.json"));
    auto manager = fixture.manager();
    const auto info = manager.inspectPlugin(folder + QStringLiteral("/plugin.json"));
    REQUIRE(info.hasValue());
    const PluginConfirmation confirmed{info.value().id, info.value().digest};
    // 對話框開著的時候又被改了
    writeFile(folder + QStringLiteral("/dep.txt"), "第二次改");
    const auto changed = manager.reconfirmPlugin(confirmed);
    REQUIRE_FALSE(changed.hasValue());
    CHECK(changed.error().message == QStringLiteral("外掛在確認之後被改了，請再確認一次"));
    CHECK_FALSE(manager.reconfirmPlugin({id, {}}).hasValue());
    CHECK(readFile(fixture.pluginsDir + QStringLiteral("/trust.json")) == before);
    writeFile(folder + QStringLiteral("/dep.txt"), "第一次改");
    CHECK(manager.reconfirmPlugin(confirmed).hasValue());
    CHECK(pluginFolderDigest(trustOf(fixture).plugins.value(id)) == confirmed.digest);
}

TEST_CASE("AC-25-2：. 開頭的檔案在確認範圍內，也跟著匯入；. 開頭的資料夾不算（P-141）") {
    PluginFixture fixture(QStringLiteral("confirm-dot"));
    const QString id = QStringLiteral("third-dotfile");
    const QString path = downloaded(fixture, id);
    const QString folder = QFileInfo(path).absolutePath();
    writeFile(folder + QStringLiteral("/.helper.dll"), "x");
    writeFile(folder + QStringLiteral("/licenses/.note"), "x");
    writeFile(folder + QStringLiteral("/.cache/.a.dll"), "x");
    const auto files = hashPluginFolder(folder);
    REQUIRE(files.hasValue());
    CHECK(files.value().keys() ==
          QStringList{QStringLiteral(".helper.dll"), QStringLiteral("licenses/.note"),
                      QStringLiteral("plug.dll"), QStringLiteral("plugin.json")});
    auto manager = fixture.manager();
    REQUIRE(manager.importPlugin(path, true).hasValue());
    const QString staged = fixture.pluginsDir + QStringLiteral("/.staging/") + id;
    CHECK(QFileInfo::exists(staged + QStringLiteral("/.helper.dll")));
    CHECK(QFileInfo::exists(staged + QStringLiteral("/licenses/.note")));
    CHECK_FALSE(QFileInfo::exists(staged + QStringLiteral("/.cache")));
    CHECK(load(fixture, id).state == PluginStatus::State::Enabled);
    // 根目錄在 DLL 搜尋目錄內：確認之後才放進來的 .xxx.dll 要重新確認
    writeFile(fixture.pluginsDir + QLatin1Char('/') + id + QStringLiteral("/.late.dll"), "x");
    const PluginStatus status = load(fixture, id);
    CHECK(status.state == PluginStatus::State::FileChanged);
    CHECK(status.reason.contains(QStringLiteral("新增了 .late.dll")));
}

TEST_CASE("AC-25-2：超過大小上限的外掛不能確認，原因寫清楚，而且不先讀內容（P-144）") {
    PluginFixture fixture(QStringLiteral("confirm-size"));
    const QString id = QStringLiteral("third-big");
    const QString path = downloaded(fixture, id);
    const QString folder = QFileInfo(path).absolutePath();
    // 排在最前面、讀不到的檔案：先算雜湊的話會先回「讀不到 a.bin」
    const QString first = QDir::toNativeSeparators(folder + QStringLiteral("/a.bin"));
    writeFile(first, "x");
    const HANDLE locked = CreateFileW(first.toStdWString().c_str(), GENERIC_READ, 0, nullptr,
                                      OPEN_EXISTING, 0, nullptr);
    REQUIRE(locked != INVALID_HANDLE_VALUE);
    QString expected;
    SECTION("單檔") {
        QDir().mkpath(folder + QStringLiteral("/data"));
        writeSparse(folder + QStringLiteral("/data/z.bin"), kMaxPluginFileBytes + 1);
        expected = QStringLiteral("外掛的檔案 data/z.bin 超過 256 MiB，不能確認");
    }
    SECTION("總大小") {
        // 每個檔都沒有超過單檔上限，四個剛好 1 GiB，加上其他檔案就超過
        for (int i = 0; i < 4; ++i) {
            writeSparse(folder + QStringLiteral("/z%1.bin").arg(i), kMaxPluginFileBytes);
        }
        expected = QStringLiteral("外掛資料夾的檔案加起來超過 1 GiB，不能確認");
    }
    auto manager = fixture.manager();
    const auto info = manager.inspectPlugin(path);
    const auto imported = manager.importPlugin(path, true);
    CloseHandle(locked);
    REQUIRE(info.hasValue());
    CHECK_FALSE(info.value().importable);
    CHECK(info.value().reason == expected);
    REQUIRE_FALSE(imported.hasValue());
    CHECK(imported.error().message == expected);
    CHECK_FALSE(QFileInfo::exists(fixture.pluginsDir));
}

TEST_CASE("AC-25-2：算雜湊時讀到超過上限就停下來回錯（P-144）") {
    PluginFixture fixture(QStringLiteral("confirm-read-limit"));
    const QString path = fixture.dataDir + QStringLiteral("/grow.bin");
    writeFile(path, QByteArray(100 * 1024, 'x'));
    CHECK(sha256OfFile(path, 100 * 1024).hasValue());
    const auto over = sha256OfFile(path, 100 * 1024 - 1);
    REQUIRE_FALSE(over.hasValue());
    CHECK(over.error().message.contains(QStringLiteral("grow.bin")));
    CHECK_FALSE(sha256OfFile(path, 0).hasValue());
}

TEST_CASE("AC-25-3：刪播放中標記失敗時寫警告，結束前再刪一次（P-165）") {
    PluginFixture fixture(QStringLiteral("confirm-marker"));
    PluginCrashGuard guard(fixture.pluginsDir);
    guard.setPlaying({{QStringLiteral("third-mark"), QByteArray(64, 'a')}});
    QFile held(guard.playingMarkerPath());
    // 別的程式（例：防毒、備份）正開著，不讓人刪
    REQUIRE(held.open(QIODevice::ReadOnly));
    g_messages.clear();
    const QtMessageHandler previous = qInstallMessageHandler(collectMessage);
    guard.setPlaying({});
    qInstallMessageHandler(previous);
    CHECK(QFileInfo::exists(guard.playingMarkerPath()));
    CHECK(g_messages.filter(QStringLiteral("crash-playing.json")).size() == 1);
    held.close();
    guard.setPlaying({});
    CHECK_FALSE(QFileInfo::exists(guard.playingMarkerPath()));

    // 標記已經被別人刪掉：算成功，不警告，下次播放照常寫
    guard.setPlaying({{QStringLiteral("third-mark"), QByteArray(64, 'a')}});
    REQUIRE(QFile::remove(guard.playingMarkerPath()));
    g_messages.clear();
    qInstallMessageHandler(collectMessage);
    guard.setPlaying({});
    qInstallMessageHandler(previous);
    CHECK(g_messages.isEmpty());
    guard.setPlaying({{QStringLiteral("third-mark"), QByteArray(64, 'a')}});
    CHECK(QFileInfo::exists(guard.playingMarkerPath()));
}
