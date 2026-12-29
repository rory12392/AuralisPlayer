#pragma once

#include <auralis/result.h>

#include <QString>

#include <utility>
#include <vector>

namespace auralis::core {

/// 一個升級腳本：把資料庫從 version - 1 升到 version。
struct Migration {
    int version = 0;
    QString name;
    QString sql;
};

/// 編進程式的升級腳本（:/migrations/NNNN_<描述>.sql），依版本排序。
/// 編號不連續或檔名不合規則時丟 std::logic_error（建置時就該發現的錯誤）。
std::vector<Migration> builtinMigrations();

/// migrateDatabase 的結果：升級後的版本或 Error，失敗時另外帶得出是不是資料庫版本太新
/// （要告訴使用者的處理方式不同）。
class MigrationResult : public Result<int> {
public:
    using Result<int>::Result;
    static MigrationResult tooNew(Error error) {
        MigrationResult result(std::move(error));
        result.m_databaseTooNew = true;
        return result;
    }
    /// 失敗的原因是資料庫由較新版本的程式建立（這一版不能開）。
    bool databaseTooNew() const { return m_databaseTooNew; }

private:
    bool m_databaseTooNew = false;
};

/// 把 dbPath 升到 migrations 的最新版本，回傳升級後的版本。
/// 已有資料的資料庫升級前先備份成 <dbPath>.bak-v<舊版本>（保留最近 3 份）；
/// 所有腳本在同一個交易裡執行，失敗時還原備份並回傳 Error，不會留下半套 schema。
/// 資料庫版本比程式新時回傳 databaseTooNew() 的 Error（不降級）。執行緒：任何執行緒；同一個檔案
/// 同時有好幾個呼叫（例：同時啟動的程式）時，後來的等先開的升級完（開啟與取寫入鎖各最多約
/// 60 秒），看到已是最新就直接回傳。
MigrationResult migrateDatabase(const QString& dbPath,
                                const std::vector<Migration>& migrations = builtinMigrations());

/// 只保留 dbPath 最近（版本最大）的 keep 份備份，其餘刪除。
void pruneBackups(const QString& dbPath, int keep);

} // namespace auralis::core
