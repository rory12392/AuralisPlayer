// 第三方外掛的確認紀錄（<資料夾>\plugins\trust.json，T-176）。核心內部用。
#pragma once

#include <auralis/result.h>

#include <QByteArray>
#include <QMap>
#include <QString>

namespace auralis::core {

/// 外掛資料夾的檔案清單：相對路徑（/ 分隔）→ SHA-256（小寫十六進位）。
using PluginFileHashes = QMap<QString, QByteArray>;

/// 外掛檔案的大小上限（P-144）：單檔 256 MiB、第三方外掛整個資料夾 1 GiB。
constexpr qint64 kMaxPluginFileBytes = 256LL * 1024 * 1024;
constexpr qint64 kMaxPluginFolderBytes = 1024LL * 1024 * 1024;

/// 確認與匯入用的上限。程式一律用預設值；測試給小的值，不必真的讀寫 1 GiB。
struct PluginSizeLimits {
    qint64 fileBytes = kMaxPluginFileBytes;
    qint64 folderBytes = kMaxPluginFolderBytes;
};

/// 算外掛資料夾裡每個檔案的 SHA-256（含子資料夾；名稱 . 開頭的資料夾不算，外掛執行時在那裡寫檔；
/// . 開頭的檔案照算，因為根目錄在 DLL 搜尋目錄內，P-141）。
/// 碰到符號連結或 junction 時回錯（連結的另一邊不在確認範圍內）；檔案太多、資料夾太深、
/// 超過大小上限也回錯，而且先看過全部檔案的大小才開始讀內容。
/// 只讀檔，不執行任何東西。
Result<PluginFileHashes> hashPluginFolder(const QString& folder,
                                          const PluginSizeLimits& limits = {});

/// 清單裡 name 的雜湊。NTFS 不分大小寫，plugin.json 寫的檔名可以和實際檔名只差大小寫
/// （清單的鍵是實際檔名，照原樣保存）；有完全相同的名稱時以它為準。找不到時是空的。
QByteArray hashOfFileName(const PluginFileHashes& files, const QString& name);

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
