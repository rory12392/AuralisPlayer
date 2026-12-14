// 第三方外掛的確認紀錄（<資料夾>\plugins\trust.json，T-176）。核心內部用。
#pragma once

#include <auralis/result.h>

#include <QByteArray>
#include <QMap>
#include <QString>

namespace auralis::core {

/// 外掛資料夾的檔案清單：相對路徑（/ 分隔）→ SHA-256（小寫十六進位）。
using PluginFileHashes = QMap<QString, QByteArray>;

/// 算外掛資料夾裡每個檔案的 SHA-256（含子資料夾；名稱 . 開頭的檔案與資料夾不算）。
/// 碰到符號連結或 junction 時回錯（連結的另一邊不在確認範圍內）；檔案太多、資料夾太深也回錯。
/// 只讀檔，不執行任何東西。
Result<PluginFileHashes> hashPluginFolder(const QString& folder);

/// trust.json 讀出來的樣子。
struct PluginTrust {
    enum class State {
        Missing, ///< 檔案不在（還沒確認過任何第三方外掛）
        Ok,      ///< 讀到了
        Broken,  ///< 讀不到或格式錯：所有第三方都當成未確認
    };
    State state = State::Missing;
    /// 外掛 id → 確認時的檔案清單。
    QMap<QString, PluginFileHashes> plugins;
    /// Broken 時的原因（寫日誌用）。
    QString error;
};

/// 讀 trust.json。讀不到或格式錯時 state 是 Broken，不改檔案。
PluginTrust readPluginTrust(const QString& path);

/// 改一筆確認紀錄後寫回（暫存檔再改名）：files 不是 nullptr 時設成它，是 nullptr 時刪掉那一筆
/// （本來就沒有時什麼都不寫）。原本的 trust.json 格式錯時先另存一份
/// trust.json.broken-<時間>，再從空的開始寫；原本的檔案存在但打不開時回錯、不寫。
Result<bool> updatePluginTrust(const QString& path, const QString& id,
                               const PluginFileHashes* files);

/// 比較確認時與現在的檔案清單：相同時回傳空字串，否則回傳第一個差異（寫給使用者看，
/// 例：「新增了 extra.dll」）。
QString describeFileDifference(const PluginFileHashes& trusted, const PluginFileHashes& actual);

} // namespace auralis::core
