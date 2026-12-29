#pragma once

#include <auralis/plugin_entry.h>
#include <auralis/result.h>

#include <QByteArray>
#include <QString>

namespace auralis::core {

/// 檔案的 SHA-256（小寫十六進位）。內容超過 maxBytes 時回錯，最多只讀到 maxBytes 多一點
/// （檔案在檢查大小之後變大也一樣；P-144）。bytesRead 不是 nullptr 時放實際讀到的位元組數。
Result<QByteArray> sha256OfFile(const QString& path, qint64 maxBytes, qint64* bytesRead = nullptr);

/// 載入一個外掛 DLL 的結果。
struct PluginLoadResult {
    enum class Kind {
        Loaded,       ///< 已載入，entry 有效（DLL 到程式結束都不卸載）
        HashMismatch, ///< 雜湊和官方的不同（沒有載入）
        AbiMismatch, ///< ABI 1 的外掛、ABI 版本不同或結構比 ABI 2 第一版小（已卸載）
        Failed, ///< 載入、找進入點或進入點失敗（已卸載）
    };
    Kind kind = Kind::Failed;
    /// 失敗的原因（寫給使用者看）。
    QString reason;
    /// AbiMismatch 而且是介面版本不同（不是結構太小）時，外掛的介面版本；其他情況是 0。
    int pluginAbi = 0;
    /// 進入點交出的外掛資訊（外掛的靜態資料，DLL 到程式結束都不卸載）。
    const AuralisPluginInfo* info = nullptr;
};

/// 驗證並載入外掛 DLL：先用不讓其他程式寫入的方式開檔、算 SHA-256 和 expectedSha256 比對，
/// 檔案保持開著（比對後到載入前不能被換掉），符合才用 LoadLibraryExW 載入。
/// 超過 kMaxPluginFileBytes 的 DLL 不讀內容就回 Failed。
/// 只用絕對路徑，相依的 DLL 只從外掛自己的資料夾與 System32 找（不找目前目錄與 PATH）；
/// 主程式已載入的 Qt 與 C++ 執行階段會直接沿用。
/// 只認 ABI 2 的進入點：只匯出 ABI 1 進入點的 DLL 不呼叫任何函式就拒絕（AbiMismatch）。
/// 進入點丟例外（含結構化例外）、回傳錯誤碼或空的資訊時卸載並回 Failed；資訊或依類型的
/// 能力表的 structSize 比 ABI 2 第一版小、ABI 版本不同時回 AbiMismatch。
/// 只在 UI 執行緒、模組啟動前呼叫。
PluginLoadResult loadPluginDll(const QString& dllPath, const QByteArray& expectedSha256);

/// 依類型檢查能力表的大小（output：外掛、工廠、後端三張表；dsp：能力表與提供的處理表）：
/// 都夠大時回傳空字串，否則回傳給使用者看的原因。其他類型不檢查。
QString checkCapability(const AuralisPluginInfo& info);

} // namespace auralis::core
