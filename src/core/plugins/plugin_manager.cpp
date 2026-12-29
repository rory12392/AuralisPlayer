#include "plugins/plugin_manager.h"

#include "plugins/plugin_manager_keys.h"
#include "plugins/plugin_manifest.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>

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

QByteArray PluginManager::officialHash(const QString& id) const {
    for (const OfficialPlugin& plugin : m_official) {
        if (plugin.id == id) {
            return plugin.sha256;
        }
    }
    return {};
}

void PluginManager::loadAll(PluginRegistryImpl& registry) {
    if (!m_observeOnly) {
        applyPending();
    }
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
