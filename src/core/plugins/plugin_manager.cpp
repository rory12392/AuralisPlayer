#include "plugins/plugin_manager.h"

#include "plugins/plugin_loader.h"
#include "plugins/plugin_manager_keys.h"
#include "plugins/plugin_manifest.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QVersionNumber>

#include <algorithm>

Q_LOGGING_CATEGORY(lcPlugins, "auralis.plugins")

namespace auralis::core {

using namespace plugin_keys;

namespace {

/// 外掛資料夾底下的子資料夾（. 開頭的是管理用的，不算外掛），依名稱排序。
QStringList pluginFolders(const QString& dir) {
    QStringList names = QDir(dir).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    names.erase(
        std::remove_if(names.begin(), names.end(),
                       [](const QString& name) { return name.startsWith(QLatin1Char('.')); }),
        names.end());
    return names;
}

/// 給模組的公開狀態（PluginRegistry::status，T-177）。
PluginState publicState(PluginStatus::State state) {
    switch (state) {
    case PluginStatus::State::Enabled:
        return PluginState::Enabled;
    case PluginStatus::State::Disabled:
        return PluginState::UserDisabled;
    case PluginStatus::State::VersionMismatch:
        return PluginState::VersionMismatch;
    case PluginStatus::State::FileChanged:
        return PluginState::FileChanged;
    case PluginStatus::State::InitFailed:
        return PluginState::InitFailed;
    case PluginStatus::State::SuspectedCrash:
        return PluginState::SuspectedCrash;
    case PluginStatus::State::UnsupportedType:
        return PluginState::Unsupported;
    case PluginStatus::State::NotInstalled:
        return PluginState::NotInstalled;
    case PluginStatus::State::FileMismatch:
    case PluginStatus::State::Invalid:
    case PluginStatus::State::LoadFailed:
        break;
    }
    return PluginState::Broken;
}

bool isAutoDisabled(PluginStatus::State state) {
    return state == PluginStatus::State::InitFailed || state == PluginStatus::State::SuspectedCrash;
}

void sortById(QList<PluginStatus>& list) {
    std::sort(list.begin(), list.end(),
              [](const PluginStatus& a, const PluginStatus& b) { return a.id < b.id; });
}

} // namespace

PluginManager::PluginManager(QString dataDir, QString settingsPath, QString appVersion,
                             std::vector<OfficialPlugin> official, QString builtinDir)
    : m_pluginsDir(QDir::cleanPath(dataDir + QStringLiteral("/plugins"))),
      m_builtinDir(builtinDir.isEmpty() ? QString() : QDir::cleanPath(builtinDir)),
      m_settingsPath(std::move(settingsPath)), m_appVersion(std::move(appVersion)),
      m_official(std::move(official)), m_crash(m_pluginsDir) {}

QString PluginManager::builtinFolder(const QString& id) const {
    // 只看官方外掛的 id：程式資料夾的 plugins\ 也放 Qt 的外掛（platforms、tls…）
    if (m_builtinDir.isEmpty() || officialHash(id).isEmpty() || !isValidPluginId(id)) {
        return {};
    }
    const QString folder = m_builtinDir + QLatin1Char('/') + id;
    return QFileInfo(folder).isDir() ? folder : QString();
}

QStringList PluginManager::settingsList(const QString& key) const {
    const QSettings settings(m_settingsPath, QSettings::IniFormat);
    return settings.value(key).toStringList();
}

void PluginManager::setSettingsList(const QString& key, const QStringList& values) const {
    QSettings settings(m_settingsPath, QSettings::IniFormat);
    if (values.isEmpty()) {
        settings.remove(key);
    } else {
        settings.setValue(key, values);
    }
}

QString PluginManager::trustPath() const {
    return m_pluginsDir + QStringLiteral("/trust.json");
}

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
    dllHash = trusted.value(dll);
    return {};
}

QByteArray PluginManager::officialHash(const QString& id) const {
    for (const OfficialPlugin& plugin : m_official) {
        if (plugin.id == id) {
            return plugin.sha256;
        }
    }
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
    status.logoDark = pluginFilePath(folder, m.logoDark);
    status.logoLight = pluginFilePath(folder, m.logoLight);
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

void PluginManager::loadAll(PluginRegistryImpl& registry) {
    applyPending();
    m_disabledAtLoad = settingsList(kDisabledKey);
    m_trust = readPluginTrust(trustPath());
    if (m_trust.state == PluginTrust::State::Broken) {
        // 不覆寫：使用者重新確認時才另存備份、寫新的（updatePluginTrust）
        qCWarning(lcPlugins).noquote()
            << "外掛的確認紀錄讀不到或格式錯誤，第三方外掛都當成未確認：" << m_trust.error;
    }
    m_loaded.clear();
    m_activeThirdParty.clear();
    m_newlyAutoDisabled.clear();
    // 上次執行留下的當掉標記（初始化沒有完成、播放中異常結束）先轉成自動停用（AC-25-3）
    const QList<AutoDisabledPlugin> recovered = m_crash.recover();
    QStringList ids = pluginFolders(m_pluginsDir);
    for (const OfficialPlugin& plugin : m_official) {
        if (!ids.contains(plugin.id) && !builtinFolder(plugin.id).isEmpty()) {
            ids.append(plugin.id);
        }
    }
    for (const QString& name : ids) {
        const QString builtin = builtinFolder(name);
        const QString user = m_pluginsDir + QLatin1Char('/') + name;
        PluginStatus status;
        if (QFileInfo(user).isDir()) {
            status = loadFolder(user, m_disabledAtLoad, registry);
            if (!builtin.isEmpty() && !isUsable(status)) {
                qCWarning(lcPlugins).noquote() << "使用者匯入的外掛不能用，改用內建的：" << name
                                               << toString(status.state) << status.reason;
            }
        }
        if (!builtin.isEmpty() && (status.folder.isEmpty() || !isUsable(status))) {
            status = loadFolder(builtin, m_disabledAtLoad, registry);
        }
        status.builtin = !builtin.isEmpty();
        if (status.state == PluginStatus::State::Enabled ||
            status.state == PluginStatus::State::Disabled) {
            qCInfo(lcPlugins).noquote() << "外掛" << status.id << toString(status.state);
        } else {
            qCWarning(lcPlugins).noquote()
                << "外掛" << status.id << toString(status.state) << status.reason;
        }
        registry.setStatus(status.id, publicState(status.state));
        for (const AutoDisabledPlugin& plugin : recovered) {
            if (plugin.id == status.id && isAutoDisabled(status.state)) {
                m_newlyAutoDisabled.append({status.id, status.name, plugin.kind});
            }
        }
        m_loaded.append(std::move(status));
    }
    // 模組啟動時才建立外掛的物件（例：輸出工廠）：到 modulesStarted 之前都算初始化
    if (!m_activeThirdParty.isEmpty()) {
        m_crash.beginInit(QStringLiteral("start"), m_activeThirdParty);
    }
}

QList<PluginStatus> PluginManager::list() const {
    const QString staging = m_pluginsDir + QLatin1Char('/') + kStagingName;
    const QStringList disabled = settingsList(kDisabledKey);
    const QStringList removing = settingsList(kPendingRemoveKey);
    QList<PluginStatus> result = m_loaded;
    QStringList known;
    for (PluginStatus& status : result) {
        known.append(status.id);
        const bool wasDisabled = m_disabledAtLoad.contains(status.id);
        if (removing.contains(status.id)) {
            status.pending = PluginStatus::Pending::Remove;
        } else if (QFileInfo::exists(staging + QLatin1Char('/') + status.id)) {
            status.pending = PluginStatus::Pending::Install;
        } else if (wasDisabled != disabled.contains(status.id)) {
            status.pending =
                wasDisabled ? PluginStatus::Pending::Enable : PluginStatus::Pending::Disable;
        } else if (isAutoDisabled(status.state) && !m_crash.contains(status.id) &&
                   !disabled.contains(status.id)) {
            // 自動停用後手動重新啟用：重新啟動後載入
            status.pending = PluginStatus::Pending::Enable;
        } else if (m_reconfirmed.contains(status.id) && !disabled.contains(status.id)) {
            // 重新確認過：重新啟動後載入
            status.pending = PluginStatus::Pending::Enable;
        }
    }
    for (const QString& name : pluginFolders(staging)) {
        if (known.contains(name) || !isValidPluginId(name)) {
            continue;
        }
        PluginStatus status;
        status.id = name;
        status.thirdParty = officialHash(name).isEmpty();
        const auto manifest = readPluginManifest(staging + QLatin1Char('/') + name +
                                                 QLatin1Char('/') + kManifestName);
        if (manifest) {
            status.name = manifest.value().name;
            status.type = manifest.value().type;
            status.version = manifest.value().version;
            status.license = manifest.value().license;
            status.url = manifest.value().url;
        }
        status.state = PluginStatus::State::NotInstalled;
        status.pending = PluginStatus::Pending::Install;
        result.append(std::move(status));
    }
    sortById(result);
    return result;
}

} // namespace auralis::core
