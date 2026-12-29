// PluginManager 的管理操作：移除、停用，與啟動時套用上次的待辦（T-127 從載入的檔拆出；匯入在
// plugin_manager_import.cpp）。
#include "platform/remove_tree.h"
#include "plugins/plugin_manager.h"
#include "plugins/plugin_manager_keys.h"
#include "plugins/plugin_manifest.h"

#include <QDir>
#include <QFileInfo>

namespace auralis::core {

using namespace plugin_keys;

bool PluginManager::removePluginPath(const QString& path) const {
    // 從資料夾（settings.ini 所在）往下逐層開：plugins、.staging 本身是連結時不刪
    return removeTreeNoFollow(QFileInfo(m_pluginsDir).path(), path);
}

bool PluginManager::movePluginPath(const QString& from, const QString& to) const {
    // 改名也逐層相對開：開頭檢查過之後 .staging 被換成連結，也不會把外面的資料夾搬進來
    return moveNoFollow(QFileInfo(m_pluginsDir).path(), from, to);
}

QString PluginManager::linkedFolderProblem() const {
    for (const QString& folder : {m_pluginsDir, m_pluginsDir + QLatin1Char('/') + kStagingName}) {
        const QFileInfo info(folder);
        if (info.isSymLink() || info.isJunction()) {
            return QStringLiteral("外掛資料夾 %1 是捷徑連結").arg(QDir::toNativeSeparators(folder));
        }
    }
    return {};
}

void PluginManager::applyPending() const {
    const QString staging = m_pluginsDir + QLatin1Char('/') + kStagingName;
    const QString linked = linkedFolderProblem();
    if (!linked.isEmpty()) {
        // 改名、刪除都會碰到連結的另一邊：這次不做，待辦留著，連結拿掉後下次啟動再做
        qCWarning(lcPlugins).noquote() << linked << "，這次不套用外掛的匯入與移除";
        return;
    }
    QStringList keep;
    for (const QString& id : settingsList(kPendingRemoveKey)) {
        if (!isValidPluginId(id)) {
            continue;
        }
        // 不跟進連結：外掛可以在 . 開頭的子資料夾放指到別處（例如音樂資料夾）的 junction
        removePluginPath(staging + QLatin1Char('/') + id);
        if (!removePluginPath(m_pluginsDir + QLatin1Char('/') + id)) {
            qCWarning(lcPlugins).noquote() << "移除外掛失敗，下次啟動再試：" << id;
            keep.append(id);
        } else {
            qCInfo(lcPlugins).noquote() << "已移除外掛：" << id;
        }
    }
    setSettingsList(kPendingRemoveKey, keep);

    // 匯入：先把舊的改名留著，新的換上去成功才刪舊的；失敗時換回舊的
    for (const QString& name : QDir(staging).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString source = staging + QLatin1Char('/') + name;
        if (!isValidPluginId(name)) {
            removePluginPath(source); // 寫到一半的 <id>.tmp
            continue;
        }
        if (!officialCaseProblem(name).isEmpty()) {
            // 修正前匯入的：換上去會換掉同一個資料夾裡使用者匯入的官方外掛（NTFS 不分大小寫）
            qCWarning(lcPlugins).noquote() << "不安裝和官方外掛只差大小寫的外掛：" << name;
            removePluginPath(source);
            continue;
        }
        const QString target = m_pluginsDir + QLatin1Char('/') + name;
        const QString old = m_pluginsDir + QStringLiteral("/.old-") + name;
        removePluginPath(old);
        const bool hadOld = QFileInfo::exists(target);
        if (hadOld && !movePluginPath(target, old)) {
            qCWarning(lcPlugins).noquote() << "安裝外掛失敗（舊版換不掉），下次啟動再試：" << name;
            continue;
        }
        if (!movePluginPath(source, target)) {
            qCWarning(lcPlugins).noquote() << "安裝外掛失敗，下次啟動再試：" << name;
            if (hadOld) {
                movePluginPath(old, target);
            }
            continue;
        }
        removePluginPath(old);
        qCInfo(lcPlugins).noquote() << "已安裝外掛：" << name;
    }
}

QString PluginManager::officialCaseProblem(const QString& id) const {
    for (const OfficialPlugin& plugin : m_official) {
        if (plugin.id != id && plugin.id.compare(id, Qt::CaseInsensitive) == 0) {
            return QStringLiteral("外掛 id「%1」和官方外掛「%2」只差大小寫，不能使用")
                .arg(id, plugin.id);
        }
    }
    return {};
}

Result<bool> PluginManager::remove(const QString& id) {
    const QString staged = m_pluginsDir + QLatin1Char('/') + kStagingName + QLatin1Char('/') + id;
    const QString installed = m_pluginsDir + QLatin1Char('/') + id;
    if (!isValidPluginId(id) || (!QFileInfo::exists(staged) && !QFileInfo::exists(installed))) {
        return manageError(builtinFolder(id).isEmpty()
                               ? QStringLiteral("沒有安裝外掛 %1").arg(id)
                               : QStringLiteral("內建的外掛不能移除，可以停用"),
                           "PluginManager::remove");
    }
    // 確認紀錄馬上刪：之後同一個 id 再出現（重新匯入、手動放回）都要重新確認
    const auto untrusted = updatePluginTrust(trustPath(), id, nullptr);
    if (!untrusted) {
        return untrusted.error();
    }
    m_reconfirmed.removeAll(id);
    removePluginPath(staged);
    if (QFileInfo::exists(installed)) {
        QStringList removing = settingsList(kPendingRemoveKey);
        if (!removing.contains(id)) {
            removing.append(id);
        }
        setSettingsList(kPendingRemoveKey, removing);
    }
    return true;
}

Result<bool> PluginManager::setEnabled(const QString& id, bool enabled) {
    const QString staged = m_pluginsDir + QLatin1Char('/') + kStagingName + QLatin1Char('/') + id;
    if (!isValidPluginId(id) ||
        (!QFileInfo::exists(staged) && !QFileInfo::exists(m_pluginsDir + QLatin1Char('/') + id) &&
         builtinFolder(id).isEmpty())) {
        return manageError(QStringLiteral("沒有安裝外掛 %1").arg(id), "PluginManager::setEnabled");
    }
    QStringList disabled = settingsList(kDisabledKey);
    disabled.removeAll(id);
    if (!enabled) {
        disabled.append(id);
    } else {
        // 手動重新啟用也清掉當掉偵測的自動停用（AC-25-3）
        m_crash.clear(id);
    }
    setSettingsList(kDisabledKey, disabled);
    return true;
}

void PluginManager::modulesStarted() {
    if (!m_activeThirdParty.isEmpty()) {
        m_crash.endInit();
    }
}

void PluginManager::setPlaying(bool playing) {
    m_crash.setPlaying(playing && !m_sessionEnding ? m_activeThirdParty : QList<PluginMark>{});
}

void PluginManager::sessionEnding() {
    m_sessionEnding = true;
    setPlaying(false);
}

} // namespace auralis::core
