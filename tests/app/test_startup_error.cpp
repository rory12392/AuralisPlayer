// 資料庫開不起來時訊息框的內文（T-208）：版本太新、升級前備份失敗、升級 SQL 失敗。
// 三種都用真的 migrateDatabase 在暫存資料夾產生失敗的結果；跳訊息框的那一行不測。
#include "migration_test_helpers.h"
#include "startup_error.h"

#include <catch2/catch_test_macros.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

using auralis::app::databaseErrorText;
using auralis::core::builtinMigrations;
using auralis::core::migrateDatabase;
using auralis::test::openDb;
using auralis::test::testRoot;

namespace {

const QString kRestoreHint =
    QStringLiteral("若要繼續用這一版，可以把備份檔還原成 library.db，但會失去升級後新增的資料。");

struct Fixture {
    QTemporaryDir dir{testRoot() + QStringLiteral("/startup-error-XXXXXX")};
    QString path = dir.filePath(QStringLiteral("library.db"));
    QString logPath = dir.filePath(QStringLiteral("logs/auralis-2026-12-25.log"));
    int latest = builtinMigrations().back().version;

    Fixture() { REQUIRE(dir.isValid()); }

    void setVersion(int version) const {
        auto db = openDb(path);
        REQUIRE(
            db->executeScript(QStringLiteral("PRAGMA user_version = %1;").arg(version)).hasValue());
    }
    void addBackup(const QString& suffix) const {
        QFile file(path + suffix);
        REQUIRE(file.open(QIODevice::WriteOnly));
    }
    QString folderLine() const {
        return QStringLiteral("資料夾：") + QDir::toNativeSeparators(dir.path());
    }
    QString logLine() const {
        return QStringLiteral("日誌檔：") + QDir::toNativeSeparators(logPath);
    }
};

} // namespace

TEST_CASE("T-208：資料庫版本太新且有備份時，內文列出還原方法與這一版開得了的最新一份備份") {
    const Fixture f;
    f.setVersion(f.latest + 2);
    f.addBackup(QStringLiteral(".bak-v%1").arg(f.latest - 1));
    f.addBackup(QStringLiteral(".bak-v%1").arg(f.latest));
    f.addBackup(QStringLiteral(".bak-v%1").arg(f.latest + 1)); // 這一版也開不了
    f.addBackup(QStringLiteral(".bak-vold"));                  // 不是升級備份的檔名

    const auto result = migrateDatabase(f.path);
    REQUIRE_FALSE(result.hasValue());
    CHECK(result.databaseTooNew());
    const QString text = databaseErrorText(result, f.path, f.latest, f.logPath);
    CHECK(text.toStdString() ==
          (QStringLiteral("音樂庫資料庫是由較新版本的 AuralisPlayer 建立的，這一版無法開啟。"
                          "請改用較新的版本。\n\n") +
           kRestoreHint + QStringLiteral("\n\n") + f.folderLine() +
           QStringLiteral("\n備份檔：library.db.bak-v%1").arg(f.latest))
              .toStdString());
}

TEST_CASE("T-208：資料庫版本太新但沒有這一版開得了的備份時，不寫還原那一段") {
    const Fixture f;
    f.setVersion(f.latest + 2);
    f.addBackup(QStringLiteral(".bak-v%1").arg(f.latest + 1));

    const auto result = migrateDatabase(f.path);
    REQUIRE_FALSE(result.hasValue());
    const QString text = databaseErrorText(result, f.path, f.latest, f.logPath);
    CHECK(text.toStdString() ==
          (QStringLiteral("音樂庫資料庫是由較新版本的 AuralisPlayer 建立的，這一版無法開啟。"
                          "請改用較新的版本。\n\n") +
           f.folderLine())
              .toStdString());
}

TEST_CASE("T-208：升級前備份失敗時，內文有原因、資料夾與日誌檔") {
    const Fixture f;
    const auto all = builtinMigrations();
    REQUIRE(migrateDatabase(f.path, {all.front()}).value() == 1);
    // 故障注入：備份檔的位置被同名的資料夾佔住，寫不進去
    REQUIRE(QDir().mkpath(f.path + QStringLiteral(".bak-v1/佔住")));

    const auto result = migrateDatabase(f.path);
    REQUIRE_FALSE(result.hasValue());
    CHECK_FALSE(result.databaseTooNew());
    REQUIRE(result.error().message.startsWith(QStringLiteral("升級前備份失敗：")));
    const QString text = databaseErrorText(result, f.path, f.latest, f.logPath);
    CHECK(text.toStdString() ==
          (QStringLiteral("無法開啟或升級音樂庫資料庫。\n\n原因：") + result.error().message +
           QStringLiteral("\n\n") + f.folderLine() + QLatin1Char('\n') + f.logLine())
              .toStdString());
}

TEST_CASE("T-208：升級 SQL 失敗時，內文有原因（含已還原備份）、資料夾與日誌檔") {
    const Fixture f;
    auto migrations = builtinMigrations();
    REQUIRE(migrateDatabase(f.path).hasValue());
    migrations.push_back({f.latest + 1, QStringLiteral("9999_broken.sql"),
                          QStringLiteral("INSERT INTO no_such_table VALUES (1);")});

    const auto result = migrateDatabase(f.path, migrations);
    REQUIRE_FALSE(result.hasValue());
    CHECK_FALSE(result.databaseTooNew());
    const QString text = databaseErrorText(result, f.path, f.latest + 1, f.logPath);
    CHECK(text.startsWith(
        QStringLiteral("無法開啟或升級音樂庫資料庫。\n\n原因：資料庫升級失敗（v%1 → v%2）：")
            .arg(f.latest)
            .arg(f.latest + 1)));
    CHECK(text.contains(QStringLiteral("已還原備份")));
    CHECK(text.endsWith(QStringLiteral("\n\n") + f.folderLine() + QLatin1Char('\n') + f.logLine()));
    CHECK_FALSE(text.contains(kRestoreHint));
}
