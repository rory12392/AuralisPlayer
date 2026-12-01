#pragma once

// 預設組與單例的測試共用：升級好的測試資料庫、可以切換成「寫入失敗」的資料庫、設定檔。

#include "library/migrator.h"
#include "library/module_database_impl.h"
#include "settings/module_settings_impl.h"

#include <catch2/catch_test_macros.hpp>

#include <QTemporaryDir>

#include <memory>

namespace auralis::test::dsp {

/// 包一層真的 DSP 資料庫；fail 為 true 時寫入回傳 Error（模擬資料庫被鎖住），讀取照常。
class SwitchableDatabase final : public ModuleDatabase {
public:
    explicit SwitchableDatabase(const QString& path) : m_real(QStringLiteral("DSP"), path) {}

    Result<qint64> execute(const QString& sql, const QVariantList& params = {}) override {
        if (fail) {
            return Error{QStringLiteral("database is locked"), 0, QStringLiteral("execute")};
        }
        return m_real.execute(sql, params);
    }
    Result<QList<Row>> query(const QString& sql, const QVariantList& params = {}) override {
        return m_real.query(sql, params);
    }
    Result<bool> transaction(const std::function<bool()>& work) override {
        return m_real.transaction(work);
    }

    bool fail = false;

private:
    core::ModuleDatabaseImpl m_real;
};

/// 一個測試用的資料資料夾：升級到最新版的 library.db、settings.ini 的 DSP 段。
struct PresetEnv {
    QTemporaryDir dir{QString::fromUtf8(AURALIS_TEST_TMP) + QStringLiteral("/dsp-presets-XXXXXX")};
    QString dbPath;
    QString iniPath;

    PresetEnv() {
        REQUIRE(dir.isValid());
        dbPath = dir.filePath(QStringLiteral("library.db"));
        iniPath = dir.filePath(QStringLiteral("settings.ini"));
        REQUIRE(core::migrateDatabase(dbPath).hasValue());
    }

    std::unique_ptr<SwitchableDatabase> database() const {
        return std::make_unique<SwitchableDatabase>(dbPath);
    }
    std::unique_ptr<core::ModuleSettingsImpl> settings() const {
        return std::make_unique<core::ModuleSettingsImpl>(iniPath, QStringLiteral("DSP"));
    }
};

} // namespace auralis::test::dsp
