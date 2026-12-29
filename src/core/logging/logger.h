#pragma once

#include "logging/log_writer.h"

#include <auralis/result.h>

#include <QString>

#include <chrono>

namespace auralis::core {

/// 程式要結束時（正常結束、qFatal）等日誌寫完的時限。硬碟忙時量到寫一行最久 8.7 秒。
constexpr std::chrono::milliseconds kLogDrainLimit{10000};

/// 啟用檔案日誌：<資料夾>\logs\auralis-YYYY-MM-DD.log，同時輸出到 stderr；刪除超過 7 天的日誌。
/// 等級由 AURALIS_LOG_LEVEL（debug／info／warning／error，預設 info）決定。
/// 在 main() 一開始、建立其他執行緒之前呼叫一次。之後各處用 Qt 的 qCInfo／qCWarning 等記錄。
/// 不可以在即時音訊路徑記日誌（會加鎖與配置記憶體）。
///
/// 記日誌的執行緒只排進佇列，由寫檔執行緒寫檔與 stderr，每寫完一批就 flush。什麼時候一定寫完：
/// - qFatal：返回之前寫完，包括前面排隊的（最多等 kLogDrainLimit）。
/// - 正常結束與 exit()：uninstallFileLogger() 寫完（同樣的時限）。
/// - 其他（abort、ExitProcess、TerminateProcess、當掉、被系統結束）：還在佇列裡的會少掉。
///   硬碟不忙時是最後幾行，硬碟停頓時是停頓期間的全部。
Result<QString> installFileLogger(const QString& dataDir);

/// 和 installFileLogger 相同，但寫到 sink，不碰檔案、stderr 與等級設定。給測試用。
void installLogSink(LogSink sink);

/// 等到目前已經記的都寫出去；時限內沒寫完回傳 false。要從外面讀日誌檔之前用。
bool flushFileLogger(std::chrono::milliseconds limit = kLogDrainLimit);

/// 程式結束前呼叫：還原原本的訊息處理，寫完佇列並關閉檔案；沒有安裝時不做事。
void uninstallFileLogger();

} // namespace auralis::core
