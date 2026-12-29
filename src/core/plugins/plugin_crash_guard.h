// 第三方外掛的當掉偵測（AC-25-3，T-177）：持久標記與自動停用紀錄。核心內部用。
// 外掛在主程式行程內執行，當掉時主程式一起結束，所以只能事後歸因：
// 初始化（載入 DLL、進入點、模組建立物件）前寫標記、完成後刪掉；開始播放前寫另一個標記、
// 停止或暫停時刪掉。下次啟動看到殘留的標記，就把裡面的外掛記成自動停用。
// 即時回呼裡不做任何事（標記由 UI 執行緒在引擎開始用外掛之前寫、停好之後刪）。
#pragma once

#include "plugins/plugin_trust.h"

#include <QByteArray>
#include <QList>
#include <QMap>
#include <QString>

#include <optional>

namespace auralis::core {

/// 自動停用的原因。
enum class PluginCrashKind {
    InitFailed,     ///< 初始化沒有完成
    SuspectedCrash, ///< 程式在播放中異常結束時正在使用
};

/// 標記裡的一個外掛：id 與外掛資料夾雜湊（pluginFolderDigest）。
struct PluginMark {
    QString id;
    QByteArray hash;
};

/// 這次啟動新被自動停用的外掛（給主視窗的通知）。
struct AutoDisabledPlugin {
    QString id;
    QString name;
    PluginCrashKind kind = PluginCrashKind::InitFailed;
};

/// 外掛資料夾雜湊：檔案清單（相對路徑與各檔的 SHA-256）整體的 SHA-256（小寫十六進位）。
/// 資料夾裡任何檔案變了就不同（停用綁「id＋雜湊」，換了檔案的外掛不沿用自動停用）。
QByteArray pluginFolderDigest(const PluginFileHashes& files);

/// 標記與自動停用紀錄，都在 <資料夾>\plugins\：
///   crash-init.json     初始化標記 { version, session, phase, plugins: [{id, hash}] }
///   crash-playing.json  播放中標記 { version, session, plugins: [{id, hash}] }
///   crash-disabled.json 自動停用紀錄 { version, plugins: { <id>: { hash, kind } } }
/// 都用暫存檔再改名寫入。標記或紀錄讀不到、格式錯時當成沒有（寫日誌，不當掉）。
/// 執行緒：只在 UI 執行緒使用。
class PluginCrashGuard {
public:
    /// pluginsDir：<資料夾>\plugins。每個實例有自己的工作階段 id（寫進標記，給日誌）。
    explicit PluginCrashGuard(QString pluginsDir);

    /// 只觀察（recover 前呼叫）：照舊讀自動停用紀錄，但不收殘留標記，之後任何操作都不寫也不刪檔。
    void setObserveOnly() { m_observeOnly = true; }

    /// 啟動時（載入任何外掛前）呼叫一次：殘留的標記轉成自動停用紀錄並刪掉標記，
    /// 回傳這次新記下的（name 是空的；之後 autoDisabled 對到雜湊才算真的停用）。
    /// 標記刪不掉時（正被別的程式開著）寫警告並記得，之後的 setPlaying 會再刪；endInit 也一樣。
    QList<AutoDisabledPlugin> recover();
    /// id 的自動停用：紀錄的雜湊和 hash 相同時回傳原因；不同時刪掉那一筆（外掛換了檔案）。
    std::optional<PluginCrashKind> autoDisabled(const QString& id, const QByteArray& hash);
    /// 紀錄裡有沒有這個 id（不看雜湊）。
    bool contains(const QString& id) const { return m_disabled.contains(id); }
    /// 手動重新啟用：刪掉那一筆，有刪到時回傳 true。
    bool clear(const QString& id);

    /// 初始化標記：phase 是 "load"（載入一個外掛）或 "start"（模組啟動、建立物件）。
    void beginInit(const QString& phase, const QList<PluginMark>& plugins);
    void endInit();
    /// 播放中標記：plugins 是空的時刪掉標記；已經寫了就不重寫（這次執行載入的外掛不變）。
    /// 之前沒刪掉的標記也在這時再刪（開始播放、停下來、登出、程式結束前都會呼叫）。
    void setPlaying(const QList<PluginMark>& plugins);

    QString initMarkerPath() const;
    QString playingMarkerPath() const;
    QString recordPath() const;

private:
    struct Entry {
        QByteArray hash;
        PluginCrashKind kind = PluginCrashKind::InitFailed;
    };
    void saveRecord() const;

    QString m_dir;
    QString m_session;
    QMap<QString, Entry> m_disabled;
    bool m_playingWritten = false;
    /// 該刪但還沒刪掉的初始化標記；上次執行留下、還沒刪掉的播放中標記。
    bool m_initLeft = false;
    bool m_playingLeft = false;
    bool m_observeOnly = false;
};

} // namespace auralis::core
