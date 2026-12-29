#pragma once

#include "plugins/plugin_manager.h"

#include <auralis/dialogs.h>
#include <auralis/notifier.h>
#include <auralis/result.h>

#include <QList>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <functional>

class QQmlEngine;
class QJSEngine;

namespace auralis::ui {

/// 外掛管理的操作（主程式接 core::PluginManager，測試換成假的）。
struct PluginsBackend {
    std::function<QList<core::PluginStatus>()> list;
    std::function<Result<bool>(const QString& manifestPath)> importPlugin;
    std::function<Result<bool>(const QString& id)> remove;
    std::function<Result<bool>(const QString& id, bool enabled)> setEnabled;
    /// 這次啟動新被自動停用的第三方外掛（當掉偵測，T-177）；沒有設定時當成沒有。
    std::function<QList<core::AutoDisabledPlugin>()> autoDisabled;
    /// 匯入前只讀檔檢查（官方或第三方、介面版本；T-176）。沒有設定時當成官方、直接匯入。
    std::function<Result<core::PluginInspection>(const QString& manifestPath)> inspect;
    /// 使用者在安裝警告（S-20）按了「安裝第三方外掛」後的匯入（T-178）；confirmed 是檢查時的
    /// id 與內容摘要，之後內容變了就回錯（T-207）。
    std::function<Result<bool>(const QString& manifestPath,
                               const core::PluginConfirmation& confirmed)>
        importThirdParty;
    /// 「檔案已變更」的第三方外掛在 S-20 按了「確認並載入」（T-178）；confirmed 同上。
    std::function<Result<bool>(const core::PluginConfirmation& confirmed)> reconfirm;

    /// 接到 PluginManager（它要活得比控制器久）。
    static PluginsBackend from(core::PluginManager& manager);
};

/// 設定頁「外掛」分區（S-16，AC-03-0，T-104）的資料：QML 以單例 Plugins 取用。
/// 清單每列：名稱、類型、版本、狀態、啟用開關、移除；官方 ASIO 外掛那一列一定在
/// （沒安裝時是「未安裝」的佔位列），另外帶 ASIO 的狀態句。匯入、移除、停用都經外掛管理，
/// 結果都是「重新啟動後生效」（程式沒有自己重新啟動的機制，只顯示提示）。
/// 不從網路下載任何東西；Release 頁只交給瀏覽器開。
/// 執行緒：只在 UI 執行緒使用。
// 由 QML 引擎取用的單例，型別註冊會繼承它，所以不能標 final
class PluginsController : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(Plugins)
    QML_SINGLETON
    /// [{id, name, typeText, version, stateText, tone, pendingText, enabled, canToggle, canRemove,
    ///   builtin, asio, asioStatus, thirdParty, reasonText, canReconfirm}]；tone 是 StatusTag 的
    ///   variant；builtin（隨主程式安裝）的沒有移除，只能停用。reasonText 是第三方新狀態在狀態下
    ///   一行的原因（S-16 2a），canReconfirm 時「啟用」換成「重新確認…」（T-178）。
    Q_PROPERTY(QVariantList rows READ rows NOTIFY changed)
    /// 有操作要重新啟動後才生效。
    Q_PROPERTY(bool restartNeeded READ restartNeeded NOTIFY changed)
    /// 上一個操作的結果（成功是「重新啟動後生效。」，失敗是原因）；沒有時空字串。
    Q_PROPERTY(QString message READ message NOTIFY changed)
    Q_PROPERTY(bool messageIsError READ messageIsError NOTIFY changed)
    /// 匯入對話框的起始資料夾：「下載」（不是音樂資料夾）。
    Q_PROPERTY(QUrl dialogFolder READ dialogFolder CONSTANT)
    /// ASIO 外掛的下載頁（GitHub Release）。
    Q_PROPERTY(QString releaseUrl READ releaseUrl CONSTANT)
    /// ASIO Compatible 標誌：從已載入的 ASIO 外掛資料夾讀（plugin.json 的 logo，T-105），
    /// 深色主題用 asioLogoDark、淺色用 asioLogoLight；
    /// 外掛沒載入或沒有標誌檔時是空的，畫面改用文字標示。
    Q_PROPERTY(QUrl asioLogoDark READ asioLogoDark NOTIFY changed)
    Q_PROPERTY(QUrl asioLogoLight READ asioLogoLight NOTIFY changed)
    /// 這次啟動新被自動停用的第三方外掛（給主視窗的 NoticeBar，T-177；畫面是 T-178）：
    /// [{id, name, kind}]，kind 是 "initFailed"（上次啟動時沒有完成初始化）或
    /// "suspectedCrash"（程式上次在播放中異常結束時正在使用）；程式執行期間不變。
    Q_PROPERTY(QVariantList autoDisabled READ autoDisabled CONSTANT)

public:
    /// 官方 ASIO 外掛的 id（plugin.json 的 id、plugins\ 底下的資料夾名，T-103 D-127）。
    static constexpr const char* kAsioId = "AuralisAsio";

    /// dialogs 為 nullptr 時移除不問、直接做（測試用）。
    PluginsController(PluginsBackend backend, Dialogs* dialogs, QObject* parent = nullptr);

    QVariantList rows() const;
    bool restartNeeded() const;
    QString message() const { return m_message; }
    bool messageIsError() const { return m_messageIsError; }
    QUrl dialogFolder() const;
    QString releaseUrl() const;
    QUrl asioLogoDark() const;
    QUrl asioLogoLight() const;
    QVariantList autoDisabled() const;

    /// 匯入檔案對話框選的檔：外掛資料夾裡的 plugin.json 或 DLL（DLL 時用它旁邊的 plugin.json）。
    /// 官方 id 直接匯入（雜湊不符照舊拒絕）；介面版本不相容在結果行寫原因；其他第三方先發出
    /// thirdPartyConfirmRequested，畫面開安裝警告（S-20），確認後才呼叫 confirmThirdParty。
    Q_INVOKABLE void importFile(const QUrl& file);
    /// 「檔案已變更」那一列的「重新確認…」：讀外掛資料夾的 plugin.json，發出
    /// thirdPartyConfirmRequested（重新確認版的 S-20）。
    Q_INVOKABLE void requestReconfirm(const QString& id);
    /// S-20 按了確認：request 是 thirdPartyConfirmRequested 給的那份（mode install／reconfirm）。
    Q_INVOKABLE void confirmThirdParty(const QVariantMap& request);
    /// 啟動時被自動停用的第三方外掛（T-177 的資料）：通知列一則錯誤通知（要手動關）＋
    /// 動作「外掛設定」（呼叫 openSettings）；沒有時不做事。
    void announceAutoDisabled(Notifier& notifier, std::function<void()> openSettings) const;
    /// 那則通知的文字；同一種好幾個時名稱用「、」連接，兩種都有時兩句接在同一則。
    static QString autoDisabledText(const QList<core::AutoDisabledPlugin>& plugins);
    /// 先問「移除外掛 <名稱>」，確認後記下來，重新啟動時刪掉。
    Q_INVOKABLE void confirmRemove(const QString& id);
    Q_INVOKABLE void setEnabled(const QString& id, bool enabled);
    /// 用預設瀏覽器開 Release 頁（程式本身不下載）。
    Q_INVOKABLE void openReleasePage();

    /// 測試換掉「開瀏覽器」；空的 function 還原。
    static void setOpenUrlHook(std::function<bool(const QUrl&)> hook);
    static void setInstance(PluginsController* instance);
    /// setInstance 設的那一個（主程式建立主視窗後顯示啟動通知用）；沒有時 nullptr。
    static PluginsController* instance();
    static PluginsController* create(QQmlEngine*, QJSEngine*);

signals:
    void changed();
    /// 要使用者先看過第三方外掛的警告（S-20）：{mode: "install"|"reconfirm", id, name, typeText,
    /// version, abi, folder, manifest, digest}；digest 是檢查時的內容摘要，確認後帶回（T-207）。
    void thirdPartyConfirmRequested(const QVariantMap& request);

private:
    void finish(const Result<bool>& result);
    /// importFile 找到 plugin.json 之後：依檢查結果直接匯入、寫原因或要求先看警告。
    void importManifest(const QString& path);
    static QVariantMap confirmRequest(const QString& mode, const core::PluginInspection& info,
                                      const QString& manifest);
    void remove(const QString& id);
    /// 已載入的 ASIO 外掛的標誌檔（dark 為 true 時是深色主題用的）；沒有時是空的。
    QUrl asioLogo(bool dark) const;

    PluginsBackend m_backend;
    Dialogs* m_dialogs;
    QString m_message;
    bool m_messageIsError = false;
};

} // namespace auralis::ui
