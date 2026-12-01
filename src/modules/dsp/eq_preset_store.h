#pragma once

#include "eq_types.h"

#include <auralis/result.h>

#include <QList>
#include <QString>
#include <QStringList>

namespace auralis {
class ModuleDatabase;
} // namespace auralis

namespace auralis::mod::dsp {

/// 資料表裡的一組預設組。
struct StoredPreset {
    qint64 id = 0;
    QString name;
    EqValues values;
};

/// 讀出的全部預設組。bands_json 或前級增益不合格（不認得的版本、段數不對、非有限值、超出範圍）
/// 的列不放進 presets（畫面上不出現、不改寫它），但名稱仍算「已經用過」，新增與改名不會撞名。
struct PresetList {
    QList<StoredPreset> presets;
    QStringList takenNames;
    int unreadable = 0;
};

/// eq_presets 的讀寫（AC-21-3）：DSP 寫入資料庫只經過這個類別（Architecture §8「資料庫寫入」）。
/// 寫入前驗證範圍，不寫出不合格的組；重名、資料庫被鎖住等可預期的失敗回傳 Error。
/// 執行緒：UI 執行緒（每次只寫一列，很快）。
class EqPresetStore {
public:
    explicit EqPresetStore(ModuleDatabase& database);

    Result<PresetList> load();
    /// 新增一列，回傳它的 id。name 重名時回傳 Error（序號由呼叫端加）。
    Result<qint64> insert(const QString& name, const EqValues& values);
    Result<bool> update(qint64 id, const EqValues& values);
    Result<bool> rename(qint64 id, const QString& name);
    Result<bool> remove(qint64 id);

private:
    ModuleDatabase& m_database;
};

} // namespace auralis::mod::dsp
