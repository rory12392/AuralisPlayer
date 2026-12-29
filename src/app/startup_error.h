#pragma once

// 主視窗還沒起來就要結束時，讓使用者看得到原因（T-208）：QML 這時還不能用，改用 Windows 的訊息框。

#include "library/migrator.h"

#include <QString>

namespace auralis::app {

/// 資料庫開不起來時訊息框的內文。result 是失敗的升級結果；supportedVersion 是這一版認得的最新
/// 資料庫版本。版本太新時，資料夾裡有這一版開得了的備份才寫還原的方法，並列出最新的那一份。
QString databaseErrorText(const core::MigrationResult& result, const QString& databasePath,
                          int supportedVersion, const QString& logPath);

/// 跳出「AuralisPlayer 無法啟動」的訊息框，等使用者按確定。只能在一般啟動時呼叫：一次性模式
/// （CommandLine::oneShot()）沒有人按，會卡住。
void showStartupError(const QString& text);

} // namespace auralis::app
