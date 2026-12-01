#pragma once

#include <auralis/result.h>

#include <QString>
#include <QStringList>

namespace auralis::app {

/// 離線算圖的輸出位置限制（AC-26-2）：輸出只准在資料夾（AURALIS_DATA_DIR／--data-dir）或研究資料夾
/// （AURALIS_RESEARCH_DIR）底下。
struct RenderOutputRules {
    /// 允許的起點（使用者自己設的資料夾，起點本身不檢查連結）；空字串略過。
    QStringList allowedRoots;
    /// 一律拒絕的位置（音樂資料夾）：就算在允許的起點底下也不寫。
    QStringList forbiddenRoots;
    /// 輸入檔（只讀）：輸出不能是它。
    QString input;
    /// 已存在時取代（--overwrite）；否則拒絕。
    bool overwrite = false;
};

/// 檢查 path（相對路徑以 workingDir 為準）能不能當輸出檔，可以時建立還不存在的上層資料夾並回傳
/// 正規化後的完整路徑（Windows 分隔符）。拒絕的情況（Error 的訊息給使用者看）：不在任何允許的起點
/// 底下（含用 .. 跳出去）、在音樂資料夾底下、就是輸入檔、網路路徑與裝置路徑、替代資料流、
/// 起點之後任何一層（含輸出檔本身）是符號連結或 junction（連結另一邊可能在外面）、
/// 已存在而沒有 overwrite、已存在的是資料夾、副檔名不是 .wav 或 .dsf。
/// 執行緒：任何執行緒（會查檔案系統、建資料夾）。
Result<QString> checkRenderOutput(const QString& path, const QString& workingDir,
                                  const RenderOutputRules& rules);

} // namespace auralis::app
