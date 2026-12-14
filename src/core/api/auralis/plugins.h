// 外掛：類型與「已載入的外掛」查詢（模組從 ModuleHost::plugins() 取得自己類型的外掛）。
#pragma once

#include <QList>
#include <QString>

namespace auralis {

/// 外掛類型。架構預留多種，這一版接受 Output 與 Dsp（其他類型載入時拒絕，狀態「這一版不支援」）。
/// 每種類型由一個模組接手（pluginTypeOwner）：模組啟動時向 PluginRegistry 要自己類型的外掛。
/// 接手的模組不存在或被停用時，外掛照樣載入、狀態已啟用，只是沒有人取用。
enum class PluginType {
    Output,  ///< 輸出路徑（"output"，OUT 接手；第一個是 ASIO 輸出）
    Decoder, ///< 解碼（"decoder"，下一版）
    Dsp,     ///< 訊號處理（"dsp"，DSP 接手：等化器等處理器與升頻）
    Ui,      ///< 介面（"ui"，下一版）
};

/// plugin.json 的 type 字串。
inline QString pluginTypeName(PluginType type) {
    switch (type) {
    case PluginType::Decoder:
        return QStringLiteral("decoder");
    case PluginType::Dsp:
        return QStringLiteral("dsp");
    case PluginType::Ui:
        return QStringLiteral("ui");
    case PluginType::Output:
        break;
    }
    return QStringLiteral("output");
}

/// type 字串 → 類型；不認得的字串回傳 false。
inline bool pluginTypeFromString(const QString& text, PluginType& type) {
    for (const PluginType candidate :
         {PluginType::Output, PluginType::Decoder, PluginType::Dsp, PluginType::Ui}) {
        if (text == pluginTypeName(candidate)) {
            type = candidate;
            return true;
        }
    }
    return false;
}

/// 這個類型由哪個模組接手（模組代碼，例 "OUT"）；這一版不支援的類型回傳空字串。
inline QString pluginTypeOwner(PluginType type) {
    switch (type) {
    case PluginType::Output:
        return QStringLiteral("OUT");
    case PluginType::Dsp:
        return QStringLiteral("DSP");
    case PluginType::Decoder:
    case PluginType::Ui:
        break;
    }
    return {};
}

/// 一個已載入、啟用中的外掛。api 是外掛進入點給的、依類型的介面指標，
/// 由接手的模組轉成自己定義的介面（例：OUT 的 IOutputPlugin）；外掛 DLL
/// 到程式結束都不卸載，指標一直有效。
struct LoadedPlugin {
    QString id;
    QString name;
    QString version;
    PluginType type = PluginType::Output;
    void* api = nullptr;
    /// 第三方外掛（不是和主程式同一次建置的官方外掛；使用者確認後才載入，T-177）。
    bool thirdParty = false;
};

/// 一個外掛在這次執行的狀態（PluginRegistry::status，T-177）。匯入、移除、停用都是重新啟動後
/// 生效，所以這次執行期間不變。
enum class PluginState {
    /// 已啟用（這次執行已載入）
    Enabled,
    /// 使用者停用
    UserDisabled,
    /// 主程式版本或外掛介面版本不符（含介面版本不相容），要更新外掛
    VersionMismatch,
    /// 檔案不符或損毀：官方雜湊不符、格式錯、找不到 DLL、載入或進入點失敗
    Broken,
    /// 第三方外掛沒有確認紀錄，或檔案和確認時不同（未載入）
    FileChanged,
    /// 第三方外掛上次啟動時沒有完成初始化，已自動停用
    InitFailed,
    /// 程式上次在播放中異常結束時這個第三方外掛正在使用，已自動停用
    SuspectedCrash,
    /// 這一版不支援的類型
    Unsupported,
    /// 沒有安裝（含剛匯入、重新啟動後才安裝的）
    NotInstalled,
};

/// 已載入的外掛（核心在模組啟動前載入完）。外掛的匯入、移除、停用由核心的外掛管理處理，
/// 重新啟動後生效，所以這裡的內容在程式執行期間不變。
/// 執行緒：只在 UI 執行緒使用。
class PluginRegistry {
public:
    virtual ~PluginRegistry() = default;
    PluginRegistry(const PluginRegistry&) = delete;
    PluginRegistry& operator=(const PluginRegistry&) = delete;

    /// 這個類型已啟用的外掛（依 id 排序）；沒有時是空清單。
    virtual QList<LoadedPlugin> loaded(PluginType type) const = 0;
    /// 這個 id 的外掛在這次執行的狀態；不認得的 id 是 NotInstalled（T-177）。
    virtual PluginState status(const QString& id) const = 0;

protected:
    PluginRegistry() = default;
};

} // namespace auralis
