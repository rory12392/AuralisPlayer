// PluginManager：驗證一個外掛資料夾並載入（loadAll 逐一呼叫；其他部分在 plugin_manager.cpp 與
// plugin_manager_manage.cpp）。
#include "plugins/plugin_loader.h"
#include "plugins/plugin_manager.h"
#include "plugins/plugin_manager_keys.h"
#include "plugins/plugin_manifest.h"

#include <QFileInfo>
#include <QVersionNumber>

namespace auralis::core {

using namespace plugin_keys;

QString PluginManager::checkTrust(const QString& folder, const QString& id, const QString& dll,
                                  QByteArray& dllHash) const {
    if (m_trust.state == PluginTrust::State::Broken) {
        return QStringLiteral("第三方外掛的確認紀錄讀不到或格式錯誤，重新確認後才會載入");
    }
    if (!m_trust.plugins.contains(id)) {
        return QStringLiteral("還沒有確認這個第三方外掛，確認後才會載入");
    }
    const PluginFileHashes trusted = m_trust.plugins.value(id);
    const auto actual = hashPluginFolder(folder);
    if (!actual) {
        return QStringLiteral("無法檢查外掛資料夾：%1").arg(actual.error().message);
    }
    const QString difference = describeFileDifference(trusted, actual.value());
    if (!difference.isEmpty()) {
        return QStringLiteral("外掛資料夾的檔案和上次確認時不同（%1），重新確認後才會載入")
            .arg(difference);
    }
    dllHash = hashOfFileName(trusted, dll); // 找不到時是空的，不會載入
    return {};
}

bool PluginManager::checkCompatible(PluginStatus& status, int abi, const QString& appMin,
                                    const QString& appMax) const {
    PluginType type{};
    if (!pluginTypeFromString(status.type, type) || pluginTypeOwner(type).isEmpty()) {
        status.state = PluginStatus::State::UnsupportedType;
        status.reason = QStringLiteral("這一版不支援「%1」類型的外掛").arg(status.type);
        return false;
    }
    if (abi != static_cast<int>(AURALIS_PLUGIN_ABI_VERSION)) {
        status.state = PluginStatus::State::VersionMismatch;
        status.pluginAbi = abi;
        status.appAbi = static_cast<int>(AURALIS_PLUGIN_ABI_VERSION);
        status.reason = QStringLiteral("外掛介面版本 %1，這一版需要 %2，請更新外掛")
                            .arg(abi)
                            .arg(AURALIS_PLUGIN_ABI_VERSION);
        return false;
    }
    const QVersionNumber app = QVersionNumber::fromString(m_appVersion);
    const QVersionNumber min = QVersionNumber::fromString(appMin);
    const QVersionNumber max = QVersionNumber::fromString(appMax);
    // 第三方只看下限（D-246）：作者不知道之後的主程式版本，介面變動由 abi 管
    if (status.thirdParty && !min.isNull() && app >= min) {
        return true;
    }
    if (status.thirdParty) {
        status.state = PluginStatus::State::VersionMismatch;
        status.reason = QStringLiteral("外掛需要主程式 %1 以上，這一版是 %2，請更新主程式")
                            .arg(appMin, m_appVersion);
        return false;
    }
    if (min.isNull() || max.isNull() || app < min || app > max) {
        status.state = PluginStatus::State::VersionMismatch;
        status.reason = QStringLiteral("外掛是給主程式 %1–%2 的，這一版是 %3，請下載相符版本的外掛")
                            .arg(appMin, appMax, m_appVersion);
        return false;
    }
    return true;
}

PluginStatus PluginManager::loadFolder(const QString& folder, const QStringList& disabled,
                                       PluginRegistryImpl& registry) {
    PluginStatus status;
    status.id = QFileInfo(folder).fileName();
    status.folder = folder;
    // 官方 id 一律走官方雜湊（id 要等於資料夾名稱，所以用資料夾名稱判斷就夠）
    const QByteArray official = officialHash(status.id);
    // 只差大小寫的官方 id 不當成第三方：手寫 trust.json 也不碰它的 DLL
    status.reason = officialCaseProblem(status.id);
    status.thirdParty = official.isEmpty() && status.reason.isEmpty();
    if (!status.reason.isEmpty()) {
        status.state = PluginStatus::State::FileMismatch;
        return status;
    }
    const auto manifest = readPluginManifest(folder + QLatin1Char('/') + kManifestName);
    if (!manifest) {
        status.state = PluginStatus::State::Invalid;
        status.reason = manifest.error().message;
        return status;
    }
    const PluginManifest& m = manifest.value();
    status.name = m.name;
    status.type = m.type;
    status.version = m.version;
    status.license = m.license;
    status.url = m.url;
    const auto showLogos = [&status, &folder, &m] {
        status.logoDark = pluginFilePath(folder, m.logoDark);
        status.logoLight = pluginFilePath(folder, m.logoLight);
    };
    if (!status.thirdParty) {
        showLogos();
    }
    if (m.id != status.id) {
        status.state = PluginStatus::State::Invalid;
        status.reason = QStringLiteral("plugin.json 的 id（%1）和資料夾名稱不同").arg(m.id);
        return status;
    }
    if (!checkCompatible(status, m.abi, m.appMin, m.appMax)) {
        return status;
    }
    QByteArray expected = official;
    PluginMark mark{m.id, {}};
    if (status.thirdParty) {
        // 確認紀錄不符時不碰 DLL：第三方的任何程式碼都不執行
        const QString problem = checkTrust(folder, m.id, m.dll, expected);
        if (!problem.isEmpty()) {
            status.state = PluginStatus::State::FileChanged;
            status.reason = problem;
            return status;
        }
        // 第三方的標誌圖通過確認後才交給介面：沒確認過的圖檔不送進圖片解碼（P-143）
        showLogos();
        // 確認紀錄和資料夾相同，所以用確認時的清單算雜湊（停用綁 id＋雜湊）
        mark.hash = pluginFolderDigest(m_trust.plugins.value(m.id));
        if (const auto crash = m_crash.autoDisabled(m.id, mark.hash)) {
            const bool init = *crash == PluginCrashKind::InitFailed;
            status.state =
                init ? PluginStatus::State::InitFailed : PluginStatus::State::SuspectedCrash;
            status.reason = init ? QStringLiteral("上次啟動時這個外掛沒有完成初始化，已停用")
                                 : QStringLiteral("上次程式在播放中異常結束時這個外掛正在使用，"
                                                  "已停用");
            return status;
        }
    }
    if (disabled.contains(m.id)) {
        status.state = PluginStatus::State::Disabled;
        return status;
    }
    const QString dll = folder + QLatin1Char('/') + m.dll;
    if (!QFileInfo(dll).isFile()) {
        status.state = PluginStatus::State::Invalid;
        status.reason = QStringLiteral("找不到外掛的 DLL：%1").arg(m.dll);
        return status;
    }
    // 第三方的 DLL 在開著檔案的狀態下再比一次確認時的雜湊（剛才算完到載入之間不能被換掉）
    // 第三方：載入 DLL 與呼叫進入點期間程式結束的話，下次啟動看到這個標記就停用它
    if (status.thirdParty) {
        m_crash.beginInit(QStringLiteral("load"), {mark});
    }
    const PluginLoadResult loaded = loadPluginDll(dll, expected);
    if (status.thirdParty) {
        m_crash.endInit();
    }
    switch (loaded.kind) {
    case PluginLoadResult::Kind::HashMismatch:
        status.state = status.thirdParty ? PluginStatus::State::FileChanged
                                         : PluginStatus::State::FileMismatch;
        status.reason = status.thirdParty
                            ? QStringLiteral("外掛的 DLL 和上次確認時不同，重新確認後才會載入")
                            : loaded.reason;
        if (status.thirdParty) {
            status.logoDark.clear();
            status.logoLight.clear();
        }
        return status;
    case PluginLoadResult::Kind::AbiMismatch:
        status.state = PluginStatus::State::VersionMismatch;
        status.reason = loaded.reason;
        if (loaded.pluginAbi != 0) {
            status.pluginAbi = loaded.pluginAbi;
            status.appAbi = static_cast<int>(AURALIS_PLUGIN_ABI_VERSION);
        }
        return status;
    case PluginLoadResult::Kind::Failed:
        status.state = PluginStatus::State::LoadFailed;
        status.reason = loaded.reason;
        return status;
    case PluginLoadResult::Kind::Loaded:
        break;
    }
    PluginType type{};
    pluginTypeFromString(m.type, type);
    if (QString::fromUtf8(loaded.info->type) != m.type) {
        // 能力表的型別由類型決定，對不上就不能交給模組；官方外掛不會發生。DLL 已載入，不使用它
        status.state = PluginStatus::State::LoadFailed;
        status.reason = QStringLiteral("外掛回報的類型（%1）和 plugin.json 不同")
                            .arg(QString::fromUtf8(loaded.info->type));
        return status;
    }
    // 模組只讀能力表（外掛的靜態資料），LoadedPlugin 沿用 void* 欄位
    registry.add({m.id, m.name, m.version, type, const_cast<void*>(loaded.info->capability),
                  status.thirdParty});
    if (status.thirdParty) {
        m_activeThirdParty.append(mark);
    }
    status.state = PluginStatus::State::Enabled;
    return status;
}

} // namespace auralis::core
