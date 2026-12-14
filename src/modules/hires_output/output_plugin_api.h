// OUT 模組接 output 類型外掛的轉接層（T-136）：外掛和主程式之間只用 ABI 2 的 C 契約
// （外掛 SDK 的 output.h），這裡把外掛的工廠與後端函式表包成核心的 IOutputBackendFactory／
// IOutputBackend，模組照舊交給 OutputRegistry。只給 output 類型用，不是核心的公開介面。
#pragma once

#include <auralis/audio_output.h>
#include <auralis/result.h>

#include <auralis_plugin/output.h>

#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <functional>
#include <memory>

namespace auralis::mod::out {

/// 外掛的 LoadedPlugin::api 在類型為 output 時指向 AuralisOutputPluginApi（外掛的靜態資料，
/// 外掛 DLL 到程式結束都不卸載）；三張表的 structSize 核心載入時已檢查過。
/// 執行緒：兩個函式只在 UI 執行緒、模組 start() 時呼叫；建立的工廠與後端照
/// IOutputBackendFactory／IOutputBackend 的規則（render 回呼照即時路徑規則轉給 IRenderSource）。

/// 這個輸出路徑能不能收原生 DSD（有任何一個能收時，DSD 輸出方式的「原生 DSD」才可選）。
bool pluginNativeDsd(const AuralisOutputPluginApi& api);

/// 第三方外掛的身分（T-179）：thirdParty 為真時，工廠的 thirdParty() 回真、name() 用 name
/// （模組依 thirdPartyPathName 定好、不和別的輸出路徑同名）；官方外掛（預設值）的名稱照外掛工廠表。
struct PluginOrigin {
    bool thirdParty = false;
    QString name;
};

/// 第三方輸出路徑的名稱（T-179）：用外掛自己的名稱（plugin.json 的 name，空的時用 id）；
/// 和 taken 裡任何一個（不分大小寫）相同時改成「名稱（id）」，不蓋掉核心或官方的路徑。
QString thirdPartyPathName(const QString& name, const QString& id, const QStringList& taken);

/// 呼叫外掛的 createFactory 並包成核心的工廠，模組交給 OutputRegistry::add。
/// window：主視窗 HWND（給驅動 init）；notice：原生 DSD 不能用而改送 DoP 時的提示
/// （任何執行緒呼叫，模組自己轉回 UI 執行緒）。外掛回傳錯誤碼、或必要的函式表欄位是 NULL 時
/// 回傳 Error（只停用這個外掛）。
Result<std::shared_ptr<IOutputBackendFactory>>
createPluginFactory(const AuralisOutputPluginApi& api, quintptr window,
                    std::function<void(const QString&)> notice, PluginOrigin origin = {});

} // namespace auralis::mod::out
