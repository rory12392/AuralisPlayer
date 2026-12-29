#pragma once

#include "plugins/plugin_crash_guard.h"
#include "plugins/plugin_manifest.h"
#include "plugins/plugin_registry_impl.h"
#include "plugins/plugin_status.h"
#include "plugins/plugin_trust.h"

#include <auralis/result.h>

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <vector>

namespace auralis::core {

/// 官方外掛：id 與這個版本的 DLL 的 SHA-256（小寫十六進位）。主程式建置時產生（officialPlugins）。
struct OfficialPlugin {
    QString id;
    QByteArray sha256;
};

/// 和主程式同一次建置的官方外掛清單（建置時由 CMake 產生；沒有建置任何外掛時是空的）。
std::vector<OfficialPlugin> officialPlugins();

/// 匯入前檢視一個 plugin.json 的結果（不複製、不執行外掛的程式碼；T-176，給 S-20）。
struct PluginInspection {
    QString id;
    QString name;
    QString type;
    QString version;
    /// plugin.json 的 abi 與這一版需要的介面版本。
    int abi = 0;
    int appAbi = 0;
    /// 外掛資料夾（plugin.json 所在，絕對路徑）。
    QString folder;
    /// 官方外掛的 id（走雜湊比對，不開第三方確認）；false＝第三方。
    bool official = false;
    /// 能不能匯入；不能時 reason 寫原因（寫給使用者看）。
    bool importable = false;
    QString reason;
    /// 第三方外掛檢視當時的資料夾雜湊（pluginFolderDigest）；官方外掛與不能匯入時是空的。
    /// 使用者確認後原樣帶回（PluginConfirmation），匯入時內容不同就拒絕（P-140）。
    QByteArray digest;
};

/// 使用者在警告框確認的是哪一份第三方外掛：inspectPlugin 給的 id 與 digest。
struct PluginConfirmation {
    QString id;
    QByteArray digest;
};

/// 外掛管理：使用者的外掛放在 <資料夾>\plugins\<id>\（plugin.json＋DLL）；隨主程式安裝的官方外掛
/// 放在程式資料夾的 plugins\<id>\（內建，唯讀；只看官方外掛的 id，Qt 的外掛資料夾不算，T-105）。
/// 程式啟動時（模組啟動前）loadAll 一次：先套用上次的匯入與移除，再逐一驗證
/// （plugin.json、類型、版本、官方雜湊）並載入；任何一個外掛失敗只影響它自己。
/// 同一個 id 兩邊都有時，使用者那份能用（通過驗證，或被停用）就用它，不能用時改用內建的。
/// 內建外掛預設啟用、可以停用，不能移除（只能移除使用者匯入的那份）。
/// 不是官方 id 的外掛（第三方，T-176）不比對官方雜湊，改看 plugins\trust.json 的確認紀錄：
/// 整個外掛資料夾的檔案清單和確認時相同才載入；官方 id 一律走官方雜湊，trust.json 繞不過。
/// 匯入、移除、停用都只記下來，重新啟動後生效（回傳 true 表示需要重新啟動）：
/// 載入中的 DLL 不能覆蓋或刪除，模組也只在啟動時取外掛。
/// 停用清單存在 settings.ini 的 plugins/disabled，待移除的在 plugins/pendingRemove；
/// 匯入的外掛先放在 plugins\.staging\<id>\。不從網路下載任何東西。
/// 執行緒：只在 UI 執行緒使用。
class PluginManager {
public:
    /// builtinDir：程式資料夾的 plugins\（空字串表示沒有內建外掛）。
    PluginManager(QString dataDir, QString settingsPath, QString appVersion,
                  std::vector<OfficialPlugin> official, QString builtinDir = {});

    /// 只觀察（loadAll 前呼叫；P-135）：同一個資料夾已有主程式在執行時，自我檢查、截圖等一次性
    /// 模式用。不套用待辦、不收殘留的當掉標記、不寫也不刪任何標記；驗證與載入照舊。
    void setObserveOnly() {
        m_observeOnly = true;
        m_crash.setObserveOnly();
    }

    /// 套用待辦、驗證並載入；已啟用的外掛加進 registry。只呼叫一次。
    void loadAll(PluginRegistryImpl& registry);

    /// 已安裝與待安裝的外掛（依 id 排序），含重新啟動後才生效的操作。
    QList<PluginStatus> list() const;

    /// 檢視 plugin.json（匯入前給確認對話框用）：plugin.json 讀不到或格式錯時回錯，
    /// 其他情況回傳檢視結果（不能匯入時 importable 是 false、reason 寫原因）。只讀檔。
    Result<PluginInspection> inspectPlugin(const QString& manifestPath) const;
    /// 匯入：manifestPath 是外掛資料夾裡的 plugin.json（DLL 在它旁邊）。驗證格式、類型、版本、
    /// 官方雜湊後複製到 plugins\.staging\<id>\（先寫暫存資料夾再改名，不會留下半份）。
    /// 驗證不過時回錯，什麼都不寫。不執行外掛的任何程式碼。
    /// 不是官方 id 的（第三方）要帶 thirdPartyConfirmed（使用者看過警告並確認），沒帶就拒絕；
    /// 確認後複製整個外掛資料夾，並把複製後那份的檔案清單寫進 trust.json（T-176）。
    /// 官方 id 不看 thirdPartyConfirmed，一律比對官方雜湊。
    /// thirdPartyConfirmed 是 true 時確認的是「現在的內容」：有確認畫面的呼叫端要用下面那個。
    Result<bool> importPlugin(const QString& manifestPath, bool thirdPartyConfirmed = false);
    /// 使用者在警告框確認後的匯入：id 或資料夾內容和 confirmed 不同時回錯、什麼都不寫（P-140）。
    Result<bool> importPlugin(const QString& manifestPath, const PluginConfirmation& confirmed);
    /// 重新確認已安裝的第三方外掛（「檔案已變更」時，使用者看過警告並確認）：重算資料夾的
    /// 檔案清單寫回 trust.json，重新啟動後載入。官方 id、沒有安裝的 id 回錯（T-176）；
    /// 內容和 confirmed 不同時也回錯、什麼都不寫（P-140）。
    Result<bool> reconfirmPlugin(const PluginConfirmation& confirmed);
    /// 移除：重新啟動時刪掉外掛資料夾（還沒安裝的匯入直接刪掉）；trust.json 裡那一筆馬上刪。
    Result<bool> remove(const QString& id);
    /// 停用或啟用（記在停用清單）。啟用時也清掉自動停用（當掉偵測，T-177）。
    Result<bool> setEnabled(const QString& id, bool enabled);

    /// 當掉偵測（AC-25-3，T-177）：模組都啟動完（模組建立外掛物件之後）呼叫，刪掉初始化標記。
    void modulesStarted();
    /// 要開始播放（true，外掛啟動之前）或引擎停好（false）時在 UI 執行緒呼叫：true 時把這次載入的
    /// 第三方外掛記進播放中標記，回傳時已經寫好；false 時刪掉。沒有載入第三方外掛時什麼都不寫。
    /// 程式正常結束前也呼叫一次 false。
    void setPlaying(bool playing);
    /// Windows 工作階段真的要結束（登出、關機；P-132）時呼叫：刪掉播放中標記，之後不再寫
    /// （程式隨時會被系統結束，那不是外掛當掉）。
    void sessionEnding();
    /// 這次啟動新被自動停用的第三方外掛（loadAll 之後；給主視窗的通知）。
    QList<AutoDisabledPlugin> newlyAutoDisabled() const { return m_newlyAutoDisabled; }

    QString pluginsDir() const { return m_pluginsDir; }
    /// 第三方外掛的確認紀錄 <資料夾>\plugins\trust.json。
    QString trustPath() const;

private:
    QStringList settingsList(const QString& key) const;
    void setSettingsList(const QString& key, const QStringList& values) const;
    /// 套用上次的移除與匯入（啟動時，任何 DLL 都還沒載入）。
    void applyPending() const;
    /// 驗證一個外掛資料夾、通過的話載入。
    PluginStatus loadFolder(const QString& folder, const QStringList& disabled,
                            PluginRegistryImpl& registry);
    /// 版本與類型的檢查（不碰 DLL）；不通過時設好 state 與 reason 並回傳 false。
    /// 第三方（status.thirdParty）只看 abi 與 appMin，不看 appMax（D-246）。
    bool checkCompatible(PluginStatus& status, int abi, const QString& appMin,
                         const QString& appMax) const;
    /// 第三方外掛的確認檢查（載入時，不碰 DLL 以外的程式碼）：通過時回傳空字串並把確認時的
    /// DLL 雜湊放進 dllHash，否則回傳原因。
    QString checkTrust(const QString& folder, const QString& id, const QString& dll,
                       QByteArray& dllHash) const;
    /// 匯入前的檢查（檢視與匯入共用）：能匯入時回傳空字串，否則回傳原因。
    /// 第三方外掛能匯入時把資料夾的檔案清單放進 files（官方外掛不動它）。
    QString importProblem(const QString& sourceDir, const PluginManifest& manifest,
                          PluginFileHashes& files) const;
    /// importPlugin 的實作；confirmed 是 nullptr 時不比對內容。
    Result<bool> importFolder(const QString& manifestPath, bool thirdPartyConfirmed,
                              const PluginConfirmation* confirmed);
    /// 第三方外掛的匯入（已確認）：複製整個資料夾、寫 trust.json。source 是確認的那份清單。
    /// limits 只有測試會給：確認之後才變大的檔案，複製時也要停在上限。
    Result<bool> importThirdParty(const QString& sourceDir, const PluginManifest& manifest,
                                  const PluginFileHashes& source,
                                  const PluginSizeLimits& limits = {});
    friend struct PluginManagerTestAccess;
    QByteArray officialHash(const QString& id) const;
    /// id 和某個官方 id 只差大小寫時回傳原因（NTFS 不分大小寫，會撞同一個資料夾；T-188），
    /// 否則空字串。這種 id 匯入、重新確認、載入、待安裝都拒絕，不當成第三方。
    QString officialCaseProblem(const QString& id) const;
    /// 刪 plugins\ 底下的 path，不跟進連結（plugins 或 .staging 是連結時不刪；T-188）。
    bool removePluginPath(const QString& path) const;
    /// plugins\ 底下的改名，一樣不跟進連結（T-188）。
    bool movePluginPath(const QString& from, const QString& to) const;
    /// plugins\ 或 plugins\.staging 是連結時回傳原因：匯入與套用待辦會寫到連結的另一邊。
    QString linkedFolderProblem() const;
    /// 程式資料夾裡這個 id 的內建外掛資料夾；沒有時是空字串。
    QString builtinFolder(const QString& id) const;

    QString m_pluginsDir;
    QString m_builtinDir;
    QString m_settingsPath;
    QString m_appVersion;
    std::vector<OfficialPlugin> m_official;
    /// loadAll 時每個外掛的狀態，和那時的停用清單（算「重新啟動後生效」用）。
    QList<PluginStatus> m_loaded;
    QStringList m_disabledAtLoad;
    /// loadAll 時讀到的 trust.json（讀不到或格式錯時所有第三方都當成未確認，不改檔）。
    PluginTrust m_trust;
    /// 這次執行重新確認過的第三方外掛（清單顯示「重新啟動後生效」）。
    QStringList m_reconfirmed;
    /// 當掉偵測的標記與自動停用紀錄（T-177）。
    PluginCrashGuard m_crash;
    /// 這次載入成功的第三方外掛（id＋資料夾雜湊），寫標記用。
    QList<PluginMark> m_activeThirdParty;
    QList<AutoDisabledPlugin> m_newlyAutoDisabled;
    bool m_observeOnly = false;
    bool m_sessionEnding = false;
};

} // namespace auralis::core
